# Handoff Report: Round 3 P1 Audit & Research

**Agent**: explorer_r3  
**Working Directory**: `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r3`  
**Date**: 2026-07-21  

---

## 1. Observation

- **DirectShow Softcam Implementation**:
  - `desktop/windows/src/main.cpp` (lines 531–614): `SoftcamSink` uses `tshino/softcam` (`scCreateCamera`, `scSendFrame`).
  - `desktop/windows/SOFTCAM_BRANDING.md` (lines 5–10): Filter name is `"PhoneCam Virtual Camera"`, CLSID is `{1BF2F2F1-5C41-4C0B-B53B-B606627B60F3}` under DirectShow category `CLSID_VideoInputDeviceCategory`.
  - `desktop/windows/scripts/Prepare-PhoneCamSoftcam.ps1`: Patches Softcam filter names and CLSID to `"PhoneCam Virtual Camera"`.
  - `desktop/windows/scripts/Test-PhoneCamReceiverFixture.ps1`: Tests receiver frame pipeline with MediaMTX + FFmpeg fixture.

- **USB Streaming & ADB Tunneling**:
  - `desktop/windows/src/main.cpp` (lines 648–676, 1215–1237): Receiver currently relies on `--connect <host>` with `--tcp` flag or manual IP configuration.
  - `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt` (lines 271–330): Listens on TCP port 47822 (`CONTROL_PORT`), accepts connections, and routes frames via `TcpStreamSender`.
  - `android/app/src/main/java/com/phonecam/RtspMainActivity.kt` (lines 774–781): RTSP URL text is updated with local IP, but does not distinguish between USB ADB tunneling (`127.0.0.1`) vs Wi-Fi interfaces.

- **Discovery Beacon Protocol**:
  - `desktop/core/discovery.h` and `discovery.cpp`: Implements UDP discovery listening on port `47821` with pipe-separated text payload (`PHONECAM|1|...`).
  - `android/app/src/main/java/com/phonecam/DiscoveryBeaconProtocol.kt`: Formats text payloads broadcast over UDP port 47821.

---

## 2. Logic Chain

1. **DirectShow Consumer Test**:
   - Observations show that `SoftcamSink` outputs frames to a registered DirectShow filter. To automatedly test this without GUI apps (OBS/Zoom), a C++ test program must instantiate DirectShow system enumerator `ICreateDevEnum`, locate `"PhoneCam Virtual Camera"`, attach `ISampleGrabber` and `NullRenderer`, negotiate media types (RGB24/RGB32/NV12), pull buffers via `BufferCB`, and assert stride alignment and resolution.

2. **USB Cable Fallback UX**:
   - Observations show that ADB forwarding maps host TCP port 47822 to phone TCP port 47822. By adding a non-blocking TCP socket probe to `127.0.0.1:47822` with a `PHONECAM4K` `ping` request in `phonecam-receiver`, the receiver can detect an active USB tunnel in < 200 ms and auto-switch to TCP mode.
   - On Android, `Stream4kController` detects incoming socket peer `127.0.0.1` and combines it with `UsbManager.USB_STATE` intents to update `RtspMainActivity` UI to display `"USB (adb forward)"` vs `"WiFi (UDP)"`.

3. **Beacon Auto-Discovery & Pairing**:
   - Current discovery uses legacy UDP port 47821 text payloads. Upgrading to a dedicated port `47823` JSON protocol (`PHONECAM_BEACON` magic) enables rich metadata (device ID, platform, active resolution, pair code, state).
   - In C++, a non-blocking `BeaconListener` maintains a `std::map<std::string, DiscoveredPhoneDevice>` with a 3-second TTL eviction policy. An interactive pick-list in `phonecam-receiver` allows multi-phone selection when multiple devices broadcast on the local network.

---

## 3. Caveats

- DirectShow consumer test requires `PhoneCam Virtual Camera` filter registration in COM (`softcam.dll` registered via `regsvr32` or installer) for full end-to-end capture test. In environments where the filter is not registered (e.g. non-admin CI runners), the test exits with code `77` (CTest SKIP status).
- ADB forward detection requires `adb forward tcp:47822 tcp:47822` to be configured on the host machine prior to launching receiver auto-detection.

---

## 4. Conclusion

The audit and research for Round 3 P1 items are complete. Comprehensive architectural specifications and C++/Kotlin implementation designs for the Windows DirectShow consumer test, USB cable auto-detection & status UI, and beacon auto-discovery protocol have been produced and saved to `analysis.md`.

---

## 5. Verification Method

- **Analysis Artifact**: Inspect `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r3\analysis.md`.
- **Briefing State**: Inspect `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r3\BRIEFING.md`.
- **Codebase Read-Only Integrity**: Verify no modifications were made to `desktop/` or `android/` source trees during this research phase.
