## 2026-07-21T19:03:20+03:00

You are Worker Soak for Round 2 of PhoneCamRedux 4K60 continuous improvement.
Your working directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_soak.

MANDATORY INTEGRITY WARNING:
DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Instructions:
1. Read C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r2\analysis.md and handoff.md.
2. Extend `desktop/tests/phonecam_soak_sender.cpp`:
   - Add CLI options: `--jitter-ms <ms>`, `--reorder-pct <pct>`, `--burst-loss <interval_ms,duration_ms>`, `--bw-cap-mbps <mbps>`.
   - Implement priority-queue jitter buffer delay simulation for outgoing packets.
   - Implement packet reordering simulation by delaying selected packets.
   - Implement periodic burst loss outages (e.g. dropping all packets for 200 ms every 5000 ms).
   - Implement token-bucket bandwidth capping rate limiter.
3. Build the desktop test targets via CMake (`cmake -B build -S desktop` and `cmake --build build`).
4. Execute `phonecam-soak-sender` with hostile network parameters to verify correct operation.
5. Write C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_soak\handoff.md detailing changes made and verification results.
6. Send a completion message to orchestrator parent (140e8365-9979-4335-b492-a2a7614f2a39).
