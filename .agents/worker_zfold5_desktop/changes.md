# Changes Summary — Desktop C++ Receiver HEVC Fixes & Diagnostic Mode

## Modified Files

1. `desktop/core/rtp_hevc.h` & `desktop/core/rtp_hevc.cpp`
   - Added `bool auCorrupted_ = false;` member tracking to `RtpHevcDepacketizer`.
   - Updated sequence gap handling: when `!contiguous` occurs during FU processing or sequence gaps, set `auCorrupted_ = true` and call `clearAuBuffer()` / `abortFu()`.
   - Handled orphaned middle/end FU fragments by resetting buffer state and marking `auCorrupted_ = true`.
   - Fixed 12-byte RTP header stripping logic so standard 12-byte headers are handled properly without corruption.
   - Updated `emitAccessUnit(bool complete)` to emit `finalComplete = complete && !auCorrupted_`.

2. `desktop/core/playout_buffer.h` & `desktop/core/playout_buffer.cpp`
   - Replaced wall-clock arrival-time frame playout scheduling with RTP presentation timestamp (90 kHz clock rate) relative offsets.
   - Added `hasBase_`, `baseRtpTimestamp_`, and `basePlayoutTime_` private members.
   - Calculated `offsetMs = (int32_t)(rtpTimestamp - baseRtpTimestamp_) / 90.0` to set steady `playoutTime`.
   - Added automatic playout clock re-basing on timestamp discontinuities (>10s forward or <-5s backward) and queue trimming (>30 frames) to prevent playout buffer queue overflows.

3. `desktop/core/control_parser.h` & `desktop/core/control_parser.cpp`
   - Added `uint64_t timestamp = 0;` field to `ControlMessage`.
   - Implemented `makePongMessage(uint64_t timestamp)` and updated `makePingMessage(uint64_t timestamp)` for RTT measurement.
   - Updated `parseControlMessage` to extract `timestamp` from JSON control payloads.

4. `desktop/core/phonecam_client.h` & `desktop/core/phonecam_client.cpp`
   - Added `std::atomic<uint64_t> currentRttMs_{0}` to track measured RTT.
   - Handled incoming `ping` messages by responding immediately with `pong` carrying the echoed timestamp.
   - Handled incoming `pong` messages by computing round-trip time (`now - echoed_timestamp`) and updating `currentRttMs_`.
   - Updated binary feedback (32-byte) and JSON v1.1 feedback packing to include honest measured `currentRttMs_.load()`.
   - Implemented `setDiagnosticOptions(const std::string& diagnosticDir, bool dumpRtp, bool dumpAccessUnits)`.
   - Implemented `dumpRtpPacket` (saving length-prefixed raw RTP packets to `rtp_dump.bin`) and `dumpAccessUnit` (saving Annex B Access Units to `access_units.hevc`).

5. `desktop/windows/src/main.cpp`
   - Added `diagnosticDir`, `dumpRtp`, and `dumpAccessUnits` fields to `Options` struct and CLI parser `parseOptions`.
   - Added `static std::mutex g_d3d11ContextMutex;` to guard all `g_d3d11Context` calls across threads (`CopySubresourceRegion`, `CopyResource`, `Map`, `Unmap` in decoder callback, PreviewSink, SoftcamSink, snapshot renderer).
   - Initialized `AVCodecParserContext* parser = av_parser_init(AV_CODEC_ID_HEVC);` in `runReceiver`.
   - Added `inspectHevcNals` helper to extract VPS (NAL 32), SPS (NAL 33), PPS (NAL 34), and IDR (NAL 16-23) NALUs.
   - Added `codec->extradata` initialization from Annex B VPS/SPS/PPS when missing from stream configuration.
   - Implemented **Incomplete Access Unit Rejection**: if `!complete`, flush decoder buffers (`avcodec_flush_buffers`), request keyframe (PLI), set `waitingForKeyframe = true`, and drop frame.
   - Implemented **Decoder Synchronization Gate**: drop non-keyframe P-frames when `waitingForKeyframe` is true until a clean IDR keyframe arrives with valid VPS/SPS/PPS parameter sets.
   - Handled decode errors (`avcodec_send_packet < 0` or receive errors): flush decoder buffers, request keyframe, set `waitingForKeyframe = true`.
