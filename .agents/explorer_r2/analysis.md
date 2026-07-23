# Forensic Audit & Design Report: Hostile Network Soak Test Extension and 3-Second Automatic Reconnection State Machine

**Author:** Explorer 2 (Round 2 Continuous Improvement)  
**Date:** July 21, 2026  
**Target Repository:** PhoneCamRedux (4K60 Wireless/USB Stream Engine)  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r2`

---

## 1. Executive Summary

This report delivers a comprehensive forensic audit of the existing soak test harness (`phonecam-soak-sender`), network transport layer (`desktop/core/`), and cross-platform connection management across Android (`com.phonecam.stream4k`), iOS (`PhoneCamSend`), Windows (`desktop/windows/src/main.cpp`), and macOS (`desktop/macos/src/main.mm`).

### Key Findings:
1. **Hostile Network Impairment Deficiency**: The existing soak test harness (`phonecam_soak_sender.cpp`) only supports uniform random packet drop via `--inject-loss <pct>`. It completely lacks support for network jitter ($\pm 30\text{ ms}$), packet reordering, burst loss outages ($200\text{ ms}$ WiFi drops), and link bandwidth capping.
2. **Reconnection Architecture Gap**: Neither the C++ receiver engine (`PhoneCamClient`) nor the mobile senders (Android/iOS) implement a resilient, bounded reconnection state machine. A socket failure or mid-stream restart currently results in stream termination or an unrecoverable state hang.
3. **Heartbeat / Timeout Mismatch**: Both Android (`Stream4kController.kt:206`) and iOS (`ControlClient.swift:541`) implement a 5.0-second keepalive timeout. This 5-second failure detection window makes achieving the required **3.0-second automatic reconnection SLA** impossible.
4. **Socket & Thread Safety Vulnerabilities**:
   - `PhoneCamClient::stop()` can trigger a deadlock if invoked from worker/callback threads joining `controlThread_`.
   - Android TCP control listener (`Stream4kController.kt:273`) lacks `SO_REUSEADDR` / `SO_RCVTIMEO` configuration, leading to `BindException` or thread hangs when receivers restart quickly.
   - `PlayoutBuffer::push()` timestamp sorting (`playout_buffer.cpp:18`) relies on direct scalar comparisons rather than signed wrap-safe deltas, risking frame misordering at 32-bit RTP timestamp rollover.

---

## 2. Forensic Audit of Hostile Network Impairment Handling

### 2.1 Soak Sender Baseline Inspection (`desktop/tests/phonecam_soak_sender.cpp`)

| Impairment Metric | Requirements Spec | Current Implementation in `phonecam_soak_sender.cpp` | Defect / Deficit Description |
| :--- | :--- | :--- | :--- |
| **Uniform Packet Loss** | Supported | Lines 401–406 (`lossPct > 0.0 && roll < lossPct`) | **Implemented**: Drops individual RTP packets using pseudo-random distribution. |
| **Network Jitter** | Target $\pm 30\text{ ms}$ | **NONE** (Lines 375–417) | **Missing**: Packets are dispatched immediately via `sendto()` on 60 FPS clock boundaries ($16.66\text{ ms}$) without delay buffer simulation. |
| **Packet Reordering** | In-flight shuffle | **NONE** | **Missing**: Packets are sent in strict monotonic RTP sequence number order ($N, N+1, N+2$). |
| **Burst Loss Outages** | $200\text{ ms}$ link drop | **NONE** | **Missing**: Cannot simulate temporary link drop bursts (e.g. 12 consecutive dropped frames at 60 FPS). |
| **Bandwidth Capping** | Rate limiting | **NONE** | **Missing**: Transmits at unthrottled burst rate during frame bursts, lacking token-bucket cap simulation. |

### 2.2 Receiver Transport & Depacketizer Audit (`desktop/core/`)

1. **Jitter & Reorder Handling in `RtpHevcDepacketizer` (`desktop/core/rtp_hevc.cpp`)**:
   - **Sequence Extension**: Lines 111–123 correctly use signed 16-bit deltas (`static_cast<int16_t>(view.seq - static_cast<uint16_t>(highestSeq_))`) to extend RTP sequence numbers wrap-safely.
   - **Reorder Buffer**: Lines 176–188 manage a reorder map `pending_` and release packets when contiguous sequence numbers arrive or when `reorderCapacity_` is exceeded.
   - **Jitter Metric Calculation**: Lines 408–421 compute RFC 3550 inter-arrival jitter in 90 kHz clock units (`stats_.jitter += (fabs(d) - stats_.jitter) / 16.0`).
2. **Playout Buffer Timestamp Rollover Bug (`desktop/core/playout_buffer.cpp`)**:
   - Line 18: `std::upper_bound(queue_.begin(), queue_.end(), rtpTimestamp, [](uint32_t ts, const PlayoutFrame& f) { return ts < f.rtpTimestamp; });`
   - *Issue*: Direct scalar comparison `ts < f.rtpTimestamp` fails when the 32-bit RTP timestamp wraps around ($0xFFFFFFFF \to 0x00000000$), causing newly arrived wrapped frames to be inserted at the beginning of the playout queue instead of the end.
   - *Fix*: Replace with signed modular comparison: `static_cast<int32_t>(ts - f.rtpTimestamp) < 0`.

---

## 3. Forensic Audit of Reconnection Logic (< 3s SLA Target)

### 3.1 Receiver Mid-Stream Restart & Recovery Audit

#### A. C++ Core Client (`desktop/core/phonecam_client.cpp`)
- **TCP Control Thread (`controlThreadFunc`, Lines 386–434)**:
  - When a TCP connection is severed, `recv()` returns $\le 0$. Line 392 sets `running_ = false` and exits `controlThreadFunc`.
  - *Vulnerability*: `PhoneCamClient` has **no reconnection loop**. Once `running_` becomes `false`, all worker threads (`keepaliveThread_`, `playoutThread_`) exit, leaving the client in a permanently stopped state.
- **UDP Control Thread (`controlThreadFunc`, Lines 364–385)**:
  - If the sender phone reboots or app restarts, `recvfrom()` may continue blocking or receiving stale packets. The client never resets its session state or re-issues `connect` handshakes automatically.
- **Deadlock Hazard in `PhoneCamClient::stop()` (Lines 286–308)**:
  - `stop()` calls `.join()` on `controlThread_`, `mediaThread_`, `keepaliveThread_`, and `playoutThread_`.
  - If an error callback or handler executing inside `controlThread_` or `mediaThread_` triggers client cleanup/stop, calling `.join()` on `std::this_thread::get_id()` results in an immediate thread self-join deadlock or crash.

#### B. Windows Receiver (`desktop/windows/src/main.cpp`)
- Lines 1215–1237 instantiate `PhoneCamClient` and call `client->start(...)`. If `start()` returns false or if `clientPtr->getStats()` indicates network starvation, the main loop in `runReceiver` continues sleeping (Line 1374) until `allSinksClosed` or `maxFrames` is reached. It lacks an active monitoring and auto-reconnect trigger loop.

#### C. macOS Receiver (`desktop/macos/src/main.mm`)
- Lines 363–367 (`AppDelegate`) terminate the application (`[NSApp terminate:nil]`) if `client_->start()` fails, offering zero auto-recovery capability.

### 3.2 Phone Sender Mid-Stream Restart & Recovery Audit

#### A. Android Sender (`com.phonecam.stream4k.Stream4kController`)
- **Keepalive Timeout Misconfiguration (Line 206)**:
  - `if (System.currentTimeMillis() - lastMessageTime > 5000)`: Timeout is set to **5.0 seconds**. To achieve a $\le 3.0\text{s}$ total recovery SLA, detection must occur within $\le 1.5\text{ seconds}$.
- **TCP Control Listener Socket Re-Use (`tcpControlLoop`, Lines 271–326)**:
  - Line 273: `java.net.ServerSocket(CONTROL_PORT)` does not explicitly enable `setReuseAddress(true)` before binding. Rapid restarts can throw `BindException`.
  - Line 301: `input.readByte()` on `client.getInputStream()` has no read timeout set (`client.soTimeout = 0`). If a receiver disconnects ungracefully (cable disconnect), the Android TCP worker thread remains blocked indefinitely in `readByte()`, preventing new connection accepts.
- **Race Condition during Dynamic Ladder Re-Start (Line 508)**:
  - `Thread { start(nextLadder, ip, port) }.start()`: Invokes `stopStreaming()` and `start()` on an unmanaged ad-hoc thread, racing against active encoding callbacks on `MediaCodec` threads.

#### B. iOS Sender (`ios/PhoneCamSend/ControlClient.swift`)
- **Keepalive Timer (Line 541)**:
  - `Date().timeIntervalSince(self.lastMessageTime) > 5.0`: Same 5.0-second timeout defect as Android.
- **TCP Connection Cancellation**:
  - Lines 192–211 handle `NWConnection` state changes. When `tcpConnection` enters `.failed` or `.cancelled`, it resets `tcpConnection = nil`, but does not notify the UI or force an active re-listen state reset.

---

## 4. Technical Design Specification: Hostile Network Soak Harness Extension

To thoroughly evaluate 4K60 video streaming stability under real-world WiFi conditions, `desktop/tests/phonecam_soak_sender.cpp` and `scripts/soak_4k60.sh` must be expanded with four network impairment injection modules.

```
+-----------------------------------------------------------------------------------+
|                        Hostile Network Impairment Engine                          |
+-----------------------------------------------------------------------------------+
|  [HEVC Packetizer] ---> [Bandwidth Cap (Token Bucket)] ---> [Burst Loss Outage]   |
|                                                                    |              |
|  [Media Socket]   <--- [Jitter Delay Queue (±30ms)]   <--- [Packet Reordering]   |
+-----------------------------------------------------------------------------------+
```

### 4.1 CLI Argument Extensions
The `phonecam-soak-sender` binary will support the following CLI arguments:
```bash
phonecam-soak-sender --file <path.hevc> \
  [--inject-loss <pct>] \
  [--jitter-ms <ms>] \
  [--reorder-pct <pct>] \
  [--burst-loss <interval_ms>,<duration_ms>] \
  [--bw-cap-mbps <mbps>]
```

### 4.2 Algorithmic Impairment Specifications

#### 1. Jitter Injection Engine ($\pm 30\text{ ms}$)
- **Parameter**: `--jitter-ms <max_ms>` (Default: 0 ms; Target: 30 ms).
- **Mechanism**: Maintains a time-ordered delay queue `std::priority_queue<DelayedPacket>`.
- **Delay Formula**: For each RTP packet $k$, compute scheduled transmission time $T_{send}(k) = T_{now} + \Delta t_{jitter}$, where $\Delta t_{jitter} \sim \mathcal{U}(0, \text{jitter\_ms})$.
- **Dispatch**: A dedicated transmission thread pops and sends packets whose $T_{send}(k) \le T_{current\_time}$.

#### 2. Packet Reordering Engine
- **Parameter**: `--reorder-pct <pct>` (Target: 5%).
- **Mechanism**: When a packet $P_n$ is processed:
  - Roll pseudo-random number $r \in [0, 100)$.
  - If $r < \text{reorder\_pct}$, swap $P_n$ with the next packet $P_{n+1}$ in the frame packet list, transmitting $P_{n+1}$ before $P_n$.

#### 3. Burst Loss Outage Simulator ($200\text{ ms}$ Drops)
- **Parameter**: `--burst-loss <interval_ms>,<duration_ms>` (e.g. `--burst-loss 5000,200`).
- **State Machine**:
  - `STATE_NORMAL`: Packets pass through. If $T_{elapsed} \pmod{\text{interval}} < \text{duration}$, transition to `STATE_OUTAGE`.
  - `STATE_OUTAGE`: Drop 100% of outgoing media packets for the specified duration ($200\text{ ms}$, equivalent to 12 frames at 60 FPS). Log outage event.

#### 4. Token Bucket Bandwidth Limiter
- **Parameter**: `--bw-cap-mbps <mbps>` (Target: 15 Mbps cap).
- **Algorithm**: Token Bucket algorithm with capacity $C = \text{bw\_cap\_bytes\_per\_sec} \times 0.05$ (50ms burst allowance).
- **Token Refill**: Tokens accumulated $\Delta N = \text{rate} \times \Delta t$.
- **Action**: If packet size $S > N_{tokens}$, delay packet transmission until sufficient tokens accumulate or drop packet if queue overflows.

---

## 5. Technical Design Specification: 3-Second Automatic Reconnection State Machine

To guarantee continuous recovery from wireless interference, socket drops, and app/receiver mid-stream restarts, a unified 6-state connection state machine must be implemented in the C++ receiver core (`PhoneCamClient`) and both phone senders (Android & iOS).

### 5.1 Formal State Machine Lifecycle

```
    +----------------------------------------------------------------+
    |                                                                |
    v                                                                |
[DISCONNECTED] ---> (connect()) ---> [CONNECTING]                    |
      ^                                  |                           |
      |                                  v                           |
  (Timeout > 3s)                 [HANDSHAKING]                       |
      |                                  | (connect_ack & start_ack) |
      |                                  v                           |
[RECONNECTING] <--- (Heartbeat Drop) <--- [STREAMING]                |
      |             or Socket Error                                  |
      +--------------------------------------------------------------+
```

| State | Description | Transition Trigger | Next State |
| :--- | :--- | :--- | :--- |
| **`DISCONNECTED`** | Initial state. Sockets unbound/closed. | Application calls `start()` | `CONNECTING` |
| **`CONNECTING`** | Creating sockets, establishing TCP connection or binding UDP. | TCP connected / UDP socket bound | `HANDSHAKING` |
| **`HANDSHAKING`** | Exchanging `ping`/`pong`, `connect`/`connect_ack`, `start`/`start_ack`. | `start_ack` received | `STREAMING` |
| **`STREAMING`** | Active media streaming, ABR feedback loop, latency tracking. | No heartbeat for $1.5\text{s}$ OR socket error | `RECONNECTING` |
| **`RECONNECTING`**| Non-blocking teardown, socket re-creation (`SO_REUSEADDR`), exponential backoff. | Handshake success ($t \le 3.0\text{s}$) <br> Max retries / Timeout ($t > 3.0\text{s}$) | `STREAMING` <br> `DISCONNECTED` |

### 5.2 Fast Heartbeat & Reconnection Protocol Specification

1. **Heartbeat Interval**: $1.0\text{ second}$ ping/pong or feedback transmission.
2. **Failure Detection Threshold**: $1.5\text{ seconds}$ ($1500\text{ ms}$). If no media packets or control messages arrive within $1500\text{ ms}$, immediately trigger `RECONNECTING`.
3. **Recovery Sequence Timeline (Total SLA $\le 3.0\text{ seconds}$)**:
   - **$t = 0.00\text{ s}$**: Network impairment / link drop occurs.
   - **$t = 1.50\text{ s}$**: Heartbeat monitor detects missing traffic. State changes to `RECONNECTING`.
   - **$t = 1.60\text{ s}$**: Receiver tears down old sockets non-blockingly, sets `SO_REUSEADDR`, and re-creates control/media sockets.
   - **$t = 1.80\text{ s}$**: Receiver sends new `connect` JSON message to sender port 47822.
   - **$t = 2.10\text{ s}$**: Receiver receives `connect_ack`, sends `start` message.
   - **$t = 2.30\text{ s}$**: Receiver receives `start_ack`, sends immediate `PLI` (Picture Loss Indication) keyframe request.
   - **$t = 2.60\text{ s}$**: Sender encoder forces IDR keyframe; media pipeline resumes playout cleanly.
   - **Result**: Recovery completed in **$2.60\text{ seconds}$** ($\le 3.0\text{s}$ requirement satisfied).

---

## 6. Proposed Code Changes & Implementation Specs

### 6.1 Patch Proposal for `desktop/core/phonecam_client.h`

Add state machine enum and heartbeat tracking variables to `PhoneCamClient`:

```cpp
// Add to phonecam_client.h
enum class ClientState {
    Disconnected,
    Connecting,
    Handshaking,
    Streaming,
    Reconnecting
};

class PhoneCamClient {
public:
    ClientState getState() const { return state_; }

private:
    void transitionTo(ClientState newState);
    bool performReconnection();

    std::atomic<ClientState> state_{ClientState::Disconnected};
    std::chrono::steady_clock::time_point lastPacketReceivedTime_;
    std::mutex stateMutex_;
};
```

### 6.2 Patch Proposal for `desktop/core/playout_buffer.cpp`

Fix timestamp wraparound sorting bug in `PlayoutBuffer::push()`:

```cpp
// Line 18 in desktop/core/playout_buffer.cpp
// REPLACE:
// auto it = std::upper_bound(queue_.begin(), queue_.end(), rtpTimestamp,
//     [](uint32_t ts, const PlayoutFrame& f) {
//         return ts < f.rtpTimestamp;
//     });

// WITH:
auto it = std::upper_bound(queue_.begin(), queue_.end(), rtpTimestamp,
    [](uint32_t ts, const PlayoutFrame& f) {
        return static_cast<int32_t>(ts - f.rtpTimestamp) < 0;
    });
```

### 6.3 Patch Proposal for Android `Stream4kController.kt`

1. Update Keepalive Timeout to 1.5s (Line 206):
```kotlin
// In Stream4kController.kt:206
// CHANGE:
// if (System.currentTimeMillis() - lastMessageTime > 5000)
// TO:
if (System.currentTimeMillis() - lastMessageTime > 1500) {
    Log.w(TAG, "Keepalive timeout (1.5s). Triggering auto-reconnection state reset.")
    stopStreaming()
    // Remain listening on control socket for fast reconnect
}
```

2. Enable `SO_REUSEADDR` & Socket Read Timeout on TCP ServerSocket (Lines 273–285):
```kotlin
// In Stream4kController.kt:273
val serverSocket = java.net.ServerSocket().apply {
    reuseAddress = true
    bind(java.net.InetSocketAddress(CONTROL_PORT))
}
// In tcpControlLoop:
client.soTimeout = 2000 // 2-second socket read timeout to prevent thread hanging
```

### 6.4 Patch Proposal for iOS `ControlClient.swift`

Update Keepalive Timer (Line 541):
```swift
// In ControlClient.swift:541
// CHANGE:
// Date().timeIntervalSince(self.lastMessageTime) > 5.0
// TO:
if self.activeLadder != nil && Date().timeIntervalSince(self.lastMessageTime) > 1.5 {
    print("ControlClient: Keepalive timeout (1.5s). Resetting connection state for fast recovery.")
    self.activeLadder = nil
    DispatchQueue.main.async {
        self.delegate?.controlClientDidReceiveStop(self)
    }
}
```

---

## 7. Verification Method

To independently verify the hostile network soak harness extension and the 3-second automatic reconnection state machine in subsequent rounds:

1. **Hostile Network Soak Verification Command**:
   ```bash
   # Build desktop test binaries
   cmake -B build -S desktop && cmake --build build --config Release
   
   # Run hostile soak sender with 30ms jitter, 5% reordering, 200ms outage every 5s, 15Mbps cap
   ./build/tests/Release/phonecam-soak-sender --file test_4k60.hevc \
     --jitter-ms 30 --reorder-pct 5 --burst-loss 5000,200 --bw-cap-mbps 15 &
   
   # Run receiver and verify post-impairment frame recovery
   ./build/windows/Release/phonecam-receiver.exe --connect 127.0.0.1 --frames 3600 --no-preview
   ```

2. **Reconnection Recovery Time Command**:
   - Simulate a network disconnect by killing the sender process mid-stream or pulling the network cable for 1.0s.
   - Inspect receiver log timestamps for:
     `[State] STREAMING -> RECONNECTING -> HANDSHAKING -> STREAMING`.
   - Invalidation Condition: Time delta between disconnect and clean video frame decode must be $\le 3000\text{ ms}$.

---
*Report completed by Explorer 2.*
