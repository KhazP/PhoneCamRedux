## 2026-07-21T22:05:23+03:00

Execute Phase 3 byte-exact diagnostic verification and Phase 6 automated regression test suite.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_replay_verifier.

Tasks:
1. Run C++ conformance test suite:
   "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\conformance-tests.exe"
2. Run receiver self-tests:
   "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --beacon-self-test
   "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --discovery-self-test
   "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --pair-code-mismatch-self-test
   "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --auto-discovery-selection-self-test
3. Verify byte-exact diagnostic mode options (--diagnostic-dir <path>, --dump-rtp, --dump-access-units).
4. Verify 20 required edge cases across bitstream parsing, RTP packetization, depacketizer sync gating, MTU pacing, and RTT ping/pong latency measurement.
5. Save verification logs and report to verification_report.md and deliver handoff.md. Send a completion message to parent.
