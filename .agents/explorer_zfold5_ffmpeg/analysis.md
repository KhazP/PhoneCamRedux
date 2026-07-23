# Comprehensive Audit Report: FFmpeg, Parameter-Set, Keyframe Gating, Decoder Recovery, and D3D11VA Behavior

## Executive Summary
This audit investigates the root causes behind repeated FFmpeg and D3D11VA decoding errors in `PhoneCamRedux` (`desktop/windows/src/main.cpp` and `desktop/core/`):
- `PPS id out of range`
- `PPS changed between slices`
- `Skipping invalid undecodable NALU`
- `First slice in a frame missing`
- `Missing POC references, RPS construction failures`

The investigation identified **five major systemic defects** spanning decoder context initialization, parameter-set (VPS/SPS/PPS) tracking, RTP depacketization error signaling, keyframe recovery/flushing, and D3D11VA thread safety.

---

## 1. FFmpeg Decoder Context Initialization & Parser Audit

### 1.1 `AVCodecParserContext` Absence
- **Observation**: Neither `av_parser_init(AV_CODEC_ID_HEVC)` nor `av_parser_parse2()` is used in `desktop/windows/src/main.cpp` or `desktop/core/`. Raw access unit buffers assembled by `RtpHevcDepacketizer` are passed directly into `avcodec_send_packet()`.
- **Impact**: Without `AVCodecParserContext`, FFmpeg cannot perform stream-level NAL parsing, slice header validation, or parameter-set extraction prior to frame submission. The HEVC decoder context receives raw packets without pre-parsed headers or frame boundaries.

### 1.2 Uninitialized Extradata
- **Observation**: `codec->extradata` is never set (`codec->extradata_size = 0`).
- **Impact**: Parameter sets (VPS, SPS, PPS) are not pre-populated into `AVCodecContext`. FFmpeg must rely 100% on in-band NALUs present in the bitstream.

### 1.3 RTSP Mode Extradata Copy Omission
- **Observation**: In `main.cpp` (lines 1141-1174, 1341-1401), `AVCodecContext` is allocated and opened at startup *before* `demuxerThread` opens the RTSP stream. When `avformat_open_input()` and `avformat_find_stream_info()` execute in `demuxerThread`, `main.cpp` **never calls `avcodec_parameters_to_context(codec, stream->codecpar)`**.
- **Impact**: Even in RTSP mode, `codec` lacks SDP extradata, initial width/height, and pixel format parameters, causing FFmpeg to fail initial parameter resolution.

---

## 2. Annex-B Start Code Handling & Depacketization Integrity

### 2.1 Start Code Preservation
- **Observation**: `RtpHevcDepacketizer` (`desktop/core/rtp_hevc.cpp`) correctly prepends 4-byte Annex-B start codes (`0x00 0x00 0x00 0x01`) to single NAL units (line 341), sub-NALs in Aggregation Packets (AP, line 276), and reassembled Fragmentation Units (FU, line 321).

### 2.2 Incomplete Access Unit Emission with `complete = true`
- **Observation**: In `rtp_hevc.cpp` (lines 245-248, 330-338):
  ```cpp
  if (!contiguous && fuActive_) {
    abortFu();
    fuAborted = true;
  }
  ```
  When an FU sequence suffers packet loss, `abortFu()` discards `fuBuffer_`. However, `auBuffer_` still retains preceding NAL units. When the next RTP timestamp or marker bit arrives, `emitAccessUnit(true)` delivers `auBuffer_` with `complete = true`.
- **Impact**: Incomplete frames missing critical slices are delivered to `avcodec_send_packet()` labeled as complete. `PhoneCamClient`'s callback check (`if (!complete && mode_ == TransportMode::UDP) sendJson(makePliMessage());`) is bypassed, preventing automatic Keyframe/PLI requests upon packet loss.

---

## 3. Parameter-Set (VPS/SPS/PPS) Handling Analysis

### 3.1 Lack of Parameter-Set Tracking / Caching
- **Observation**: Unlike `desktop/macos/src/main.mm` (which caches VPS, SPS, and PPS NALUs and rebuilds format descriptions), `desktop/windows/src/main.cpp` and `desktop/core/` perform **zero parameter-set tracking, caching, or injection**.
- **Impact on Error Symptoms**:
  1. **"PPS id out of range"**: When packet loss drops a PPS NAL unit or when a client connects mid-stream, slice headers reference a `pps_id` that FFmpeg's decoder context has never parsed.
  2. **"PPS changed between slices"**: A missing or corrupt PPS packet causes slice header parsing to evaluate inconsistent parameter set IDs.
  3. **"Skipping invalid undecodable NALU"**: FFmpeg drops slice NALUs because no valid active SPS/PPS exists in the decoder context.
  4. **"First slice in a frame missing"**: Occurs when packet loss drops slice 0 (`first_slice_segment_in_pic_flag`), or when PPS parsing fails for slice 0.
  5. **"Missing POC references, RPS construction failures"**: Without valid reference frames or parameter sets, Reference Picture Set (RPS) evaluation in `hevc_frame_start()` fails completely.

---

## 4. Keyframe Gating, Decoder Flush & Recovery Audit

### 4.1 Omission of `avcodec_flush_buffers`
- **Observation**: `avcodec_flush_buffers(codec)` is **never called anywhere** in `desktop/windows/src/main.cpp` or `desktop/core/`.
- **Impact**: When decoding errors occur, FFmpeg's internal Decoded Picture Buffer (DPB) and RPS retain corrupted reference state. Even when a keyframe (IDR) eventually arrives, the un-flushed decoder context attempts to reference stale DPB frames, perpetuating decoding failures.

### 4.2 Absence of Keyframe Gating
- **Observation**: When `avcodec_send_packet()` returns `< 0` (line 1303), `main.cpp` increments `decodeErrors` and calls `requestKeyFrame()`, but **does not gate or drop subsequent P-frames**.
- **Impact**: The receiver continues pushing corrupted P-frames into `avcodec_send_packet()`, filling logs with errors for every packet until a keyframe arrives.

### 4.3 Keyframe Request (PLI) Delays & Throttling
- **Observation**:
  - In `main.cpp` (lines 1321-1331), PLI requests based on empty decoder output require 30 consecutive empty frames (~500ms at 60fps) and are rate-limited to once per 1000ms.
  - In `PhoneCamClient`, `sendJson(makePliMessage())` sends `{"version":"1.0","type":"pli"}`. If the sender expects a different keyframe request structure or drops PLI JSON packets over UDP, recovery stalls.

---

## 5. D3D11VA Hardware Acceleration Behavior & Thread Safety

### 5.1 Hardware Decoder State under Corrupted Input
- **Observation**: D3D11VA hardware acceleration delegates frame decoding to GPU driver hardware interfaces (`ID3D11VideoDecoder`).
- **Impact**: Unlike software decoding (which tolerates corruption with visual artifacts), D3D11VA GPU drivers fail strictly when hardware reference surfaces or slice parameters are corrupted. Without calling `avcodec_flush_buffers(codec)` to clear D3D11VA hardware decoder state, GPU video decoder surface allocations lock up, returning `AVERROR_UNKNOWN` or blank/frozen frames.

### 5.2 Thread Safety Violation on `ID3D11DeviceContext`
- **Observation**:
  - In `main.cpp` line 1230, `processDecodedFrame()` calls `g_d3d11Context->CopySubresourceRegion(...)` on the **decoder / network receive thread** inside `decodeMutex`.
  - In `main.cpp` lines 1483-1520, `g_d3d11Pipeline.processFrame()` (`VideoProcessorBlt`) and sink readbacks (`CopyResource`, `Map`) access `g_d3d11Context` on the **main thread** WITHOUT locking `decodeMutex`.
- **Impact**: Direct3D 11 device contexts are not thread-safe by default. Simultaneous access across threads without D3D11 multithread protection or mutual exclusion causes GPU driver race conditions, graphics corruption, and `DXGI_ERROR_DEVICE_REMOVED` crashes.

---

## Recommended Remediation Steps (For Implementation Team)

1. **Parser & Parameter-Set Caching**:
   - Initialize `AVCodecParserContext` via `av_parser_init(AV_CODEC_ID_HEVC)`.
   - Implement VPS/SPS/PPS caching in `RtpHevcDepacketizer` or `PhoneCamClient`, and prepend cached parameter sets to IDR keyframes.
2. **Fix RTSP Extradata Initialization**:
   - Call `avcodec_parameters_to_context(codec, stream->codecpar)` after `avformat_find_stream_info()` in RTSP mode.
3. **Depacketizer Completeness Flag**:
   - Fix `RtpHevcDepacketizer` so `emitAccessUnit()` sets `complete = false` whenever an FU fragment in that AU was aborted/dropped.
4. **Keyframe Gating & Decoder Flushing**:
   - Invoke `avcodec_flush_buffers(codec)` when a decoding failure occurs or when receiving a fresh IDR keyframe after loss.
   - Implement keyframe gating: drop all incoming P-frames after a decode error until an IDR frame with valid VPS/SPS/PPS is received.
5. **D3D11VA Thread Synchronization**:
   - Protect all calls to `g_d3d11Context` (including `processDecodedFrame`, `VideoProcessorBlt`, `CopyResource`, and `Map`) with a unified D3D11 mutex or enable `ID3D11Multithread` protection.
