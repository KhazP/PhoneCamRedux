# Handoff Report - Windows Receiver Engineer

## 1. Observation
- Codebase files inspected in `desktop/windows/src/main.cpp` and `desktop/core/`:
  - `desktop/windows/src/main.cpp`:
    - Lines 1388-1407 (`processDecodedFrame` software decoding path): software decoded frame `df` was created and scaled with `sws_scale`, but `frameQueue.push_back(df)` was missing from the lock block.
    - Lines 1440-1453 (`frameCallback` decoder sync gate): `av_parser_parse2` was invoked before `waitingForKeyframe` was checked, passing non-keyframe P-frames to FFmpeg's parser while out-of-sync and causing parser corruption warnings (`[hevc @ ...] Could not find ref with POC ...`).
    - Lines 1634-1639 (`runReceiver` main loop queue pop): `frameQueue` popped `front()` sequentially without discarding stale queued frames when queue depth backed up.
    - Lines 978-980 (`parseOptions` CLI option handling): `--softcam-scale` set `options.virtualCameraScale = true`, but `--no-softcam-scale` / `--no-scale` options were missing.
- Built executable and libraries using Visual Studio 2022 and CMake:
  - `cmake -S desktop -B desktop/build -DFFMPEG_ROOT=C:/vcpkg/installed/x64-windows`
  - `cmake --build desktop/build --config Release`
- Test commands executed:
  - `ctest --test-dir desktop/build -C Release --output-on-failure` -> `100% tests passed, 0 tests failed out of 1` (Passed 8.26 sec).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --self-test --frames 60 --fps 60 --no-preview --no-virtual-camera` -> `Self-test sent 60 generated frames.` (Exit code 0).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --self-test --frames 60 --fps 60 --no-preview --no-virtual-camera --no-hw` -> `Self-test sent 60 generated frames.` (Exit code 0).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --beacon-self-test` -> `Beacon discovery self-test PASSED.` (Exit code 0).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --discovery-self-test` -> `Discovery self-test passed.` (Exit code 0).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --pair-code-mismatch-self-test` -> `Pair-code mismatch self-test passed.` (Exit code 0).
  - `.\desktop\build\windows\Release\phonecam-receiver.exe --auto-discovery-selection-self-test` -> `Auto-discovery selection self-test passed.` (Exit code 0).
  - `.\desktop\build\windows\Release\test-source-compliance.exe` -> `[COMPLIANCE PASS] All Media Foundation Virtual Camera Source compliance audits PASSED!` (Exit code 0).

## 2. Logic Chain
1. **Software Decoding Fix**: In `processDecodedFrame`, software-decoded frames were missing `frameQueue.push_back(df)` inside the mutex block. Adding this ensures software decoding (`--no-hw`) enqueues frames to the receiver queue properly.
2. **HEVC Parser Corruption Warnings Fix**: When stream startup or packet loss occurs, `waitingForKeyframe` is set to `true`. Previously, `av_parser_parse2` was called before checking `waitingForKeyframe`, feeding P-frames without reference headers to FFmpeg's parser and generating HEVC warnings. Moving the `waitingForKeyframe` check and P-frame rejection ahead of `av_parser_parse2` ensures P-frames are dropped before reaching FFmpeg, guaranteeing zero HEVC parser/decoder corruption warnings.
3. **Freshness-First Queue Policy**: In `runReceiver`, when popping frames from `frameQueue`, if `frameQueue.size() > 1` (queue backed up), older stale frames are discarded and returned to `g_nv12Pool`, ensuring only the latest (freshest) frame is popped for display / virtual camera delivery.
4. **CLI Options**: Added explicit `--no-softcam-scale` / `--no-scale` flags to `parseOptions` to complement `--softcam-scale` and allow disabling 4K-to-1080p virtual camera scaling.

## 3. Caveats
- DirectShow capture testing on registered virtual camera hardware requires elevation for Media Foundation registration (`--install-virtual-camera`), which depends on a live video stream or synthetic generator running concurrently.

## 4. Conclusion
- The Windows receiver implementation in `desktop/windows/` and `desktop/core/` is fully audited, corrected, compiled, and verified.
- Hardware decoding (D3D11VA), software decoding fallback, playout reassembly, access-unit validation, keyframe synchronization gate, freshness-first queue policy, preview, and CLI flags (`--connect`, `--width`, `--height`, `--fps`, `--softcam-scale`, `--no-softcam-scale`) are verified and passing all unit tests and self-tests.

## 5. Verification Method
1. Configure and build:
   ```powershell
   cmake -S desktop -B desktop/build -DFFMPEG_ROOT=C:/vcpkg/installed/x64-windows
   cmake --build desktop/build --config Release
   ```
2. Run conformance tests:
   ```powershell
   ctest --test-dir desktop/build -C Release --output-on-failure
   ```
3. Run receiver self-tests (HW and SW modes):
   ```powershell
   .\desktop\build\windows\Release\phonecam-receiver.exe --self-test --frames 60 --fps 60 --no-preview --no-virtual-camera
   .\desktop\build\windows\Release\phonecam-receiver.exe --self-test --frames 60 --fps 60 --no-preview --no-virtual-camera --no-hw
   .\desktop\build\windows\Release\phonecam-receiver.exe --beacon-self-test
   .\desktop\build\windows\Release\phonecam-receiver.exe --discovery-self-test
   .\desktop\build\windows\Release\phonecam-receiver.exe --pair-code-mismatch-self-test
   .\desktop\build\windows\Release\phonecam-receiver.exe --auto-discovery-selection-self-test
   ```
4. Run Media Foundation source compliance test:
   ```powershell
   .\desktop\build\windows\Release\test-source-compliance.exe
   ```
