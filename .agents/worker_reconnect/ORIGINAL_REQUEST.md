## 2026-07-21T16:03:20Z
<USER_REQUEST>
You are Worker Reconnect for Round 2 of PhoneCamRedux 4K60 continuous improvement.
Your working directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_reconnect.

MANDATORY INTEGRITY WARNING:
DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Instructions:
1. Read C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r2\analysis.md and handoff.md.
2. Fix PlayoutBuffer unsigned timestamp wrap-around sorting bug in `desktop/core/playout_buffer.cpp`:
   - Replace scalar `ts < f.rtpTimestamp` comparison with signed difference `static_cast<int32_t>(ts - f.rtpTimestamp) < 0` to correctly handle 32-bit RTP timestamp rollover ($0xFFFFFFFF \to 0x00000000$).
3. Reduce keepalive / disconnect timeout to 1.5 seconds and configure `SO_REUSEADDR` / `reuseAddress = true`:
   - Android: `Stream4kController.kt` (reduce timeout from 5.0s to 1.5s; set `reuseAddress = true` on `ServerSocket`).
   - iOS: `ControlClient.swift` (reduce timeout from 5.0s to 1.5s).
   - C++ Core: `phonecam_client.cpp` / `phonecam_client.h` (set keepalive check to 1.5s, enable socket re-use).
4. Implement automatic reconnection state machine in `PhoneCamClient`:
   - Support automatic reconnect loop (up to 3s recovery window) upon socket disconnect on both UDP and TCP paths.
   - Send PLI keyframe request upon successful reconnection.
5. Run CMake build & CTest suite for desktop (`conformance-tests`), and run unit tests for Android (`gradlew test`) and iOS (`xcodebuild test`). Confirm all pass.
6. Write C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_reconnect\handoff.md detailing code changes, test execution commands, and results.
7. Send a completion message to orchestrator parent (140e8365-9979-4335-b492-a2a7614f2a39).
</USER_REQUEST>
