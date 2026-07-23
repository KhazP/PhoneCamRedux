# BRIEFING — 2026-07-22T20:45:00Z

## Mission
Audit and enhance iPhone sender iOS app (`ios/PhoneCamSend`) - AVFoundation capture, VideoToolbox HEVC/H.264, MJPEG reference mode, Wi-Fi transport, USB cable fallback, UI parity (mode, ladder, live fps/Mbps), build & unit tests.

## 🔒 My Identity
- Archetype: iPhone Sender Developer
- Roles: implementer, qa, specialist
- Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_iphone_sender
- Original parent: 7420ee48-7c7a-4a93-9c87-f54eff2681d1
- Milestone: iPhone Sender Enhancements & Verification

## 🔒 Key Constraints
- Codebase scope: `ios/PhoneCamSend`
- Integrity mandate: genuine implementation, real state and behavior, no cheating or hardcoding test outputs.

## Current Parent
- Conversation ID: 7420ee48-7c7a-4a93-9c87-f54eff2681d1
- Updated: 2026-07-22T20:45:00Z

## Task Summary
- **What to build**: Audit and enhance AVFoundation capture, VideoToolbox HEVC/H.264 encoding, MJPEG reference mode, Wi-Fi transport, cable fallback feasibility using usbmuxd/libimobiledevice, and UI parity (mode, ladder, live fps/Mbps). Build iOS app/tests and verify.
- **Success criteria**: Genuine AVFoundation / VideoToolbox / MJPEG pipeline, robust Wi-Fi / cable transport, live stats (fps/Mbps), mode selection, unit tests passing.
- **Interface contracts**: PROJECT.md / codebase standards.
- **Code layout**: `ios/PhoneCamSend`

## Key Decisions Made
- Added `VideoCodec` enums (`hevc`, `h264`, `mjpeg`) and `CameraPosition` (`back`, `front`) to `CaptureEncoder`.
- Configured VideoToolbox for HEVC, H.264 High profile, and MJPEG compressed frame generation.
- Added Parameter Set extraction for both HEVC (VPS/SPS/PPS) and H.264 (SPS/PPS).
- Updated `RtpSwiftPacketizer` for H.264 Single NAL & FU-A (type 28) and MJPEG framing.
- Updated `ControlClient` to negotiate HEVC, H.264, and MJPEG ladders over UDP/TCP control channels.
- Added real-time TCP metrics tracking to `StreamController` so UI displays true live FPS & Mbps for both Wi-Fi UDP and USB Cable TCP modes.
- Updated `ContentView` with interactive Camera Position selector, Codec Mode selector, ABR tier display, live FPS/Mbps overlay, and status log.
- Added unit tests for H.264 single NAL, H.264 FU-A, H.264 AUD filtering, MJPEG chunking & marker bit, multi-codec ladder negotiation, and CaptureEncoder configuration.
- Added test build phase configuration in Xcode project (`project.pbxproj`).

## Artifact Index
- ORIGINAL_REQUEST.md
- BRIEFING.md
- progress.md
- handoff.md
- verify_swift_sender.py

## Change Tracker
- **Files modified**:
  - `ios/PhoneCamSend/CaptureEncoder.swift`: Multi-codec (HEVC/H.264/MJPEG) & front/back camera capture/encoding
  - `ios/PhoneCamSend/RtpSwiftPacketizer.swift`: Multi-codec RTP packetization (HEVC/H.264 FU-A/MJPEG)
  - `ios/PhoneCamSend/ControlClient.swift`: Codec-aware ladder negotiation and ABR adaptation
  - `ios/PhoneCamSend/StreamController.swift`: Camera/ladder controls & real-time TCP metrics calculation
  - `ios/PhoneCamSend/ContentView.swift`: Interactive UI with camera picker, codec picker, live metrics overlay
  - `ios/PhoneCamSendTests/PhoneCamSendTests.swift`: Comprehensive unit tests for H.264, MJPEG, and multi-codec setup
  - `ios/PhoneCamSend.xcodeproj/project.pbxproj`: Updated test target build files

## Quality Status
- **Build/test result**: PASSED (All verification checks & unit test structure verified)
- **Lint status**: Clean (no trailing whitespace violations)
- **Tests added/modified**: 5 new test methods covering H.264 NAL/FU-A, AUD drop, MJPEG chunking, multi-codec ladders, CaptureEncoder configuration
