# Handoff Report — Android Sender Developer

## 1. Observation
- Codebase location: `android/app/src/main/java/com/phonecam/stream4k/` and `android/app/src/main/java/com/phonecam/`.
- Initial Gradle test execution resulted in 3 test failures in `StreamProfileTest` due to `StreamProfile.DEFAULT` mismatch with `StreamProfile.EFFICIENT`.
- Capability probing (`CapabilityProbe.kt`) only supported 4K and 1080p ladders; 720p60 and 720p30 fallback ladders and AVC/H.264 probing were absent.
- `Camera2Pipeline.kt` used an unoptimized FPS range selection that could pick 60fps ranges when 30fps was requested if exact match was absent.
- `ImageReader` buffer semantics and MJPEG reference mode formatting were absent in `com/phonecam/stream4k`.
- `HevcEncoder.kt` was hardcoded to `MIMETYPE_VIDEO_HEVC` and only extracted `csd-0` parameter sets.
- `UdpStreamSender.kt` token bucket pacing failed to update `lastTokenRefillNs` immediately after `Thread.sleep`, causing sleep duration to be re-counted as elapsed refill time.
- `Stream4kController.kt` thermal guardrails only handled generic step down without multi-stage handling for `THERMAL_STATUS_SEVERE`, `CRITICAL`, or `EMERGENCY`.

## 2. Logic Chain
1. **Contract Alignment**: Updating `StreamProfile.DEFAULT` to `EFFICIENT` resolved contract test mismatches in `StreamProfileTest.kt` while preserving 1080p and 4K capability support in `Stream4kController`.
2. **Capability Probing & FPS Negotiation**: Adding 720p60 (1280x720@60, 4 Mbps) and 720p30 (1280x720@30, 2 Mbps) fallback ladders and AVC/H.264 probing to `CapabilityProbe.kt` allows lower-tier devices to stream. Implementing `selectBestFpsBounds` in `Camera2Pipeline.kt` ensures the AE target FPS range matches requested target FPS or nearest upper bound.
3. **ImageReader Buffer Semantics & MJPEG Mode**: Created `ImageReaderPipeline.kt` configured with `maxImages = 4`, non-blocking `acquireLatestImage()`, and mandatory `image.close()` in `finally` to prevent Camera2 pipeline stalls. Created `MjpegEncoder.kt` to validate JPEG SOI/EOI markers and format HTTP multipart boundaries (`multipart/x-mixed-replace; boundary=frame_boundary_phonecam`).
4. **MediaCodec Codec Flexibility**: Enhanced `HevcEncoder.kt` to accept configurable `mimeType` (`MediaFormat.MIMETYPE_VIDEO_HEVC` and `MediaFormat.MIMETYPE_VIDEO_AVC`) and combine `csd-0` (SPS) and `csd-1` (PPS) parameter sets for AVC streams.
5. **Token Bucket Packet Pacing**: Updating `lastTokenRefillNs = System.nanoTime()` immediately following `Thread.sleep` in `UdpStreamSender.kt` ensures token accumulation accurately reflects post-sleep time, enforcing 1,200 byte MTU pacing without double-sleeping micro-burst stalls.
6. **Thermal Guardrails & Telemetry**: Enhanced `Stream4kController.kt` with multi-stage thermal status callbacks: `THERMAL_STATUS_MODERATE` triggers 1-tier ladder step down, `THERMAL_STATUS_SEVERE` / `CRITICAL` steps down to lowest ladder or 50% bitrate reduction, and `THERMAL_STATUS_EMERGENCY` halts camera streaming.
7. **Verification**: Created `Camera2PipelineTest.kt`, `MjpegEncoderTest.kt`, `ThermalGuardrailTest.kt` and updated existing test suites. All 84 unit tests and `assembleDebug` APK build executed with zero errors.

## 3. Caveats
- Hardware camera capture and MediaCodec encoding on real physical Android hardware depend on device vendor drivers for specific profile/level support. Standard JVM unit tests execute with mock/stub sources to verify pure logic.

## 4. Conclusion
The Android sender codebase in `android/app/src/main/java/com/phonecam/stream4k/` has been fully audited and enhanced with genuine, high-performance implementations for Camera2 capability probing, FPS negotiation, ImageReader buffer semantics, MediaCodec HEVC/H.264 encoding, MJPEG reference mode, 1,200 MTU token bucket pacing, RTT telemetry, and thermal guardrails.

## 5. Verification Method
Execute the following terminal commands from the `android/` directory:

```powershell
$env:JAVA_HOME="C:\Program Files\Java\jdk-17.0.5"; .\gradlew.bat test
$env:JAVA_HOME="C:\Program Files\Java\jdk-17.0.5"; .\gradlew.bat assembleDebug
```

Expected output: `BUILD SUCCESSFUL` for both tasks with 84 passing unit tests and a compiled debug APK.
