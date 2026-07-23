# Changes Summary: Android Sender HEVC Stream4K Fixes

## Modified & Created Files

1. `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt`
   - **Fixed 12-byte RTP Header**: Updated `RTP_HEADER_SIZE` from 20 to 12. Changed byte 0 to `0x80.toByte()` (V=2, P=0, X=0, CC=0), removing forced 8-byte extension header (`0xBE 0xDE`) that prepended garbage to the HEVC payload.
   - **Removed Destructive `addTrimmed()`**: Replaced `addTrimmed()` with `addNal()`, preserving all trailing `0x00` bytes in NAL units and PPS parameter sets to prevent bitstream corruption.
   - **Fixed Modulo Indexing**: Replaced `seq % 4096` with `((seq % 4096) + 4096) % 4096` in `getPacket()` and `writeRtpHeader()` to prevent `ArrayIndexOutOfBoundsException` on negative sequence numbers.
   - **Thread Safety**: Wrapped history array reads and writes in `synchronized(history)` locks for thread-safe NACK retransmissions.
   - **Parameter Set Deduplication**: Replaced reverse-loop boolean flags (`seenPps`) with exact byte-content deduplication (`seenNalBytes`), preserving distinct secondary PPS NAL units.
   - **Default MTU**: Changed `DEFAULT_MTU` to 1200.

2. `android/app/src/main/java/com/phonecam/stream4k/HevcFormatDetector.kt` (New File)
   - **Bitstream Auto-Detection**: Auto-detects Annex-B (3/4-byte start codes), 4-byte length-prefixed NALUs, and ISO/IEC 14496-15 `hvcC` DecoderConfigurationRecord (`csd-0`).
   - **Annex-B Normalization**: `toAnnexB()` normalizes all input formats to canonical 4-byte start code Annex-B Access Units.
   - **Parameter Set Inspection**: `containsParameterSets()` determines if an AU carries VPS (32), SPS (33), or PPS (34) NALUs.
   - **Diagnostic Dumping**: `summarizeAu()` extracts NAL count, NAL types list, byte length, and SHA-256 digest.

3. `android/app/src/main/java/com/phonecam/stream4k/HevcEncoder.kt`
   - **Stopped Blind CSD Prepending**: Keyframe buffers that already contain VPS/SPS/PPS NAL units no longer get duplicate `csd-0` prepended.
   - **Diagnostic AU Log Dumping**: Logs raw MediaCodec byte size, canonical AU length, PTS (us), keyframe status, NAL count, NAL types, and SHA-256 hash.

4. `android/app/src/main/java/com/phonecam/stream4k/UdpStreamSender.kt`
   - **Token Bucket Packet Pacer**: Implemented leaky/token bucket pacing (`pacingBitrateBps`, `tokens`, microsecond precision sleeping) to spread 4K frame bursts over frame intervals instead of 0 ms socket dumps.
   - **MTU Configuration**: Default MTU set to 1200 bytes.
   - **Bitrate Adaptation Sync**: Added `setBitrate()` to adjust pacing rate dynamically.
   - **RTT/Clock Offset Tracking**: Exposed `rttMs` and `clockOffsetMs` and included them in stats updates.

5. `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt`
   - **RTT & Clock Offset Estimation**: Added `rttMs`, `clockOffsetMs`, and `updateRttAndClockOffset()`. Enhanced `"ping"` / `"pong"` control messages to include server timestamp, client timestamp echo, RTT, and clock offset.
   - **Bitrate Sync**: Synced adapted bitrates to `sender.setBitrate()` on all ABR ladder changes.
   - **Clean Warning Removal**: Replaced deprecated `Char.toByte()` with `Char.code.toByte()`.

6. `android/app/src/test/java/com/phonecam/stream4k/` Unit Tests
   - `RtpHevcPacketizerTest.kt`: Updated for 12-byte header, added negative seq lookup tests, secondary PPS preservation tests, and trailing zeros preservation tests.
   - `HevcFormatDetectorTest.kt` (New File): Full unit coverage for Annex-B, length-prefixed, `hvcC`, parameter set detection, and AU summary.
   - `UdpStreamSenderTest.kt` (New File): Unit coverage for token bucket pacing initialization, bitrate updates, and RTT/clock offset tracking.
