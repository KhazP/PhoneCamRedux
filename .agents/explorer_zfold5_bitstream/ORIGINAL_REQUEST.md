## 2026-07-21T18:50:30Z
Audit HevcEncoder.kt, RtpHevcPacketizer.kt, UdpStreamSender.kt, and Stream4kController.kt in android/app/src/main/java/com/phonecam/stream4k/.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_zfold5_bitstream.
Objective:
Determine how Samsung Galaxy Z Fold 5 MediaCodec formats HEVC output and why it causes severe bitstream corruption (PPS id out of range, PPS changed between slices, invalid NALU, first slice missing, etc.).
Key Audit Tasks:
1. Detect whether MediaCodec HEVC output on Samsung Z Fold 5 is Annex-B (3/4-byte start codes 0x000001 / 0x00000001) or length-prefixed (4-byte length header per NALU).
2. Examine csd-0, csd-1, csd-2 buffer parsing. Is csd-0 Annex-B or HEVCDecoderConfigurationRecord (hvcC)?
3. Audit how VPS/SPS/PPS parameter sets are handled: are they prepended blindly on every keyframe, duplicated, or stale?
4. Audit NAL unit extraction when a MediaCodec buffer contains multiple NAL units (e.g. VPS + SPS + PPS + IDR slice in one buffer).
5. Specify exact Kotlin design for:
   - Robust format detection (Annex-B vs length-prefixed).
   - Canonical internal access-unit representation (one AU conversion point).
   - NAL header validation and declared length checking.
   - Diagnostic dumping: raw MediaCodec output, canonical AU, NAL count/types, byte length, PTS, keyframe flag, SHA-256 hash.
Write your analysis to analysis.md in your working directory and deliver handoff.md. Send a message to parent when done.
