# PhoneCam 4K60 HEVC Streaming Protocol Specification

This document defines the wire protocol for high-performance, low-latency 4K60 HEVC streaming over WiFi and USB cable connections between PhoneCam senders (Android/iOS) and receivers (Windows/macOS).

---

## 1. Media Transport (UDP)

For WiFi streaming, video data is packetized into RTP packets and sent over UDP to the receiver's media port (default: `5004`).

### RTP Packet Format
RTP packets carry HEVC (H.265) payloads according to **RFC 7798**.
- **Payload Type (PT):** `96` (Dynamic HEVC payload type).
- **Marker (M) Bit:** Set to `1` on the last RTP packet of a video access unit (frame); set to `0` otherwise.
- **Timestamp:** 90 kHz clock. Sequence number rollover and timestamp calculations must align with standard RTP.
- **Sequence Number:** 16-bit sequence number, incrementing by 1 for each packet sent.

### HEVC Packetization Modes
- **Single NAL Unit Mode:** If a NAL unit fits entirely within the MTU (default MTU = 1400 bytes, including 12-byte RTP header), it is sent as-is.
- **Fragmentation Unit (FU) Mode:** If a NAL unit exceeds the MTU, it is split into multiple FU packets (Type `49`).
  - **FU Indicator (2 bytes):**
    - Byte 0: `(NAL_Type_FU << 1)` with `F` and `nuh_layer_id` bits copied from the original NAL header.
    - Byte 1: `nuh_temporal_id_plus1` from the original NAL header.
  - **FU Header (1 byte):**
    - Bit 7 (S): Start bit (1 on the first fragment, 0 otherwise).
    - Bit 6 (E): End bit (1 on the last fragment, 0 otherwise).
    - Bits 0-5: Original `nal_unit_type`.
  - **Payload:** Raw NAL unit payload fragment.

---

## 2. Control Channel (UDP Port 47822)

The control channel handles handshakes, state control, keepalives, and reliability feedback (NACK, PLI, ABR). All control packets are JSON payloads.

### Bitrate Adaptation Ladder

The protocol supports a deterministic 4-tier bitrate adaptation ladder spanning 4K60 down to 1080p30:

| Tier | Profile Name | Resolution | FPS | Target Bitrate | Bitrate Floor | Bitrate Ceiling |
| :---: | :--- | :---: | :---: | :---: | :---: | :---: |
| **0** | **4K60 HEVC** | 3840x2160 | 60 | **35.0 Mbps** | 25.0 Mbps | 40.0 Mbps |
| **1** | **4K30 HEVC** | 3840x2160 | 30 | **20.0 Mbps** | 15.0 Mbps | 25.0 Mbps |
| **2** | **1080p60 HEVC** | 1920x1080 | 60 | **12.0 Mbps** | 8.0 Mbps | 15.0 Mbps |
| **3** | **1080p30 HEVC** | 1920x1080 | 30 | **6.0 Mbps** | 4.0 Mbps | 8.0 Mbps |

### JSON Handshake Flow

#### 1. Capability Discovery (PING/PONG)
The client sends a `ping` to discover or check the status of the sender.
- **Client -> Server `PING`**:
  ```json
  {
    "version": "1.0",
    "type": "ping"
  }
  ```
- **Server -> Client `PONG`**:
  ```json
  {
    "version": "1.0",
    "type": "pong",
    "device_name": "Android Phone",
    "capabilities": {
      "ladder": [
        {"width": 3840, "height": 2160, "fps": 60, "bitrate": 35000000},
        {"width": 3840, "height": 2160, "fps": 30, "bitrate": 25000000},
        {"width": 1920, "height": 1080, "fps": 60, "bitrate": 12000000},
        {"width": 1920, "height": 1080, "fps": 30, "bitrate": 6000000}
      ]
    },
    "state": "idle"
  }
  ```

#### 2. Session Init (CONNECT)
The client requests to start a session with a specific resolution and frame rate.
- **Client -> Server `connect`**:
  ```json
  {
    "version": "1.0",
    "type": "connect",
    "selected_ladder": {"width": 3840, "height": 2160, "fps": 60},
    "transport": "udp",
    "stream_port": 5004
  }
  ```
- **Server -> Client `connect_ack`**:
  ```json
  {
    "version": "1.0",
    "type": "connect_ack",
    "status": "success",
    "selected_ladder": {"width": 3840, "height": 2160, "fps": 60, "bitrate": 35000000}
  }
  ```

#### 3. Stream Control (START/STOP)
- **Client -> Server `start`**:
  ```json
  {
    "version": "1.0",
    "type": "start"
  }
  ```
- **Client -> Server `stop`**:
  ```json
  {
    "version": "1.0",
    "type": "stop"
  }
  ```

---

## 3. Reliability Layer

### NACK Retransmissions
To handle packet loss, the receiver tracks sequence numbers.
- When a gap in RTP sequence numbers is detected (e.g. received packet `N` when `N-1` was expected), the receiver starts a recovery timer for the missing packet(s).
- If a missing packet does not arrive within a short window (e.g. 10 ms), the receiver sends a `nack` control message.
- **NACK Message Format**:
  ```json
  {
    "version": "1.0",
    "type": "nack",
    "seqs": [8001, 8002]
  }
  ```
- **Sender History Buffer:** The sender must maintain a ring buffer with a minimum capacity of `4,096` transmitted RTP packets (covering ~1.3 seconds of media history at 35 Mbps 4K60 streaming) to guarantee packet drop recovery even under elevated round-trip times (RTT > 80 ms). Upon receiving a `nack`, the sender immediately resends the requested sequence numbers.

### Keyframe Requests (PLI)
If loss is unrecoverable (e.g. missing fragments of a keyframe after max NACK retries), the receiver requests a new keyframe.
- **PLI Message Format**:
  ```json
  {
    "version": "1.0",
    "type": "pli"
  }
  ```
- Upon receipt of a `pli` message, the sender forces the encoder to generate an IDR keyframe (using `PARAMETER_KEY_REQUEST_SYNC_FRAME` on Android or `VTCompressionSessionForceKeyFrame` on iOS).

### Jitter Buffer
The receiver must buffer packet data to smooth out network transit variations.
- **Configurable target delay:** Default `50 ms`.
- Jitter calculation follows RFC 3550:
  \[D(i, j) = (R_j - R_i) - (S_j - S_i)\]
  \[J(i) = J(i-1) + (|D(i-1, i)| - J(i-1))/16\]

### Receiver Feedback Wire Formats (Binary & JSON v1.1)

Receiver feedback combines loss-based metrics with Google Congestion Control (GCC) delay-based signals (`loss_fraction`, `jitter_ms`, `nack_rate`, `rtt_ms`, `arrival_delta_ms`, `congestion_state`). Feedback can be transmitted via UDP using a low-overhead binary wire format or via JSON v1.1.

#### 1. 32-Byte Binary Wire Feedback Packet (UDP Transport)

For UDP transport, feedback packets are formatted as a fixed 32-byte binary payload to eliminate JSON parsing overhead:

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|   Magic 'F'   |   Magic 'B'   |  Version(0x01)|   Type(0x01)  |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     Sequence Number (32-bit BE)               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|  Loss Fraction (16-bit, Q16)  |   NACK Count (16-bit uint)    |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     Inter-arrival Jitter (Q16.16 ms)          |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         RTT (Q16.16 ms)                       |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                   Arrival Delta (Signed Q16.16 ms)            |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                   Timestamp Echo (32-bit NTP/90kHz)           |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     CRC32 Checksum (32-bit BE)                |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

##### Field Layout Table
| Offset (Bytes) | Field Name | Type | Description |
| :--- | :--- | :--- | :--- |
| `0..1` | Magic | `uint8[2]` | `'F'`, `'B'` (`0x46`, `0x42`) |
| `2` | Version | `uint8` | Protocol version (`0x01`) |
| `3` | Type | `uint8` | Packet type (`0x01` = Feedback) |
| `4..7` | Sequence Number | `uint32_be` | Monotonic feedback packet sequence index |
| `8..9` | Loss Fraction | `uint16_be` | Loss fraction $L \times 65535$ ($0 = 0\%$, $65535 = 100\%$) |
| `10..11` | NACK Count | `uint16_be` | Count of NACK sequence IDs requested since last report |
| `12..15` | Jitter | `uint32_be` | RFC 3550 jitter in Q16.16 fixed point (ms) |
| `16..19` | RTT | `uint32_be` | Measured RTT in Q16.16 fixed point (ms) |
| `20..23` | Arrival Delta | `int32_be` | Inter-arrival delay gradient in signed Q16.16 fixed point (ms) |
| `24..27` | Timestamp Echo | `uint32_be` | Low 32-bits of latest RTP sender timestamp |
| `28..31` | CRC32 | `uint32_be` | IEEE 802.3 CRC32 of bytes `0..27` |

#### 2. JSON v1.1 Feedback Schema (Control Channel)

For control channel reporting and backward compatibility:
```json
{
  "version": "1.1",
  "type": "feedback",
  "seq": 1024,
  "loss_fraction": 0.015,
  "jitter_ms": 4.5,
  "nack_rate": 12.0,
  "rtt_ms": 18.5,
  "arrival_delta_ms": 1.2,
  "congestion_state": "normal",
  "timestamp_echo": 34567890
}
```

### Bitrate Adaptation (ABR) Rules

The receiver reports metrics every `250 ms`. The sender adapts bitrate using deterministic step-down and step-up rules:

1. **Step-Down Logic (Congestion Avoidance & Recovery)**:
   - **Emergency Step-Down**: If `loss_fraction > 0.05` OR `nack_rate > 50/s`, immediately cut bitrate by 25%. If bitrate drops below current tier floor, step down 1 tier and request an IDR keyframe (PLI).
   - **In-Tier Throttling**: If `loss_fraction > 0.02` for 2 consecutive reports (500 ms), reduce target bitrate by 10% per step down to tier floor. Step down 1 tier if already at floor.
   - **Queue Draining (GCC Overuse)**: If `arrival_delta_ms > 15.0 ms` OR `congestion_state == "overuse"` for 3 consecutive reports (~750 ms), reduce bitrate by 15% to drain network queue before drops occur.
   - **High RTT Guard**: If `rtt_ms > 150 ms` OR `jitter_ms > 30.0 ms` for $> 2.0 \text{ s}$, cap target bitrate to current tier floor.

2. **Step-Up Logic (Probing & Recovery)**:
   - **Prerequisite Conditions**: `loss_fraction < 0.005`, `jitter_ms < 10.0 ms`, `rtt_ms < 50.0 ms`, `arrival_delta_ms <= 2.0 ms` (`congestion_state == "normal"` or `"underuse"`).
   - **In-Tier Increment**: When prerequisites hold for **10 consecutive reports** (2.5 s), increase bitrate by $+5\text{--}10\%$ up to tier ceiling.
   - **Cross-Tier Step-Up**: When current bitrate is sustained at top ceiling of current tier for **20 consecutive reports** (5.0 s), step up 1 ladder tier and start at that tier's target bitrate.

---

## 4. USB Cable Fallback (TCP multiplexing)

For wired connections, a single TCP connection is used for both control messages and media data.

### Connection
- The client connects via TCP to the server's control port `47822` (using `adb forward tcp:47822 tcp:47822` for Android, or `usbmuxd` for iOS).
- Once connected, both control and media messages are sent over this single TCP stream using length-prefixed frames.

### Multiplexed Frame Format
Every frame sent over the TCP socket must be prefixed by a 6-byte header:
```text
+-------------------+-------------------+---------------------------------------+
|  Channel (1 byte) | Reserved (1 byte) |         Length (4 bytes, BE)          |
+-------------------+-------------------+---------------------------------------+
|                                  Payload                                      |
+-------------------------------------------------------------------------------+
```
- **Channel:**
  - `0x01`: Control (JSON message)
  - `0x02`: Media (RTP packet, carrying HEVC slice)
- **Length:** 32-bit big-endian integer specifying the exact size of the payload following the header.

Since TCP is a lossless stream:
- No NACK packets are sent by the client.
- No packet history buffer or retransmissions are required from the sender.
- Jitter buffer target can be set to `0 ms` (minimum latency).

---

## 5. Discovery Protocol

Discovery uses the existing UDP beacon protocol.
- **Port:** `47821`
- **Sender Interval:** Broadcasts every `1` second.
- **Payload Format:** UTF-8 String, fields separated by `|`:
  `PHONECAM|1|<rtsp_url>|<width>|<height>|<fps>|<bitrate>|<device_name>|<pair_code>`
- **Example Payload:**
  `PHONECAM|1|rtsp://192.168.1.100:8554/live|3840|2160|60|35000000|Google Pixel|123456`

---

## 6. End-to-End Latency Instrumentation

To measure capture-to-render latency without modifying video payload data, capture timestamps are propagated via an RTP header extension.

### 4-Byte RTP Header Extension Format
When timestamp propagation is enabled:
1. The Header Extension Bit ($X=1$) is set in the 12-byte RTP header.
2. The extension header uses RFC 5285 / RFC 8285 One-Byte Header profile (`0xBEDE`).
3. **Extension Header (4 bytes)**:
   - Profile: `0xBEDE` (2 bytes)
   - Extension Length: `0x0001` (2 bytes, 1 word of 32 bits payload following header)
4. **Extension Payload (4 bytes)**:
   - Header Element: `0x13` (Byte 0: ID=1 in upper 4 bits `0001`, length-1=3 in lower 4 bits `0011` indicating 4 bytes element total)
   - Value: 24-bit / 32-bit low-order bits of capture timestamp in microseconds ($T_{cap\_us} \pmod{2^{32}}$).

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|       Profile (0xBEDE)        |       Length = 1 (0x0001)     |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| ID=1  | L=3   |       Capture Timestamp Low 24-bits (us)      |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

### Latency Percentile Calculation
- **End-to-End Latency**: Calculated per frame as $\text{Latency}_{E2E} = T_{render} - T_{cap}$, where $T_{cap}$ is extracted from the RTP header extension and $T_{render}$ is recorded when the receiver submits the decoded frame to the display swapchain.
- **Percentile Metrics**: The receiver maintains a 1,000-sample sliding reservoir of frame latencies to calculate `p50` (median) and `p95` (95th percentile) values every 1 second.
