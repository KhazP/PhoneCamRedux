# BRIEFING — 2026-07-21

## Mission
Fix Android Sender HEVC stream bitstream formatting, RTP packetization, pacing, MTU, and latency measurement in android/app/src/main/java/com/phonecam/stream4k/.

## 🔒 My Identity
- Archetype: implementer
- Roles: implementer, qa, specialist
- Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_android
- Original parent: 4ecf7cfe-205f-4767-8770-1797fde9f858
- Milestone: Stream4K Android Sender Bitstream & Protocol Fixes

## 🔒 Key Constraints
- CODE_ONLY network mode.
- Non-destructive NAL splitting (no trimming of trailing zeros).
- Standard 12-byte RTP header (remove 8-byte extension header X=1 0x90).
- Thread-safe retransmission history modulo lookups `((seq % 4096) + 4096) % 4096`.
- Auto-detect Annex-B / length-prefixed / hvcC formats in HevcFormatDetector.
- Stop blind csd-0 prepending when parameter sets exist in keyframes.
- Token bucket packet pacer with default MTU 1200.
- Honest RTT & clock offset estimation.

## Current Parent
- Conversation ID: 4ecf7cfe-205f-4767-8770-1797fde9f858
- Updated: 2026-07-21

## Task Summary
- **What to build**: Android Sender HEVC stream fixes in `com.phonecam.stream4k`.
- **Success criteria**: All 52 unit tests pass cleanly, standard 12-byte RTP headers, token bucket packet pacing, Annex-B normalization, honest latency reporting.

## Key Decisions Made
- Built `HevcFormatDetector` to handle Annex-B, length-prefixed NALUs, and ISO 14496-15 `hvcC` records.
- Fixed `RtpHevcPacketizer.kt` 12-byte header and `splitAnnexB()` trailing zero preservation.
- Implemented token bucket packet pacer in `UdpStreamSender.kt` with default MTU 1200.

## Change Tracker
- **Files modified**:
  - `RtpHevcPacketizer.kt`: Standard 12-byte header, no zero trimming, negative seq modulo fix, synchronized history array, secondary PPS preservation.
  - `HevcFormatDetector.kt`: New bitstream format detector & Annex-B normalizer.
  - `HevcEncoder.kt`: Integrated `HevcFormatDetector`, stopped blind csd prepending, added AU diagnostic log dumping.
  - `UdpStreamSender.kt`: Token bucket pacer, MTU 1200 default, RTT/clock offset tracking.
  - `Stream4kController.kt`: RTT/clock offset latency estimation in ping/pong, bitrate sync to pacer, warning cleanup.
  - `RtpHevcPacketizerTest.kt`, `HevcFormatDetectorTest.kt`, `UdpStreamSenderTest.kt`: Unit tests for all changes.
- **Build status**: PASS (52 tests passed).

## Artifact Index
- `changes.md` — List of modified files and change details.
- `handoff.md` — 5-component handoff report.
