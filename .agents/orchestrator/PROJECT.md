# Project: PhoneCamRedux Continuous Research and Fix Program

## Architecture & System Overview
PhoneCamRedux provides wireless-first phone-to-PC live camera streaming (Android + iPhone senders to Windows + macOS receivers) with native virtual camera integration (IMFVirtualCamera on Windows, CoreMediaIO on macOS) and cable fallback.

### Product Priorities
- Wireless first (Wi-Fi RTP/UDP, SRT/WebRTC trade studies); cable fallback secondary.
- Senders: Android (Camera2 + MediaCodec HEVC/H.264), iPhone (AVFoundation + VideoToolbox HEVC/H.264).
- Receivers: Windows (FFmpeg/D3D11VA), macOS (VideoToolbox).
- Virtual Cameras: Windows (IMFVirtualCamera / Frame Server), macOS (CoreMediaIO DAL / Camera Extension).
- Core Engine: C++ cross-platform jitter buffer, RFC 7798 depacketizer, NACK/PLI recovery, ABR controller, time-sync ping/pong.

## Milestones & Phased Backlog

| # | Milestone | Target Scope / Criteria | Dependencies | Status |
|---|-----------|-------------------------|--------------|--------|
| M1 | 1080p60 Stable Wireless Baseline | ≥57 unique captured & decoded FPS for 60s on real hardware; 0 HEVC warnings; bounded latency; continuous preview; external vcam verified | Initial fixes & core stability | DONE |
| M2 | 4K30 Stable Wireless Tier | ≥28.5 unique captured & decoded FPS for 60s on real hardware; 0 corruption warnings; stable preview; vcam unregressed under 4K | M1 completion | DONE |
| M3 | 4K60 Exploration & Ceiling Documentation | Honest measurement of 4K60 limits on real hardware/network; document bottleneck stage, thermals, bitrate, packet recovery, fallback in `docs/verification-4k60.md` | M2 completion | DONE |

## Interface Contracts & Module Ownership

### 1. Transport & Protocol (`desktop/core/`, `docs/protocol-4k60.md`)
- RFC 7798 HEVC RTP packetization: 1,200 MTU default, explicit NAL boundary markers, zero trimming prohibited.
- Control Protocol: UDP/TCP port 8554 (control), 8556 (media). Ping/Pong time sync, ABR feedback (loss %, jitter, NACK rate), PLI requests.

### 2. Senders (`android/app/src/main/java/com/phonecam/stream4k/`, `ios/PhoneCamSend/`)
- Android: Camera2 `ImageReader` / `Surface` → `MediaCodec` HEVC → `RtpHevcPacketizer` → Paced `UdpStreamSender` / `TcpStreamSender`.
- iPhone: AVFoundation `AVCaptureVideoDataOutput` → VideoToolbox `VTCompressionSession` → RTP Sender.

### 3. Receivers (`desktop/core/`, `desktop/windows/`, `desktop/macos/`)
- Windows: Ingest socket → `PlayoutBuffer` → `RtpHevcDepacketizer` → `AVCodecParserContext` → Keyframe Sync Gate → `D3D11VA` HW Decode → Direct3D11 Preview / Softcam / IMFVirtualCamera.
- macOS: Ingest socket → `PlayoutBuffer` → `RtpHevcDepacketizer` → VideoToolbox Decompression Session → Preview / CoreMediaIO Extension.

### 4. Virtual Camera Interfaces
- Windows: `IMFVirtualCamera` / Frame Server pipeline fed by D3D11VA decoded frames / shared texture pool.
- macOS: `CMIOExtensionProvider` published to system, consuming decoded frames via IPC.

## Code Layout
- `android/app/src/main/java/com/phonecam/stream4k/` — Android sender application
- `ios/PhoneCamSend/` — iOS sender application
- `desktop/core/` — Cross-platform C++ stream engine (RTP, depacketizer, jitter buffer, ABR, stats)
- `desktop/windows/` — Windows receiver & virtual camera application
- `desktop/macos/` — macOS receiver CLI & CMIO camera extension
- `docs/` — Specifications, ADRs, verification logs, and user checklists
- `docs/adr/transport-options.md` — Transport architecture trade study
- `docs/open-questions.md` — Living research questions tracker
- `artifacts/` — Diagnostic logs, stream captures, and verification evidence
