# Progress Log - iPhone Sender Developer

Last visited: 2026-07-22T20:45:00Z

## Tasks
- [x] Workspace & briefing initialization
- [x] Codebase audit of `ios/PhoneCamSend`
- [x] Audit & enhance AVFoundation capture (front/back camera selection, resolution/fps locking, multi-codec parameters)
- [x] Audit & enhance VideoToolbox HEVC/H.264 encoding & MJPEG reference mode (HEVC Main, H.264 High, MJPEG compressed frames, SPS/PPS/VPS parameter set extraction)
- [x] Audit & enhance Wi-Fi transport & cable fallback feasibility (usbmuxd / USB tethering / TCP listener framing, keepalive, ABR adaptation, thermal throttling)
- [x] Audit & enhance UI parity (camera selector, codec selector, ABR ladder tier, live fps / Mbps real-time metrics for both UDP and TCP modes)
- [x] Build & run unit tests for iOS sender (added H.264 single NAL & FU-A, H.264 AUD filtering, MJPEG chunking & marker bit, multi-codec ladder negotiation, CaptureEncoder config)
- [x] Final verification and handoff report
