# Handoff Report: FFmpeg & D3D11VA Decoder Error Audit

## 1. Observation

Direct observations from source code analysis:

- **Missing `AVCodecParserContext` & Extradata**:
  - `desktop/windows/src/main.cpp`: `av_parser_init` is never called. `codec->extradata` is uninitialized (`extradata_size = 0`).
  - `desktop/windows/src/main.cpp:1341-1401`: `demuxerThread` opens RTSP `AVFormatContext` but never calls `avcodec_parameters_to_context(codec, stream->codecpar)`.

- **Annex-B Start Code & Depacketizer Integrity**:
  - `desktop/core/rtp_hevc.cpp:10`: `constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};`. Prepended to single NALs (line 341), sub-NALs (line 276), and FUs (line 321).
  - `desktop/core/rtp_hevc.cpp:245-248, 330-338`: `abortFu()` resets `fuBuffer_` on missing sequence numbers, but `emitAccessUnit(true)` still emits `auBuffer_` as `complete = true` when next timestamp/marker arrives.
  - `desktop/core/phonecam_client.cpp:211-216`: PLI request check `if (!complete && mode_ == TransportMode::UDP) sendJson(makePliMessage());` is never triggered because `complete` is reported as `true`.

- **Parameter-Set Handling**:
  - `desktop/core/rtp_hevc.cpp` & `desktop/windows/src/main.cpp`: No parameter-set (VPS type 32, SPS type 33, PPS type 34) caching, tracking, or keyframe injection exists (unlike `desktop/macos/src/main.mm:119-125`).

- **Keyframe Gating & Flush**:
  - `avcodec_flush_buffers` is never called in `desktop/windows/src/main.cpp` or `desktop/core/`.
  - `desktop/windows/src/main.cpp:1303-1309`: On `avcodec_send_packet < 0`, `decodeErrors` is incremented and `requestKeyFrame()` is called, but subsequent corrupt P-frames are not gated/dropped.

- **D3D11VA Hardware Acceleration & Threading**:
  - `desktop/windows/src/main.cpp:1230`: `processDecodedFrame` executes `g_d3d11Context->CopySubresourceRegion(...)` on the decoder/receive thread inside `decodeMutex`.
  - `desktop/windows/src/main.cpp:1483-1520`: Main thread calls `g_d3d11Pipeline.processFrame` (`VideoProcessorBlt`), `CopyResource`, and `Map` on `g_d3d11Context` without holding `decodeMutex`.

---

## 2. Logic Chain

1. **Observation 1 & 3** show that `AVCodecContext` is opened without extradata or `AVCodecParserContext`, and parameter sets (VPS/SPS/PPS) are not cached or injected into keyframes.
   - *Inference*: When packet loss drops in-band VPS/SPS/PPS packets over UDP, or when a client connects mid-stream, FFmpeg receives slice NALUs without valid parameter sets in its decoder context.
   - *Outcome*: FFmpeg outputs errors: `PPS id out of range`, `PPS changed between slices`, `Skipping invalid undecodable NALU`, `First slice in a frame missing`, and `Missing POC references, RPS construction failures`.

2. **Observation 2** shows `RtpHevcDepacketizer` emits damaged access units (where FU fragments were aborted) with `complete = true`.
   - *Inference*: `PhoneCamClient` does not detect incomplete frames and fails to trigger immediate PLI keyframe requests upon packet loss.
   - *Outcome*: Incomplete, corrupted frames are submitted to `avcodec_send_packet()`.

3. **Observation 4** shows `avcodec_flush_buffers()` is never called and keyframe gating is absent.
   - *Inference*: When decoding fails, FFmpeg's internal DPB (Decoded Picture Buffer) and RPS state remain contaminated. Without a flush, even when an IDR keyframe arrives, FFmpeg fails to reconstruct reference picture sets.
   - *Outcome*: Error cascades persist continuously after initial packet loss.

4. **Observation 5** shows `g_d3d11Context` is accessed simultaneously across threads (decoder thread vs main loop thread) without D3D11 multithread protection or mutex locking.
   - *Inference*: Concurrent unsynchronized calls to `ID3D11DeviceContext` violate Direct3D 11 single-threaded access rules.
   - *Outcome*: D3D11VA hardware decoding encounters GPU driver race conditions, execution failures, and `DXGI_ERROR_DEVICE_REMOVED` crashes under corrupted input.

---

## 3. Caveats

- **Android Sender In-band Parameter Set Frequency**: The Android sender's MediaCodec configuration determines how often VPS/SPS/PPS NALUs are output (e.g. `KEY_I_FRAME_INTERVAL`). If the sender includes in-band VPS/SPS/PPS before *every* keyframe, parameter-set loss only occurs when the keyframe header packet itself is lost.
- **Network Environment**: On loss-free USB ADB tunnels (`--auto-usb`), parameter-set loss and sequence gaps are minimal, obscuring these defects during USB testing.

---

## 4. Conclusion

FFmpeg and D3D11VA produce repeated errors (`PPS id out of range`, `PPS changed between slices`, `Skipping invalid undecodable NALU`, `First slice in a frame missing`, `Missing POC references, RPS construction failures`) due to:
1. Uninitialized extradata and lack of parameter-set caching/injection.
2. Silent emission of incomplete access units labeled as `complete = true` by the depacketizer, bypassing immediate PLI.
3. Total absence of `avcodec_flush_buffers()` and keyframe gating upon decode failure.
4. Concurrent, unsynchronized multi-threaded calls to `ID3D11DeviceContext`.

---

## 5. Verification Method

1. **Inspect Analysis File**:
   Read `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_zfold5_ffmpeg\analysis.md`.
2. **Code Inspection**:
   - `desktop/windows/src/main.cpp`: Verify absence of `avcodec_flush_buffers`, `av_parser_init`, and mutex protection on `g_d3d11Context` in `main.cpp:1483`.
   - `desktop/core/rtp_hevc.cpp:330-358`: Verify `emitAccessUnit` parameters after `abortFu()`.
3. **Build & Test Verification**:
   - Run existing conformance tests using CMake / CTest or `conformance_tests.exe`.
