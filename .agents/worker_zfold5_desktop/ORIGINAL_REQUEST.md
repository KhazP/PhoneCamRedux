## 2026-07-21T18:52:32Z
Fix Desktop C++ Receiver HEVC depacketization, playout buffer, FFmpeg decoder input, keyframe sync gate, diagnostic mode, and latency measurement in desktop/core/ and desktop/windows/src/main.cpp.

Detailed Tasks:
1. desktop/core/rtp_hevc.cpp & rtp_hevc.h:
   - Timestamp boundary & completeness bug: Do NOT mark access units as complete = true when sequence gaps or incomplete FUs exist. Track auCorrupted_ flag.
   - Sequence gap handling: Clear auBuffer_ on sequence gap / FU abort so partial NALUs are not concatenated onto subsequent frames.
   - Depacketizer RTP header handling: Correctly handle standard 12-byte RTP headers.
2. desktop/core/phonecam_client.cpp & desktop/windows/src/main.cpp:
   - Incomplete AU Rejection: Inspect complete boolean in frameCallback and drop/reject incomplete frames before sending to FFmpeg decoder.
   - Decoder Synchronization Gate: Implement keyframe sync gate in main.cpp. After loss or decode error, drop non-keyframe P-frames until a clean IDR keyframe arrives with valid VPS/SPS/PPS.
   - FFmpeg Initialization & Parser: Initialize AVCodecParserContext and set codec->extradata in main.cpp. Call avcodec_flush_buffers on decode error/keyframe request.
   - D3D11VA Thread Safety: Protect g_d3d11Context calls with a mutex between decoder thread and main rendering loop.
3. desktop/core/playout_buffer.cpp:
   - Update PlayoutBuffer to schedule frame releases based on RTP PTS rather than wall-clock arrival time to eliminate burst queue overflows.
4. RTT Ping/Pong Latency Protocol:
   - Implement desktop receiver RTT ping/pong sender response and clock offset calculation to report honest latency.
5. Diagnostic Mode:
   - Implement --diagnostic-dir <path>, --dump-rtp, and --dump-access-units CLI options.
6. Build and Test:
   - Build receiver binary and run tests (CMake / MSBuild / ctest). Include commands and results in handoff.
7. Deliver changes.md and handoff.md in your working directory, then send a completion message to parent.
