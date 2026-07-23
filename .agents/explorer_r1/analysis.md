# PhoneCamRedux 4K60 Continuous Improvement — Round 1 Comprehensive Analysis

**Author:** Explorer 1  
**Date:** 2026-07-21  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1`

---

## 1. Executive Summary

This report provides a comprehensive architectural audit, defect scan, protocol design, congestion control specification, and latency measurement strategy for Round 1 of the PhoneCamRedux 4K60 continuous improvement effort. 

Key discoveries and designs include:
1. **Specification & Code Drift Audits**: Identified documentation discrepancies regarding sender NACK history size (documented as 65,536 packets in history notes vs 256 in production code), missing 1080p30 ladder definitions, and incomplete ABR metrics in `docs/protocol-4k60.md`.
2. **Critical Bugs Identified**:
   - **NV12 Plane-Copy Out-of-Bounds Subresource Bug** in `desktop/windows/src/main.cpp` (lines 1037-1038) where `CopySubresourceRegion` accesses invalid subresource index 1 on a single-element texture array.
   - **TexturePool Race / Stale Texture Pollution Bug** in `desktop/windows/src/main.cpp` where resolution changes allow stale 4K textures from pre-reset frames to pollute a newly initialized 1080p pool.
   - **NACK Ring Buffer Overflow at 4K60**: 256-packet capacity represents only ~82 ms of video history at 35 Mbps, causing silent packet drop recovery failures under RTTs > 80 ms.
3. **ABR & GCC Receiver Feedback Wire Specification**: Designed a 32-byte binary wire specification alongside a backward-compatible JSON extension incorporating loss fraction, inter-arrival jitter, NACK rate, RTT, arrival delta, and congestion state (`normal`, `overuse`, `underuse`).
4. **4-Tier Bitrate Adaptation Ladder Rules**: Formulated deterministic step-down (fast congestion response with hysteresis) and step-up rules spanning 4K60 (25-40 Mbps) $\rightarrow$ 4K30 (15-25 Mbps) $\rightarrow$ 1080p60 (8-15 Mbps) $\rightarrow$ 1080p30 (4-8 Mbps).
5. **End-to-End Latency Instrumentation**: Designed a zero-overhead capture-to-render timestamp embedding scheme (RTP header extension / SEI NALU) with percentile tracking (p50/p95).

---

## 2. Codebase & Prior Claims Audit

### 2.1 Specification, Documentation & Code Drift Analysis

| Feature / Metric | Protocol Spec (`docs/protocol-4k60.md`) | Verification Doc (`docs/verification-4k60.md`) | Source Code Implementation | Drift Status |
| :--- | :--- | :--- | :--- | :--- |
| **NACK Ring Buffer Size** | 256 packets (§3) | Claimed "65,536-packet ring buffer" (§2 Note) | `history = arrayOfNulls(256)` (`RtpHevcPacketizer.kt:19`, `RtpSwiftPacketizer.swift:19`) | **CRITICAL DRIFT**: Verification doc claims 64k ring buffer, but code only allocates 256 entries. |
| **Ladder Resolutions** | 4K60, 4K30, 1080p60 (§2) | 4K60, 4K30, 1080p60 | 4K60, 4K30, 1080p60 (`Stream4kController.kt`, `ControlClient.swift`) | **GAP**: Backlog P0 requires 1080p30 ($4\text{--}8\text{ Mbps}$), which is missing from spec and code. |
| **ABR Feedback Payload** | `loss_fraction`, `jitter_ms` (§3) | `loss_fraction`, `jitter_ms` | `loss_fraction`, `jitter_ms` (`PhoneCamClient.cpp:260`) | **GAP**: Lacks `nack_rate`, `rtt_ms`, `arrival_delta`, required for WebRTC GCC delay-based control. |
| **Windows Receiver Res** | Defaulted to 720p30 in CLI | Documented initial 720p cap fixed to CLI flags | `main.cpp` supports `--width`, `--height`, `--fps`, `--softcam-scale` | **VERIFIED**: Code matches updated verification doc. |

---

### 2.2 Critical Bug & Vulnerability Findings

#### Bug 1: Out-of-Bounds Subresource Access in D3D11 NV12 Plane Copy
- **File & Lines**: `desktop/windows/src/main.cpp:1037-1038`
- **Code Observation**:
  ```cpp
  g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);
  g_d3d11Context->CopySubresourceRegion(intermediateTex, 1, 0, 0, 0, decTex, decDesc.ArraySize + slice, nullptr);
  ```
- **Technical Mechanism**:
  `intermediateTex` is instantiated by `TexturePool` with `ArraySize = 1` and `MipLevels = 1` using `DXGI_FORMAT_NV12`. A single NV12 texture contains only **1 subresource** (index 0), which encompasses both Y and UV interleaved data. Calling `CopySubresourceRegion` with `DstSubresource = 1` attempts to write past the allocated subresource array boundary. Furthermore, `decDesc.ArraySize + slice` calculates an out-of-bounds `SrcSubresource` for FFmpeg's decoder texture array (`decTex`).
- **Impact**: The D3D11 debug layer flags `INVALID_CALL`, line 1038 silently fails or drops UV data, corrupting chroma planes during GPU copy.

#### Bug 2: TexturePool Race & Stale Texture Pollution
- **File & Lines**: `desktop/windows/src/main.cpp:972`, `1022-1025`, `1283`
- **Code Observation**:
  ```cpp
  // Resolution change triggers pool reset:
  if (g_nv12Pool.width != decoded->width || g_nv12Pool.height != decoded->height) {
    g_nv12Pool.release();
    g_nv12Pool.init(g_d3d11Device, decoded->width, decoded->height, DXGI_FORMAT_NV12);
  }
  // Main thread returns processed texture:
  {
    std::lock_guard<std::mutex> qLock(queueMutex);
    g_nv12Pool.put(df.gpuTexture);
  }
  ```
- **Technical Mechanism**:
  When adaptive bitrate ladder transitions occur (e.g. 4K $\rightarrow$ 1080p), the decode callback resets `g_nv12Pool` to 1080p. However, `frameQueue` concurrently holds `DecodedFrame` references created before the reset (containing 4K textures). When `g_nv12Pool.put()` is called by the main thread on these old frame textures, the 4K texture pointer is pushed back into the newly initialized 1080p pool list.
- **Impact**: Subsequent `g_nv12Pool.get()` calls return a 4K texture into a 1080p D3D11 video processor pipeline, leading to DXGI/D3D11 resource dimension mismatches, rendering artifacts, or access violations.

#### Bug 3: Packetizer Ring Buffer Truncation & NACK Failure at High Bitrates
- **File & Lines**: `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt:19`, `ios/PhoneCamSend/RtpSwiftPacketizer.swift:19`
- **Code Observation**:
  `private val history = arrayOfNulls<ByteArray>(256)`
- **Technical Mechanism**:
  At 4K60 35 Mbps with MTU 1400 bytes, average throughput is ~3,125 RTP packets/second. A 256-element history buffer wraps around every:
  $$\Delta t = \frac{256}{3125} \approx 81.9 \text{ ms}$$
  If network round-trip time (RTT) + receiver jitter buffer delay exceeds ~80 ms, NACK retransmit requests received by the sender reference sequence numbers that have already been overwritten in the 256-element ring buffer.
- **Impact**: Retransmissions fail under higher RTT links ($\ge 80 \text{ ms}$), rendering NACK recovery ineffective over real WiFi networks.

---

## 3. ABR & GCC Receiver Feedback Mechanism Design

To enable sender-side congestion adaptation over unconditioned wireless networks, receiver feedback must combine loss-based signals with Google Congestion Control (GCC) delay-based metrics.

### 3.1 Receiver Feedback Metrics
The receiver computes metrics over a sliding observation window ($T_{window} = 100\text{--}250 \text{ ms}$):
1. **Loss Fraction ($L$)**: $L = \frac{N_{lost}}{N_{expected}} \in [0.0, 1.0]$.
2. **Inter-arrival Jitter ($J_{ms}$)**: Exponentially smoothed inter-arrival time variation (RFC 3550).
3. **NACK Request Rate ($R_{nack}$)**: Number of NACK requests emitted per second.
4. **Round Trip Time ($RTT_{ms}$)**: Delay measured via timestamp echo.
5. **Arrival Time Delta ($\Delta m_i$)**: One-way delay variation gradient:
   $$\Delta m_i = (T_{recv, i} - T_{recv, i-1}) - (T_{send, i} - T_{send, i-1})$$
6. **Delay Congestion State**: Categorized as `NORMAL`, `OVERUSE` ($\Delta m_i > \gamma$), or `UNDERUSE`.

---

### 3.2 Binary Wire Format Specification (32 Bytes)

For UDP transport where low overhead and zero JSON parsing latency are critical, receiver feedback packets are formatted as a fixed 32-byte binary payload:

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

#### Field Layout Table
| Offset (Bytes) | Field Name | Type | Description |
| :--- | :--- | :--- | :--- |
| `0..1` | Magic | `uint8[2]` | `'F'`, `'B'` (`0x46`, `0x42`) |
| `2` | Version | `uint8` | Protocol version (`0x01`) |
| `3` | Type | `uint8` | Packet type (`0x01` = Feedback) |
| `4..7` | Sequence Number | `uint32_be` | Monotonic feedback packet index |
| `8..9` | Loss Fraction | `uint16_be` | $L \times 65535$ ($0 = 0\%$, $65535 = 100\%$) |
| `10..11` | NACK Count | `uint16_be` | Count of NACK sequence IDs requested since last report |
| `12..15` | Jitter | `uint32_be` | RFC 3550 jitter in Q16.16 fixed point (ms) |
| `16..19` | RTT | `uint32_be` | Measured RTT in Q16.16 fixed point (ms) |
| `20..23` | Arrival Delta | `int32_be` | Inter-arrival delay gradient in signed Q16.16 (ms) |
| `24..27` | Timestamp Echo | `uint32_be` | Low 32-bits of latest RTP sender timestamp |
| `28..31` | CRC32 | `uint32_be` | IEEE 802.3 CRC32 of bytes `0..27` |

---

### 3.3 JSON Wire Format Extension

For backward compatibility with existing control listeners (`docs/protocol-4k60.md` §3), the JSON `feedback` message schema is expanded:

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

---

## 4. Bitrate Ladder & Transition Rules

### 4.1 Bitrate Ladder Specification

| Tier | Profile Name | Resolution | FPS | Target Bitrate | Bitrate Floor | Bitrate Ceiling |
| :---: | :--- | :---: | :---: | :---: | :---: | :---: |
| **0** | **4K60 HEVC** | $3840 \times 2160$ | 60 | **35.0 Mbps** | 25.0 Mbps | 40.0 Mbps |
| **1** | **4K30 HEVC** | $3840 \times 2160$ | 30 | **20.0 Mbps** | 15.0 Mbps | 25.0 Mbps |
| **2** | **1080p60 HEVC** | $1920 \times 1080$ | 60 | **12.0 Mbps** | 8.0 Mbps | 15.0 Mbps |
| **3** | **1080p30 HEVC** | $1920 \times 1080$ | 30 | **6.0 Mbps** | 4.0 Mbps | 8.0 Mbps |

---

### 4.2 Step-Down Transition Logic (Congestion Avoidance & Recovery)

Transitions down the ladder occur aggressively to prevent stream collapse:

1. **Immediate Emergency Step-Down (Outage Guard)**:
   - **Trigger**: `loss_fraction > 0.05` (5%) OR `nack_rate > 50 / s` in a single 250 ms report.
   - **Action**: Immediately reduce bitrate by 25%. If bitrate falls below the current tier floor, step down **1 full tier** immediately (e.g., Tier 0 $\rightarrow$ Tier 1) and force an IDR keyframe (PLI).
2. **In-Tier Bitrate Throttling (Moderate Loss)**:
   - **Trigger**: `loss_fraction > 0.02` (2%) for 2 consecutive reports (500 ms).
   - **Action**: Reduce target bitrate by 10% per step.
   - **Tier Floor Transition**: If bitrate reaches the minimum floor of the current tier (e.g. 25.0 Mbps for 4K60), step down to the next lower tier (Tier 1: 4K30 at 25.0 Mbps).
3. **Delay-Based Queue Draining (GCC Overuse Signal)**:
   - **Trigger**: `arrival_delta_ms > 15.0 ms` OR `congestion_state == "overuse"` for 3 consecutive reports (~750 ms), even if `loss_fraction == 0`.
   - **Action**: Reduce bitrate by 15% to drain network queue before packet drops occur.
4. **High RTT / Buffer Bloat Response**:
   - **Trigger**: `rtt_ms > 150 ms` OR `jitter_ms > 30.0 ms` for $> 2.0 \text{ s}$.
   - **Action**: Cap maximum encoder bitrate to tier floor; step down 1 tier if elevated RTT persists.

---

### 4.3 Step-Up Transition Logic (Probing & Recovery)

Transitions up the ladder occur cautiously to avoid bandwidth oscillation:

1. **Prerequisite Conditions (All must hold)**:
   - `loss_fraction < 0.005` (0.5%)
   - `jitter_ms < 10.0 ms`
   - `rtt_ms < 50.0 ms`
   - `arrival_delta_ms <= 2.0 ms` (`congestion_state == "normal"` or `"underuse"`)
2. **In-Tier Bitrate Increment**:
   - **Requirement**: Prerequisites sustained for **10 consecutive reports** (2.5 seconds).
   - **Action**: Increase encoder bitrate by $+5\text{--}10\%$ up to tier ceiling.
3. **Cross-Tier Step-Up**:
   - **Requirement**: Current bitrate sustained at top ceiling of current tier for **20 consecutive reports** (5.0 seconds).
   - **Action**: Step up 1 ladder tier (e.g., Tier 2 $\rightarrow$ Tier 1). Initial bitrate in new tier is set to the **minimum target** of that tier to evaluate stability before further ramp-up.

---

## 5. Protocol Documentation & Test Vector Plan

### 5.1 Updates Required for `docs/protocol-4k60.md`
1. **Section 2 (Control Channel)**:
   - Add Tier 3 ($1920\times 1080 @ 30 \text{ fps}$, 6.0 Mbps) to capability discovery and session initialization parameters.
2. **Section 3 (Reliability & Adaptation)**:
   - Document 32-byte Binary Wire Feedback specification and updated JSON schema v1.1.
   - Update NACK ring buffer specification from 256 entries to 4,096 entries (or $1.5 \times \text{RTT} \times \text{packet\_rate}$).
3. **Section 6 (End-to-End Latency Extension)**:
   - Document 4-byte RTP extension header format for capture timestamp propagation.

### 5.2 Test Vectors Outline (`docs/protocol-vectors/`)
New test vector fixtures will be added to ensure conformance across all platforms:
- `docs/protocol-vectors/feedback_binary_spec.hex`: Hex dump of valid 32-byte binary feedback packet.
- `docs/protocol-vectors/feedback_extended_json.hex`: Hex dump of JSON v1.1 feedback message.
- `docs/protocol-vectors/ladder_1080p30_connect.hex`: Hex dump of `connect` message requesting 1080p30.
- `docs/protocol-vectors/rtp_timestamp_ext.hex`: Hex dump of RTP packet with capture timestamp header extension.

---

## 6. End-to-End Latency Instrumentation Design

### 6.1 Timestamp Embedding Strategy
To measure true capture-to-render latency without modifying video payload data:
1. **Capture Timestamp Source**:
   - Android: `Image.getTimestamp()` (nanoseconds) converted to microsecond monotonic time $T_{cap\_us}$.
   - iOS: `CMSampleBufferGetPresentationTimeStamp()` converted to $T_{cap\_us}$.
2. **RTP Header Extension (RFC 5285 One-Byte Header)**:
   - Set Header Extension Bit ($X=1$) in RTP header.
   - Extension Header: `Profile=0xBEDE`, `Length=1` (32 bits).
   - Payload: 32-bit low-order bits of capture timestamp $T_{cap\_us} \pmod{2^{32}}$.

---

### 6.2 Latency Percentile Calculation (p50 / p95)
1. **Measurement Points**:
   - $T_{cap}$: Frame capture time on sender.
   - $T_{recv}$: First RTP packet arrival time at receiver socket.
   - $T_{render}$: Surface present / DXGI swapchain submit time at receiver.
2. **Calculation**:
   $$\text{Latency}_{E2E} = T_{render} - T_{cap}$$
3. **Percentile Estimator**:
   - Receiver maintains a 1,000-sample sliding reservoir of frame latencies.
   - Computes `p50` (median) and `p95` (95th percentile) values every 1 second.
   - Logged in stats: `[Stats] Latency E2E: p50=32ms, p95=48ms`.

---

## 7. Next Steps & Recommendations for Implementers

1. **Fix D3D11 Plane Copy Bug**: Correct line 1038 in `desktop/windows/src/main.cpp` to avoid out-of-bounds subresource index access.
2. **Fix TexturePool Race**: Ensure `TexturePool::release()` and `put()` synchronize properly across resolution changes.
3. **Expand NACK Ring Buffer**: Increase sender packet history buffer from 256 to 4,096 packets in Android and iOS sender implementations.
4. **Implement 1080p30 Tier & Binary Feedback**: Update protocol spec, test vectors, and implement 4-tier ABR logic across Android, iOS, C++ core, macOS, and Windows receivers.
