## 2026-07-21T16:27:14Z

You are worker_r3_all_fixes for PhoneCamRedux Round 3 Complete Remediation.
Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_r3_all_fixes

MANDATORY INTEGRITY WARNING: DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Remediate ALL 5 findings identified by the Reviewer and Forensic Auditor:

1. `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt`:
   - In `"ping"` control command handler, serialize the actual hardware capability ladder returned by `probeLadder()` into the JSON response `"capabilities":{"ladder":[...]}` instead of returning a hardcoded static string. Format each `StreamProfile` (width, height, fps, bitrate) dynamically from `probeLadder()`.

2. `desktop/windows/src/main.cpp`:
   - Rewrite `autoDetectAdbUsbTunnel()` to use non-blocking socket connect:
     Set socket non-blocking via `u_long mode = 1; ioctlsocket(sock, FIONBIO, &mode);`.
     Call `connect(sock, (sockaddr*)&addr, sizeof(addr))`.
     Use `fd_set` and `select()` with `struct timeval` timeout of 200 ms to await socket writeability.
     Check socket error via `getsockopt(sock, SOL_SOCKET, SO_ERROR, ...)`.
     Restore socket to blocking mode or proceed with framing `ping` send/recv.
     Ensure `WSACleanup()` is called on exit paths if `WSAStartup` was called.

3. `desktop/windows/tests/test_directshow_consumer.cpp`:
   - Update line 286 pass evaluation to require `(validator.frameCount.load() > 0)`:
     `bool pass = (validator.frameCount.load() > 0) && validator.strideValid.load() && validator.dimensionsValid.load() && validator.dataValid.load();`
   - Free `connMt.pbFormat` via `CoTaskMemFree(connMt.pbFormat)` after `GetConnectedMediaType`.
   - Protect `errorMessage` string access with `std::mutex` or use atomic state flags.
   - Prevent initial startup black frame (all zeroes) from permanently invalidating `dataValid` if subsequent frames contain non-zero bytes.

4. `desktop/core/phonecam_beacon.cpp`:
   - In `selectDeviceFromList()`, evaluate `if (!requestedNameOrIp.empty())` matching against `requestedNameOrIp` BEFORE returning `devices.front()` when `devices.size() == 1`.

5. `desktop/windows/CMakeLists.txt`:
   - Add `set_tests_properties(test_directshow_consumer PROPERTIES SKIP_RETURN_CODE 77)`.

Verification:
- Build desktop binaries and run CTest (`cmake -B desktop/build -S desktop && cmake --build desktop/build --config Debug && ctest --test-dir desktop/build -C Debug --output-on-failure`).
- Run Android unit tests (`cmd.exe /c "cd android && gradlew.bat test"`).
- Write your handoff report to `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_r3_all_fixes\handoff.md` and notify parent via `send_message`.
