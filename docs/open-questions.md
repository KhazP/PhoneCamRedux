# Open Research Questions — PhoneCamRedux

This document tracks the 7 core open research questions for PhoneCamRedux wireless-first camera streaming. Each question defines the technical context, current empirical findings, trade-offs, testing methodology owned by the Benchmark & Tooling engineering role, decision criteria, and current status.

---

## 1. Custom HEVC/RTP vs. WebRTC for Default Wireless Mode

### Technical Context & Motivation
PhoneCamRedux currently uses a custom lightweight HEVC-over-RTP protocol with NACK retransmission over UDP. WebRTC (via libwebrtc or custom RTC engine) is the industry standard for real-time interactive media, offering built-in Google Congestion Control (GCC), TWCC (Transport-Wide Congestion Control), SRTP/DTLS security, and ICE/STUN/TURN NAT traversal.

### Current Empirical Findings & Trade-offs
- **Custom HEVC/RTP**:
  - *Pros*: Minimal protocol overhead (~12-byte RTP header + 3-byte FU-A payload header), full control over jitter buffer, sub-30ms latency possible on local Wi-Fi, low phone CPU footprint.
  - *Cons*: Hand-rolled congestion control (ABR) and loss recovery (NACK/PLI) require extensive hardening against hostile Wi-Fi impairments (jitter, burst loss, reordering).
- **WebRTC**:
  - *Pros*: Battle-tested GCC algorithm, dynamic bandwidth estimation, native browser support, robust NAT traversal.
  - *Cons*: Significant binary size (~10-15 MB native library overhead), complex API integration on mobile/desktop, higher memory footprint, strict codec negotiation constraints.

### Benchmark & Tooling Methodology
- **Impairment Matrix**: Run head-to-head soak tests using `scripts/run_network_impairment_matrix.py` across 0–5% uniform loss, 0–50 ms jitter, and 200 ms burst outages.
- **Metrics**: Measure glass-to-glass p95 latency, post-recovery time after packet loss, decode FPS stability, and sender CPU/battery consumption.

### Decision Criteria & Status
- **Status**: **Open (Custom HEVC/RTP active baseline)**.
- **Criteria**: Move default mode to WebRTC *only if* the custom HEVC/RTP protocol fails to achieve < 0.1% unrecovered loss and < 50ms p95 latency under 2% loss and 30ms jitter after ABR & NACK tuning.

---

## 2. SRT vs. Custom Hand-Rolled UDP Recovery for "Pro Wi-Fi"

### Technical Context & Motivation
SRT (Secure Reliable Transport) is an open-source transport protocol designed for low-latency video streaming over unpredictable networks. It combines ARQ (Automatic Repeat reQuest) with dynamic RTT measurement, packet pacing, and buffer latency management.

### Current Empirical Findings & Trade-offs
- **Custom UDP + NACK**:
  - *Pros*: Tailored specifically for video access unit playout, dropping unrecoverable P-frames immediately to preserve low latency instead of stalling for retransmission.
  - *Cons*: Custom NACK history buffer management and thread safety must be maintained manually across Android, iOS, Windows, and macOS implementations.
- **SRT Protocol**:
  - *Pros*: Standardized sender/receiver buffer management, built-in AES encryption, precise packet pacing, proven stability on lossy links.
  - *Cons*: SRT retransmission queue can introduce frame delay under sustained loss if receiver buffer is set too large; adds external C library dependency (`libsrt`).

### Benchmark & Tooling Methodology
- **Synthetic Impairment Testing**: Evaluate custom UDP/NACK vs. SRT using identical synthetic 4K60 and 1080p60 bitstreams with `--inject-loss 5.0` and `--burst-loss 500,100`.
- **Key Metric**: Time to recover clean video frame after burst outage, and average playout buffer queue depth.

### Decision Criteria & Status
- **Status**: **Open (Evaluating SRT as secondary Pro mode)**.
- **Criteria**: Adopt SRT for an explicit "Pro Wi-Fi" toggle if custom NACK recovery exhibits > 1% frame drop rate under >= 3% packet loss with RTT > 20ms.

---

## 3. Measured 4K60 Ceiling Per Device & Network Environment

### Technical Context & Motivation
4K60 (3840x2160 at 60 fps) demands ~35–50 Mbps bitrate, encoding a 4K frame every 16.67 milliseconds. Mobile hardware encoders (MediaCodec on Android, VideoToolbox on iOS) and Wi-Fi chipsets face thermal, bandwidth, and processing limits.

### Current Empirical Findings & Trade-offs
- **Hardware Limits**:
  - Samsung Galaxy Z Fold 5 (Snapdragon 8 Gen 2): Capable of 4K60 HEVC encoding, but encoder queue depth increases and thermal throttling occurs after ~5–10 minutes of continuous 4K60 capture without active cooling.
  - iPhone 14/15 Pro: VideoToolbox HEVC 4K60 encoding stable, but Wi-Fi 6 throughput varies significantly depending on 5GHz/6GHz channel congestion and distance from AP.
- **Network Limits**:
  - 4K60 requires stable ~45 Mbps UDP throughput. On 2.4 GHz or congested 5 GHz Wi-Fi, packet reordering and jitter surge, causing playout buffer starvation.

### Benchmark & Tooling Methodology
- **Soak Duration**: 10-minute continuous stream benchmark logged at 1-second intervals.
- **Telemetry Collected**: Encoded/Decoded FPS, bit rate (Mbps), phone thermal state, dropped access units, glass-to-glass p50/p95/p99 latency.

### Decision Criteria & Status
- **Status**: **Open (Active ceiling exploration)**.
- **Criteria**: Document maximum stable duration and performance ceiling in `docs/verification-4k60.md` for each tested device (Z Fold 5, iPhone, etc.) and Wi-Fi generation (Wi-Fi 5 vs Wi-Fi 6/6E).

---

## 4. 1080p60 as Current Real Product Baseline

### Technical Context & Motivation
While 4K60 is the headline target, real-world user networks and thermal constraints require a rock-solid default baseline. 1080p60 (1920x1080 at 60 fps, ~12–15 Mbps) requires 4x less pixel throughput than 4K60, providing high resilience on typical home/office Wi-Fi networks.

### Current Empirical Findings & Trade-offs
- **1080p60 Performance**:
  - Low thermal stress on phone hardware; sustainable indefinitely without thermal throttling.
  - Fits comfortably within standard 5 GHz Wi-Fi bandwidth budgets even under mild channel contention.
  - Fast decoder re-synchronization on frame loss (~1 frame drop window).

### Benchmark & Tooling Methodology
- **Acceptance Ladder Gate 1**: Continuous 60-second test requiring >= 57 unique decoded FPS, 0 decoder errors, p95 latency < 45 ms, and softcam output active.

### Decision Criteria & Status
- **Status**: **Open (Primary production baseline target)**.
- **Criteria**: Declare 1080p60 as verified production baseline once real-hardware Z Fold 5 and iPhone streams pass the 60-second acceptance criteria in `artifacts/benchmark_manifest.json`.

---

## 5. Driver-Backed Custom Media Source for Windows Camera Publication

### Technical Context & Motivation
On Windows, virtual camera publication can be implemented via DirectShow filter (legacy/softcam) or Windows Media Foundation `IMFVirtualCamera` API (Windows 11 Frame Server / Custom Media Source). External applications (OBS, Zoom, Teams, Chrome) require reliable enumeration and low-latency frame delivery.

### Current Empirical Findings & Trade-offs
- **DirectShow / Softcam Hook**: Works with legacy Win32 applications, but deprecated in modern UWP/Windows 11 apps and subject to stride/pixel format negotiation mismatches.
- **IMFVirtualCamera / Frame Server**:
  - Native Windows 11 virtual camera infrastructure.
  - Requires COM DLL registration (`mf_source_dll.cpp`), GUID activation, and Media Foundation sample allocator compliance.
  - Stride issues (e.g. NV12 / BGRA row alignment) can corrupt frames in consumer apps if not strictly validated.

### Benchmark & Tooling Methodology
- **Automated Consumer Verification**: Run `test_directshow_consumer.exe` and `test_source_compliance.exe` to verify format negotiation, stride alignment, frame delivery rate, and external application enumeration.

### Decision Criteria & Status
- **Status**: **Open (IMFVirtualCamera active implementation)**.
- **Criteria**: Confirm driver-backed custom media source stability when OBS Studio, Microsoft Teams, and WebRTC browsers successfully open the `PhoneCam Redux` camera device at 1080p60 and 4K60 without format error or frame corruption.

---

## 6. Simplest Robust iPhone Cable Fallback Worth Supporting

### Technical Context & Motivation
While PhoneCamRedux is wireless-first, USB cable connection serves as a reliable fallback when Wi-Fi is unavailable or heavily congested. On Android, ADB port forwarding (`adb forward tcp:47822 tcp:47822`) provides zero-configuration USB TCP streaming. On iOS, USB communication requires `usbmuxd` / `libimobiledevice` or standard `Network.framework` over USB Ethernet (NCM/RNDIS).

### Current Empirical Findings & Trade-offs
- **Peer-to-Peer USB Ethernet (NCM)**: iOS automatically creates a virtual network interface when connected via USB to macOS/Windows, allowing standard UDP/TCP sockets without special native desktop drivers.
- **`usbmuxd` TCP Tunnel**: Requires multiplexing over local socket 27015; highly reliable on macOS, requires `usbmuxd` service on Windows.

### Benchmark & Tooling Methodology
- **Throughput & Latency Test**: Benchmark localhost TCP socket streaming vs. Wi-Fi streaming using `scripts/run_network_impairment_matrix.py --transport tcp`.

### Decision Criteria & Status
- **Status**: **Open (Evaluating iOS USB NCM vs usbmuxd)**.
- **Criteria**: Select native USB Ethernet (NCM) as primary cable fallback if socket connection succeeds without installing third-party iTunes/usbmux drivers on Windows 11.

---

## 7. Optimal Queue Policy for Freshness vs. Latency Tradeoff

### Technical Context & Motivation
Live camera streaming prioritizes *freshness* (current real-time video) over *smoothness* (playing old frames with large buffers). If network congestion causes packet delays, expanding playout buffers introduces unwanted lag (e.g. > 500 ms), rendering the camera useless for video conferencing or live interaction.

### Current Empirical Findings & Trade-offs
- **Queue Policies**:
  - *Fixed Playout Buffer (e.g., 100 ms)*: Smooth playback, but accumulates delay if packet arrival slips.
  - *Zero-Buffer / Immediate Playout*: Lowest latency, but susceptible to frame stutter on mild network jitter.
  - *Adaptive Bounded Jitter Buffer (Target: 1-2 frame times, Max: 50 ms)*: Drops late P-frames, requests PLI keyframe on gap, and maintains low glass-to-glass latency (< 40 ms).

### Benchmark & Tooling Methodology
- **Starvation & Catch-up Test**: Inject a 200 ms burst outage into `phonecam-soak-sender`, measure queue depth recovery time and number of frames dropped to restore real-time sync.

### Decision Criteria & Status
- **Status**: **Open (Adaptive Bounded Jitter Buffer implemented in `playout_buffer.cpp`)**.
- **Criteria**: Validate that bounded queue policy restores glass-to-glass latency to < 45 ms within 300 ms after network recovery from a 200 ms outage.

