## 2026-07-21T15:40:28Z
You are Worker Senders for Round 1 of PhoneCamRedux 4K60 continuous improvement.
Your working directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_senders.

MANDATORY INTEGRITY WARNING:
DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Instructions:
1. Read C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1\analysis.md and handoff.md.
2. Expand NACK ring buffer from 256 to 4096 packets:
   - Android: RtpHevcPacketizer.kt (arrayOfNulls<ByteArray>(4096) and sequenceNumber % 4096).
   - iOS: RtpSwiftPacketizer.swift (repeating: nil, count: 4096 and sequenceNumber % 4096).
3. Implement 4-tier ABR ladder controller (4K60, 4K30, 1080p60, 1080p30) and 32-byte binary feedback sender & JSON v1.1 listener:
   - Android: Stream4kController.kt, RtspMainActivity.kt, ControlClient.kt.
   - iOS: ControlClient.swift, PhoneCamSendView.swift.
4. Implement capture timestamp embedding in RTP header extension (32-bit low-order microseconds):
   - Android: RtpHevcPacketizer.kt (embed capture timestamp in RTP header extension).
   - iOS: RtpSwiftPacketizer.swift (embed capture timestamp in RTP header extension).
5. Execute unit tests:
   - Android: ./gradlew test (or gradlew.bat test) in android/ directory.
   - iOS: xcodebuild test (or swift test if applicable) for iOS sender tests.
6. Write C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_senders\handoff.md detailing code changes, test execution commands, and test results.
7. Send a completion message back to orchestrator (parent: 140e8365-9979-4335-b492-a2a7614f2a39).
