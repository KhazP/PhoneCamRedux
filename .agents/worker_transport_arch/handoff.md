# Handoff Report — Transport Architecture Trade Study

## 1. Observation

- **Project Code Base State**: Inspected `docs/architecture.md`, `docs/protocol-4k60.md`, Android codebase (`android/app/src/main/java/com/phonecam/stream4k/*`), and Desktop codebase (`desktop/core/*`, `desktop/windows/*`, `desktop/macos/*`).
- **Current Custom HEVC/RTP/UDP Protocol**:
  - Transport: RFC 7798 RTP over UDP for media (Port 5004), UDP JSON/binary feedback control channel (Port 47822), and UDP broadcast discovery (Port 47821).
  - Features: Selective NACK retransmission from a 4,096-packet sender ring buffer (~1.3s history at 35 Mbps 4K60), forced IDR keyframe requests (PLI), dynamic 4-tier ABR ladder (35 Mbps 4K60 down to 6 Mbps 1080p30), and 32-byte low-overhead binary feedback containing GCC delay gradient signals (`arrival_delta_ms`), RFC 3550 jitter, RTT, and loss fraction.
  - USB Mode: Single TCP stream multiplexing control (channel 0x01) and media (channel 0x02) with a 0 ms target jitter buffer.
- **Created Artifact**: `docs/adr/transport-options.md` (Architecture Decision Record).

---

## 2. Logic Chain

1. **Requirements Alignment**: PhoneCamRedux demands ultra-low glass-to-glass latency (<50 ms), sustained high throughput (35-50 Mbps for 4K60 HEVC), light zero-dependency mobile integration (MediaCodec/VideoToolbox), and robust performance over local Wi-Fi.
2. **Protocol Trade-off Comparison**:
   - **Custom HEVC/RTP/UDP**: Provides $< 1\%$ transport overhead, <40ms glass-to-glass latency, direct Kotlin/MediaCodec buffer pass-through without third-party C++ libraries, and full custom control over the ABR ladder and 32-byte GCC feedback loop.
   - **SRT**: Built on UDT. Offers strong ARQ, but introduces heavy binary compilation overhead (`libsrt` across arm64, x86, Windows, macOS), relies on fixed presentation latency buffers (`SRTO_LATENCY`), and lacks native hardware encoder ABR control loops.
   - **WebRTC**: Industry standard for real-time web video with state-of-the-art GCC delay estimation and STUN/TURN NAT traversal. However, linking `libwebrtc` adds 15-25 MB binary footprint per platform, requires complex SDP signaling infrastructure, and complicates custom 4K60 HEVC hardware encoding pipelines.
   - **MJPEG/TCP**: Requires 300+ Mbps for 4K60 due to lack of inter-frame compression, and suffers from TCP head-of-line blocking stalls (500-2000ms latency spikes) under packet drop.
3. **Synthesis & Strategy**:
   - Maintain Custom HEVC/RTP/UDP as the primary production wireless transport.
   - Retain USB TCP Multiplexing for wired zero-loss streaming.
   - Design an optional WebRTC adapter for future remote WAN/internet streaming.
   - Reserve MJPEG/TCP strictly as a diagnostic reference mode.

---

## 3. Caveats

- **Scope Boundary**: The primary trade study evaluates performance over local Wi-Fi (802.11ac/ax) and USB wired connections. WAN internet streaming across symmetric NATs was evaluated as a secondary future extension path.
- **External Dependencies**: No third-party network libraries (e.g. `libsrt` or `libwebrtc`) were pulled into the repo in this task, keeping the repository build lightweight and pristine.

---

## 4. Conclusion

`docs/adr/transport-options.md` has been created and integrated into the project repository. It provides:
1. A 7-criterion comparison matrix evaluating Custom HEVC/RTP/UDP, SRT, WebRTC, and MJPEG/TCP.
2. In-depth technical sections covering throughput, latency, loss recovery, mobile encoder integration, implementation complexity, and platform support.
3. Clear architectural recommendations: Retain Custom HEVC/RTP/UDP as primary wireless production transport, retain USB TCP Multiplexing for wired mode, and consider WebRTC as an optional WAN extension module.

---

## 5. Verification Method

To verify the trade study artifact:
1. Inspect the file `docs/adr/transport-options.md` in the project root:
   ```pwsh
   Get-Content -Path "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\docs\adr\transport-options.md"
   ```
2. Confirm the document contains:
   - Status and Context sections.
   - The 7-criterion Trade-Off Evaluation Matrix.
   - In-depth technical breakdown of all 4 candidates.
   - Architectural recommendations and summary comparison table.
