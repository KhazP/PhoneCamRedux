## 2026-07-21T18:52:32Z
<USER_REQUEST>
Fix Android Sender HEVC stream bitstream formatting, RTP packetization, pacing, MTU, and latency measurement in android/app/src/main/java/com/phonecam/stream4k/.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android.

MANDATORY INTEGRITY WARNING:
DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Detailed Tasks:
1. RtpHevcPacketizer.kt:
   - Fix writeRtpHeader: Ensure standard 12-byte RTP header without forcing 8-byte extension header X=1 (0x90) that prepends garbage to HEVC payload.
   - Remove destructive addTrimmed(): Do not trim trailing 0x00 bytes from NAL units or PPS parameter sets.
   - Fix seq % 4096 negative index bug when calculating retransmission history lookups: use ((seq % 4096) + 4096) % 4096.
   - Add thread synchronization / volatile access to history array for NACK retransmission thread safety.
2. HevcEncoder.kt:
   - Implement HevcFormatDetector: Auto-detect Annex-B (3/4-byte start codes) vs length-prefixed NALUs (4-byte length prefix) vs hvcC csd-0 format.
   - Stop blind csd-0 prepending onto keyframe buffers that already contain VPS/SPS/PPS NAL units.
   - Fix reverse loop parameter set filtering that drops secondary PPS NAL units.
   - Add diagnostic dumping: raw MediaCodec output, canonical AU, NAL count/types, byte length, PTS, keyframe flag, SHA-256 hash.
3. UdpStreamSender.kt & Stream4kController.kt:
   - Implement leaky bucket / token bucket packet pacing in UdpStreamSender.kt (spread 4K frame bursts over frame interval instead of 0 ms socket dumps).
   - Set default MTU to 1,200 bytes (configurable).
   - Implement sender side of RTT ping/pong clock offset estimation for honest latency reporting.
4. Build and Test:
   - Run gradlew test (or gradlew assembleRelease) to verify build and unit test passage. Include commands and results in handoff.
5. Deliver changes.md and handoff.md in your working directory, then send a completion message to parent.
</USER_REQUEST>
