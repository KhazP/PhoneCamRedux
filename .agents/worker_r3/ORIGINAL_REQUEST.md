## 2026-07-21T16:20:00Z
<USER_REQUEST>
You are worker_r3 for PhoneCamRedux Round 3 Implementation.
Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_r3

MANDATORY INTEGRITY WARNING: DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Tasks:
Read the technical design in `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r3\analysis.md` and implement Round 3 P1 items:

1. Windows DirectShow Automated Consumer Test:
   - Create `desktop/windows/tests/test_directshow_consumer.cpp` (or `desktop/tests/test_directshow_consumer.cpp`).
   - Implement COM DirectShow enumeration (`CLSID_VideoInputDeviceCategory`), moniker binding to `"PhoneCam Virtual Camera"`, connection of `ISampleGrabber` and `NullRenderer`, media type negotiation (`MEDIASUBTYPE_RGB24` / `RGB32` / `NV12`), and frame buffer callback checking stride alignment and non-zero frame payload. If camera moniker is not registered, exit with 77 (SKIP).
   - Add test target `test_directshow_consumer` to `desktop/windows/CMakeLists.txt` or `desktop/CMakeLists.txt` under `if(WIN32)` / `BUILD_TESTING`.

2. USB Cable Fallback UX:
   - In `desktop/windows/src/main.cpp` (or `desktop/core/phonecam_client.cpp`), add `autoDetectAdbUsbTunnel()` probing `127.0.0.1:47822` over TCP with a short timeout (200ms) and `PHONECAM4K` ping/pong check when `--connect` is omitted or `--auto-usb` is enabled. Auto-switch to TCP transport mode when ADB tunnel is detected.
   - In `android/app/src/main/java/com/phonecam/`, create `UsbConnectionMonitor.kt` listening to `android.hardware.usb.action.USB_STATE` intents.
   - Update `Stream4kController.kt` and `RtspMainActivity.kt` so Android UI displays connection status badge: "USB (adb forward tcp:47822)" when client connects via loopback/ADB, vs "WiFi (UDP 4K60)" / "WiFi (RTSP)" when connected via Wi-Fi IP.

3. Discovery & Multi-Phone Pairing:
   - Create `desktop/core/phonecam_beacon.h` and `phonecam_beacon.cpp`. Implement `phonecam::BeaconListener` subscribing to UDP port 47823 (multicast group `239.255.47.82` and broadcast fallback), parsing JSON `PHONECAM_BEACON` payloads (`magic`, `version`, `device_id`, `device_name`, `platform`, `pair_code`, `state`, `active_resolution`), maintaining active device map with 3s TTL eviction, and offering multi-phone pick-list selection. Add `phonecam_beacon.cpp` to `desktop/CMakeLists.txt`.
   - In `desktop/windows/src/main.cpp` (and desktop receiver CLI), integrate `BeaconListener` for auto-connect when `--connect` is not supplied and USB tunnel is not detected. If multiple phones are detected, print an indexed pick-list allowing selection.
   - Create `android/app/src/main/java/com/phonecam/PhoneCamBeaconBroadcaster.kt` broadcasting JSON `PHONECAM_BEACON` payload every 1s on UDP port 47823. Wire it into `RtspMainActivity.kt`.

4. Verification:
   - Build desktop C++ binaries and execute CTest (`cmake -B build -S desktop && cmake --build build --config Debug && ctest --test-dir build -C Debug --output-on-failure`).
   - Run Android unit tests (`cmd.exe /c "cd android && gradlew.bat test"`).
   - Document build/test results, pass counts, and modified files in your handoff report (`.agents/worker_r3/handoff.md`) and notify parent via `send_message`.
</USER_REQUEST>
