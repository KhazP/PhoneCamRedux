## 2026-07-21T16:39:45Z
<USER_REQUEST>
You are worker_r4 for PhoneCamRedux Round 4 (P1/P2 Polish & Packaging).
Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_r4

MANDATORY INTEGRITY WARNING: DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Tasks:
Implement all Round 4 P1 and P2 backlog items:

1. iOS UI Parity:
   - In `ios/PhoneCamSend/` (`ViewController.swift` / `ContentView.swift`), implement UI status overlay displaying: connection mode (WiFi UDP / USB TCP), current ABR ladder tier (4K60 / 4K30 / 1080p60 / 1080p30), streaming status (Idle / Streaming / Reconnecting), live FPS, and live bitrate (Mbps).

2. Desktop Receiver One-Line Status Output:
   - In `desktop/windows/src/main.cpp` (and desktop receiver CLI), add `--one-line-status` or `--status-format json` flag that periodically prints structured one-line JSON state updates to stdout for tray apps or external launchers:
     `{"fps":59.8,"mbps":34.2,"p50_ms":12.4,"p95_ms":18.1,"loss_pct":0.0,"state":"streaming","transport":"UDP"}`

3. macOS CMIO Virtual Camera Extension:
   - Inspect `desktop/macos/` and complete CMake / Xcode target configuration for `PhoneCamCMIO` extension short of code signing.
   - Write exact, numbered, copy-pasteable manual signing, installation, and registration steps (`systemextensionsctl`, `codesign --force --sign -`) in `docs/user-actions.md`.

4. Phone-side Thermal & Battery Guardrails:
   - Android: In `Stream4kController.kt` and `RtspMainActivity.kt`, attach `PowerManager` thermal status listener (`OnThermalStatusChangedListener` for Android 10+ / API 29+) and `ACTION_POWER_SAVE_MODE_CHANGED` receiver. Automatically trigger ABR ladder step-down (e.g. drop from 4K60 to 1080p60) when OS thermal status reaches `THERMAL_STATUS_MODERATE` / `SEVERE` or battery saver is enabled.
   - iOS: In `ControlClient.swift` / `ViewController.swift`, observe `ProcessInfo.thermalStateDidChangeNotification`. Automatically step down ABR ladder when `ProcessInfo.processInfo.thermalState` becomes `.serious` or `.critical`.

5. Unsigned Packaging Scripts & Non-Developer README Quickstart:
   - Write `scripts/package-windows.ps1` (or `desktop/windows/scripts/package-windows.ps1`): compiles Release build, packages `phonecam-receiver.exe`, `softcam.dll`, dependencies, and README into `phonecam-windows-x64.zip`.
   - Write `scripts/package-macos.sh` (or `desktop/macos/scripts/package-macos.sh`): builds macOS release, packages `phonecam-receiver`, scripts, and README into `phonecam-macos-universal.tar.gz`.
   - Update project root `README.md` with a clean 3-step non-developer quickstart guide for Windows and macOS users.

6. Verification:
   - Run desktop C++ build and tests (`cmake -B desktop/build -S desktop && cmake --build desktop/build --config Debug && ctest --test-dir desktop/build -C Debug --output-on-failure`).
   - Run Android unit tests (`cmd.exe /c "cd android && gradlew.bat test"`).
   - Write your handoff report to `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_r4\handoff.md` and notify parent via `send_message`.
</USER_REQUEST>
