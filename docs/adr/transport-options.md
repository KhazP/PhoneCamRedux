# ADR: Transport Architecture Trade Study & Recommendations

- **Status**: Accepted
- **Date**: 2026-07-22
- **Author**: Transport Architecture Specialist
- **Context Area**: Wireless-First Phone-to-PC Live 4K60 Camera Streaming

---

## 1. Context and Problem Statement

PhoneCamRedux provides ultra-low latency, high-fidelity live video streaming from mobile devices (Android/iOS) to desktop receivers (Windows DirectShow virtual camera, macOS CMIO system camera extension). 

The primary target workflow is **4K60 HEVC (3840x2160 @ 60 FPS)** video transmission with **glass-to-glass latency under 50 ms** over local Wi-Fi networks (802.11ac/ax), alongside a USB multiplexed wired fallback mode for zero-loss operation.

To establish the optimal transport architecture, this trade study compares four protocol candidates:
1. **Custom HEVC / RTP / UDP** (Current PhoneCamRedux primary wireless protocol)
2. **SRT (Secure Reliable Transport)** (Open-source UDT-derived video transport protocol)
3. **WebRTC** (GCC delay-based congestion control + SRTP + ICE/STUN/TURN)
4. **MJPEG / TCP** (Reference / legacy HTTP-style intra-frame streaming mode)

---

## 2. Protocol Candidates Overview

### 2.1 Custom HEVC / RTP / UDP (Current Protocol)
* **Design**: Standard RFC 7798 RTP packetization for H.265 (Single NAL & FU-A fragmentation units) over UDP, accompanied by a bidirectional control channel (UDP port 47822).
* **Reliability & Congestion Control**: Receiver-driven NACK ARQ with ring-buffer packet retransmission (4,096 packets), forced IDR keyframe (PLI) triggers, and deterministic 4-tier Adaptive Bitrate (ABR) ladder (4K60 @ 35 Mbps down to 1080p30 @ 6 Mbps). Integrates 32-byte binary UDP feedback with Google Congestion Control (GCC) inter-arrival delay gradient monitoring (`arrival_delta_ms`).
* **Wired Mode**: Multiplexes RTP media and control JSON into a single TCP connection for USB streaming (`adb forward` / `usbmuxd`) with 0 ms jitter buffer target.

### 2.2 SRT (Secure Reliable Transport)
* **Design**: Low-latency, open-source transport protocol developed by Haivision / SRT Alliance, built on UDT (UDP-based Data Transfer).
* **Reliability & Congestion Control**: Fast ARQ (Selective Repeat NACK + ACK/ACKACK), configurable fixed latency buffer (`SRTO_LATENCY`), and Too-Late Packet Drop (TLPKTDROP) to prevent head-of-line blocking. Includes AES-128/256 encryption and caller/listener/rendezvous connection handshakes.
* **Payload**: Typically wraps MPEG-TS streams or raw elementary streams.

### 2.3 WebRTC (GCC + SRTP)
* **Design**: IETF/W3C standard suite for real-time peer-to-peer interactive communication.
* **Reliability & Congestion Control**: DTLS-SRTP encryption, ICE (STUN/TURN) firewall/NAT traversal, SDP negotiation, dynamic NetEq jitter buffer, and Google Congestion Control (GCC) delay-based bandwidth estimation via Transport-wide Congestion Control (TWCC).
* **Payload**: Dynamic RTP payload mapping for H.264/H.265/VP9/AV1.

### 2.4 MJPEG / TCP (Reference Mode)
* **Design**: Classic Motion JPEG intra-frame stream transmitted over TCP sockets (e.g. HTTP multipart `image/jpeg`).
* **Reliability & Congestion Control**: Relies entirely on underlying TCP windowing and retransmission. No inter-frame temporal compression (every frame is a keyframe).

---

## 3. Trade-Off Evaluation Matrix

| Evaluation Criterion | 1. Custom HEVC/RTP/UDP | 2. SRT (Secure Reliable Transport) | 3. WebRTC (GCC + SRTP) | 4. MJPEG / TCP (Reference) |
| :--- | :--- | :--- | :--- | :--- |
| **Sustained 4K60 Throughput (35-50 Mbps)** | **Excellent** (~1-2% header overhead; direct MediaCodec bitstream pass-through) | **High** (Low overhead, but MPEG-TS container adds ~10% overhead if used) | **High** (SRTP auth tag overhead ~1-3%; excellent GCC bandwidth estimation) | **Poor** (300+ Mbps required for 4K60 JPEG; causes severe Wi-Fi saturation) |
| **Glass-to-Glass Latency** | **30 - 50 ms** (Configurable 10-50 ms jitter buffer; 0 ms on USB) | **50 - 150 ms** (Deterministic buffer tied to RTT safety factor) | **30 - 80 ms** (Adaptive NetEq jitter buffer) | **150 - 2000+ ms** (TCP head-of-line blocking stalls under packet drop) |
| **Loss Recovery & ARQ** | **High** (Sub-10ms selective NACK + 4K packet sender ring buffer + fast PLI) | **Very High** (Advanced ARQ + TLPKTDROP packet expiration) | **Very High** (Hybrid NACK ARQ + FlexFEC + PLI/FIR keyframe refresh) | **Poor** (TCP cumulative ACKs force head-of-line blocking stall) |
| **Firewall & NAT Traversal** | **Moderate** (Requires LAN port open / Windows firewall script; local Wi-Fi only) | **Moderate-High** (Single UDP port; Rendezvous mode handles basic NAT) | **Superior** (Full ICE engine with STUN/TURN traverses enterprise NATs/WAN) | **Moderate** (Standard TCP port connection; works across local subnets) |
| **Mobile Encoder Integration** | **Native / Direct** (Pure Kotlin/Swift zero-dependency MediaCodec/VideoToolbox integration) | **Complex** (Requires cross-compiled `libsrt` C++ binaries & NDK/JNI bindings) | **Extremely Complex** (Large native `libwebrtc` dependency; custom HEVC encoder factory) | **Simple** (Hardware JPEG compressor or YUV conversion; high CPU load) |
| **Implementation & Code Footprint** | **Minimal / Custom** (~500 LOC Kotlin/C++; zero external binary dependencies) | **Medium-High** (~3-5 MB binary dependency per platform + JNI glue) | **Very High** (>15-25 MB binary footprint per platform + signaling server) | **Trivial** (<100 LOC TCP stream handler) |
| **Cross-Platform Support (Android/iOS/PC/macOS)** | **100% Native** (Android Kotlin, iOS Swift, Windows C++, macOS Objective-C++) | **Good** (`libsrt` C library supports Windows, macOS, Android, iOS) | **Universal** (Native C++, web browsers, iOS, Android, macOS, Windows) | **Universal** (Standard TCP sockets supported everywhere) |

---

## 4. In-Depth Technical Analysis

### 4.1 Throughput & Bandwidth Efficiency
- **Custom RTP/UDP**: Transmits raw HEVC Access Units packetized via RFC 7798. IP/UDP (28 bytes) + RTP (12 bytes) + FU-A header (3 bytes) yields an MTU utilization of **97.1%** (1357 bytes payload in 1400 byte MTU). For a 35 Mbps 4K60 video stream, network overhead is $< 0.8 \text{ Mbps}$.
- **SRT**: Adds a 16-byte SRT header. If wrapped in MPEG-TS (188-byte packets with 4-byte headers), transport encapsulation adds ~10-11% overhead, requiring 39 Mbps network throughput for a 35 Mbps video payload. SRT payload raw mode reduces this overhead, but lacks standardized payload descriptors for HEVC NAL parsing without custom headers.
- **WebRTC**: Uses SRTP with AES-128-GCM authentication tags (10 bytes) + RTP header extensions (4-8 bytes for TWCC/capture timestamps). Highly efficient, but GCC bandwidth probing packets (padding) can consume extra burst bandwidth during ramp-up.
- **MJPEG/TCP**: JPEG intra-frame encoding achieves only ~1:10 to 1:15 compression ratios compared to HEVC's 1:100 ratio. A single 4K frame in JPEG format requires ~600-800 KB. At 60 FPS, this equals **288 - 384 Mbps**, saturating standard Wi-Fi 5/6 channels and overloading mobile Wi-Fi chipsets.

### 4.2 Latency & Packet Jitter Handling
- **Custom RTP/UDP**: Implements a lightweight, fixed/adaptive jitter buffer (default target: 50 ms). Because sequence numbers are tracked per-packet, a missing packet instantly triggers a NACK control frame. At 60 FPS, frame intervals are 16.6 ms; a 50 ms buffer allows up to 2 round-trip retransmission attempts on typical Wi-Fi (RTT ~5-15 ms) before frame render deadlines.
- **SRT**: Employs sender-side timestamping (`SRTO_LATENCY`). The receiver holds packets in buffer until their presentation timestamp ($T_{send} + T_{latency}$). While deterministic, setting $T_{latency}$ too low (<30 ms) on jittery Wi-Fi causes TLPKTDROP to drop packets prematurely, leading to decode corruption. Setting it higher (>100 ms) compromises real-time camera responsiveness.
- **WebRTC**: WebRTC's NetEq jitter buffer continuously estimates network jitter using Kalman filtering and dynamically expands/contracts playout delay between 20 ms and 200 ms. Inter-arrival delay gradient monitoring via GCC detects queuing in Wi-Fi access point buffers before actual packet loss occurs, scaling back bitrate preemptively.
- **MJPEG/TCP**: TCP guarantees ordered delivery via cumulative ACKs. If packet 10 is dropped, packets 11-20 are buffered by the OS kernel and withheld from the application until packet 10 is retransmitted and acknowledged. On Wi-Fi networks with transient drops, this creates "head-of-line blocking," resulting in video freeze spikes of 500 ms - 2,000 ms.

### 4.3 Loss Recovery & Congestion Feedback
- **Custom RTP/UDP**: Combines 32-byte binary UDP feedback frames sent every 250 ms with immediate gap-triggered NACKs. The mobile sender maintains a 4,096-packet ring buffer (~1.3s of media history at 35 Mbps). If NACK recovery fails, a PLI message forces an IDR keyframe within 1 frame interval (16.6 ms).
- **SRT**: Features a dual ARQ mechanism: Periodic NACKs (sent every 20 ms if loss detected) and NACK reports. SRT also includes ACK/ACKACK round-trip timing for accurate RTT calculation. However, SRT lacks native MediaCodec hardware encoder feedback loops to adjust video resolution or frame rate tiers dynamically.
- **WebRTC**: Uses Transport-wide Congestion Control (TWCC), where the receiver sends RTCP feedback detailing the exact arrival time of every received RTP packet. The sender GCC algorithm computes the delay gradient $\Delta m = t_i - t_{i-1} - (T_i - T_{i-1})$ to detect router queue building.
- **MJPEG/TCP**: TCP relies on loss-based congestion control (CUBIC/BBR). When TCP detects packet loss, it cuts its congestion window ($cwnd$), causing sudden throughput drops that desynchronize live video encoding.

### 4.4 Mobile Encoder & OS Integration
- **Custom RTP/UDP**: Highly modular and native. On Android, `MediaCodec` outputs raw HEVC `ByteBuffer` slices inside `onOutputBufferAvailable()`. The `RtpHevcPacketizer` formats RTP packets directly in memory without intermediate buffer copies, passing them to standard Java `DatagramSocket` or Kotlin `NioSocketChannel`. Zero external JNI or C++ binaries required on Android/iOS.
- **SRT**: Requires cross-compiling `libsrt.a` / `libsrt.so` for 4 Android ABIs (`arm64-v8a`, `armeabi-v7a`, `x86`, `x86_64`) and iOS architectures using NDK / CMake. Managing JNI wrappers and native thread synchronization adds maintenance complexity and increases application binary size by ~4 MB.
- **WebRTC**: Requiring building or linking `libwebrtc.aar` (Android) and `WebRTC.framework` (iOS). Integrating custom HEVC hardware encoding into `libwebrtc`'s `VideoEncoderFactory` requires overriding Java/C++ interfaces and dealing with platform-specific codec profile negotiations.
- **MJPEG/TCP**: Simple to encode on CPU, but hardware JPEG acceleration via MediaCodec is poorly supported across OEM devices, leading to high thermal throttling and battery drain on mobile phones.

---

## 5. Architectural Recommendations

Based on the trade study evaluations, the following phased transport strategy is recommended for PhoneCamRedux:

```text
                  +-------------------------------------------------------------+
                  |                  PhoneCamRedux Transport                    |
                  +-------------------------------------------------------------+
                                                 |
         +---------------------------------------+---------------------------------------+
         |                                       |                                       |
  [Wireless Wi-Fi]                         [Wired USB]                             [Remote WAN]
  Primary Production Path                  Zero-Loss Path                          Optional Remote Path
         |                                       |                                       |
  +--------------+                        +--------------+                        +--------------+
  | Custom HEVC  |                        | USB TCP      |                        | WebRTC Mode  |
  | RTP/UDP +    |                        | Multiplex    |                        | (ICE/STUN/   |
  | GCC Feedback |                        | (0ms Buffer) |                        | TURN Plugin) |
  +--------------+                        +--------------+                        +--------------+
```

### Recommendation 1: Retain Custom HEVC/RTP/UDP as Primary Wireless Production Transport
* **Rationale**: The custom RTP/UDP protocol provides the lowest glass-to-glass latency (<40 ms), maximum control over hardware encoder bitstream chunking, zero external library dependency bloat, and optimal 4K60 throughput over local Wi-Fi networks.
* **Enhancements**: Continue refining the protocol v1.1 implementation specified in `docs/protocol-4k60.md`:
  - Enforce the **32-byte binary feedback wire format** to eliminate JSON serialization overhead during high-frequency (250 ms) telemetry.
  - Fully integrate **GCC inter-arrival delay gradient filtering** (`arrival_delta_ms`) into the mobile ABR controller to step down bitrate *before* packet loss occurs.

### Recommendation 2: Retain USB TCP Multiplexing as Primary Wired Transport
* **Rationale**: For studio desktop setups connected via USB (`adb forward` or `usbmuxd`), TCP provides zero packet loss and allows bypassing the playout jitter buffer entirely (`0 ms` target delay), yielding sub-20 ms glass-to-glass latency without UDP framing overhead.

### Recommendation 3: Add WebRTC as an Optional Plugin for Remote / WAN Traversal (Future Roadmap)
* **Rationale**: Do not replace custom RTP/UDP with SRT or WebRTC for local Wi-Fi streaming. However, if PhoneCamRedux expands to support remote internet streaming (e.g., streaming over cellular/5G or across different subnets), add an optional **WebRTC Transport Adapter** module utilizing ICE/STUN/TURN for NAT traversal.
* **SRT Assessment**: SRT is **not recommended** as a replacement for custom RTP/UDP. It introduces binary compilation overhead (`libsrt`), fixed latency buffering constraints (`SRTO_LATENCY`), and lacks integrated hardware encoder ABR control loops without offering significant advantages over custom RTP/UDP on local Wi-Fi.

### Recommendation 4: Preserve MJPEG/TCP Strictly as a Low-Resource Reference Mode
* **Rationale**: Keep MJPEG/TCP strictly as a fallback debugging reference mode for testing DirectShow/CMIO ingestion pipelines without HEVC hardware decoding requirements.

---

## 6. Summary Comparison Table for Stakeholders

| Architecture Aspect | Recommended Choice | Key Benefit |
| :--- | :--- | :--- |
| **Primary Wi-Fi Streaming** | **Custom HEVC / RTP / UDP** | Sub-40ms latency, zero binary dependencies, direct MediaCodec hardware control, low overhead. |
| **Wired USB Streaming** | **USB TCP Multiplexing** | 0ms jitter buffer, zero packet loss, sub-20ms glass-to-glass latency. |
| **WAN / NAT Traversal (Future)** | **WebRTC Plugin** | Seamless firewall traversal via STUN/TURN, standard Web browser compatibility. |
| **Diagnostic Reference** | **MJPEG / TCP** | Simple diagnostic fallback without HW video decoding requirements. |
| **Rejected Candidate** | **SRT** | Higher integration complexity (`libsrt`), fixed latency buffer limitations, lacks native ABR feedback. |

