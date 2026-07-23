# Technical Analysis: HEVC Access-Unit Corruption & Playout Buffer Audit

## Executive Summary

An audit of the C++ receiver engine (`desktop/core/rtp_hevc.cpp`, `rtp_hevc.h`, `phonecam_client.cpp`, `playout_buffer.cpp`, and `desktop/windows/src/main.cpp`) identified **5 major architectural defect areas** causing HEVC access-unit corruption propagation, decoder failure, and playout stuttering under packet loss:

1. **Timestamp Boundary Bug**: Incomplete/damaged access units are unconditionally flagged as `complete = true` whenever a packet with a new RTP timestamp arrives.
2. **Incomplete AU Decoding**: Damaged and incomplete access units are pushed to `PlayoutBuffer` and popped to `main.cpp`, where `frameCallback` explicitly ignores the `complete` boolean flag and feeds damaged NALUs directly to FFmpeg (`avcodec_send_packet`).
3. **Missing Decoder Synchronization Gate**: Neither `PhoneCamClient` nor `main.cpp` implements a keyframe gate state machine. After packet loss or decode errors, non-keyframe P-frames continue to be passed to FFmpeg while awaiting PLI keyframe response, propagating corrupt reference state across all subsequent frames.
4. **Access-Unit Identity & Integrity Corruption**: Sequence gaps (`!contiguous`) abort active FUs but do not discard or invalidate `auBuffer_`. Partial slice data from before the gap is concatenated directly with slice data after the gap within the same timestamp, creating structurally invalid NALU bitstreams.
5. **NACK Timing & Playout Jitter Buffer Desynchronization**: A default gap timeout of 256 packets causes long depacketizer stalls. NACK retries (up to 75ms) exceed the 50ms playout buffer budget. Playout buffer uses relative `arrivalTime` instead of RTP PTS scheduling. Burst releases from depacketizer overflow `main.cpp`'s `frameQueue` (capped at 5 frames), causing mass decoded frame drops.

---

## Detailed Audit Findings

### 1. Timestamp Boundary Bug (`desktop/core/rtp_hevc.cpp`)

#### Code Observation
In `RtpHevcDepacketizer::processPacket()` (`rtp_hevc.cpp:252-254`):
```cpp
// A newer RTP timestamp closes the previous access unit even when its
// marker packet was lost.
if (auActive_ && packet.timestamp != auTimestamp_) {
    emitAccessUnit(true);
}
```

#### Rationale & Impact
When a packet with a new RTP timestamp arrives, `emitAccessUnit(true)` is called with `complete = true`. The depacketizer assumes that the previous access unit is complete simply because a new timestamp has started.
However, if the previous access unit suffered packet loss (e.g. lost marker packet, dropped FU fragments, or sequence number gaps), the previous access unit is truncated or damaged. By passing `complete = true`, downstream components (`PhoneCamClient` and `PlayoutBuffer`) treat the damaged access unit as fully intact.

---

### 2. Incomplete AU Decoding (`phonecam_client.cpp` & `desktop/windows/src/main.cpp`)

#### Code Observation
1. **Callback Registration in `PhoneCamClient`** (`phonecam_client.cpp:211-217`):
```cpp
depacketizer_.setAccessUnitCallback([this](const uint8_t* data, size_t len, uint32_t timestamp, bool complete, uint32_t captureTimestampUs) {
    updateLastPacketTime();
    playoutBuffer_.push(std::vector<uint8_t>(data, data + len), timestamp, complete, captureTimestampUs);
    if (!complete && mode_ == TransportMode::UDP) {
        sendJson(makePliMessage());
    }
});
```
`PhoneCamClient` issues a PLI message when `!complete`, but **still pushes the incomplete frame** into `playoutBuffer_`.

2. **Frame Consumer Callback in `main.cpp`** (`desktop/windows/src/main.cpp:1291-1308`):
```cpp
auto frameCallback = [&](const uint8_t* data, size_t len, uint32_t timestamp, bool) {
  if (allSinksClosed) return;

  AVPacket* packet = av_packet_alloc();
  packet->data = const_cast<uint8_t*>(data);
  packet->size = static_cast<int>(len);
  packet->pts = timestamp;

  {
    std::lock_guard<std::mutex> lock(decodeMutex);
    int rcSend = avcodec_send_packet(codec, packet);
    ...
```
Notice that the 4th parameter (`bool`) in `frameCallback` is **unnamed and completely ignored**.

#### Rationale & Impact
`main.cpp` does not inspect whether a frame is complete. Corrupted or partial NALUs are submitted to `avcodec_send_packet()`. FFmpeg's HEVC decoder processes truncated slice data, which corrupts internal reference picture buffers (DPB). This visual corruption persists across all subsequent P-frames until a clean IDR keyframe arrives.

---

### 3. Decoder Synchronization Gate Defect (`desktop/windows/src/main.cpp`)

#### Code Observation
In `main.cpp` (`lines 1303-1334`), when `avcodec_send_packet()` fails or when 30 consecutive empty frames occur, `clientPtr->requestKeyFrame()` is called:
```cpp
if (rcSend < 0) {
  ++decodeErrors;
  if (clientPtr) {
    clientPtr->requestKeyFrame();
  }
  return;
}
```
However, there is **no synchronization gate state machine** (e.g. `waitingForKeyframe = true`).

#### Rationale & Impact
After a packet loss event or decoding error:
1. `requestKeyFrame()` sends a PLI message to the sender over UDP/TCP.
2. While waiting for the keyframe to arrive (which takes one network RTT + encoding delay, ~30–150ms), incoming non-keyframe P-frames continue to be fed directly into `avcodec_send_packet()`.
3. FFmpeg continues decoding dependent P-frames against corrupted reference frames, causing macroblock tearing and pixel smear across dozens of frames.
4. Additionally, there is no check to verify whether an IDR keyframe is preceded by valid VPS (type 32), SPS (type 33), and PPS (type 34) NAL units before passing it to the decoder.

---

### 4. Access-Unit Identity Preservation & Discontinuity Corruption (`desktop/core/rtp_hevc.cpp`)

#### Code Observation
In `RtpHevcDepacketizer::processPacket()` (`rtp_hevc.cpp:245-248` & `330-338`):
```cpp
bool fuAborted = false;
if (!contiguous && fuActive_) {
    abortFu();
    fuAborted = true;
}
```
Where `abortFu()` (`rtp_hevc.cpp:330-338`) does:
```cpp
void RtpHevcDepacketizer::abortFu() {
  if (!fuActive_) {
    return;
  }
  fuActive_ = false;
  fuBuffer_.clear();
  std::lock_guard<std::mutex> lock(statsMutex_);
  ++stats_.fusDropped;
}
```

#### Rationale & Impact
When a sequence gap occurs (`!contiguous`):
1. If an FU (fragmentation unit) was in progress, `fuActive_` is aborted and `fuBuffer_` cleared.
2. **However, `auBuffer_` is NOT cleared or marked invalid!**
3. Any NAL units already appended to `auBuffer_` prior to the gap remain in `auBuffer_`.
4. Subsequent packets with the *same RTP timestamp* (e.g. remaining slices of the frame) are appended directly behind the gap location into `auBuffer_`.
5. This splices disconnected slice fragments together, creating structurally malformed Annex-B NAL unit sequences that trigger silent codec corruption or FFmpeg decode errors.

---

### 5. NACK Generator Timing & Playout Buffer Recovery (`rtp_hevc.cpp`, `playout_buffer.cpp`, `main.cpp`)

#### Code Observation
1. **Depacketizer Gap Timeout Default** (`rtp_hevc.h:40`, `rtp_hevc.cpp:192`):
`gapTimeoutPackets_` defaults to `256` packets.
When a packet gap occurs, `releaseReady()` blocks emitting subsequent sequence numbers until 256 packets have accumulated or NACK retries fail. At 60 FPS 4K, 256 packets represents up to 15-20 video frames (~250-300ms stall).

2. **NACK Retry Duration vs. Playout Delay Mismatch** (`rtp_hevc.cpp:151-161` & `phonecam_client.cpp:206`):
- NACK retry interval = `15ms`, retries = `5` (total retry window = `75ms`).
- `PlayoutBuffer` target delay = `50ms` (for UDP).
If NACK recovery takes >50ms, the packet arrives after its playout deadline.

3. **Playout Time Calculation Bug** (`playout_buffer.cpp:16`):
```cpp
frame.arrivalTime = std::chrono::steady_clock::now();
frame.playoutTime = frame.arrivalTime + std::chrono::milliseconds(targetDelayMs_);
```
`PlayoutBuffer` calculates `playoutTime` relative to the **wall-clock arrival time** of each frame at the receiver, rather than scheduling based on RTP presentation timestamps (PTS).

4. **Burst Release & Decoder Queue Spillover** (`main.cpp:1238-1246`):
When NACK recovery or gap timeout finally resolves, `RtpHevcDepacketizer::releaseReady()` emits a burst of 10–20 accumulated frames into `PlayoutBuffer`. Because `playoutTime` for all burst frames is set to `t_burst + 50ms`, `playoutThreadFunc` pops all 10–20 frames almost simultaneously. `main.cpp` receives this burst and drops frames because `frameQueue.size() > 5`:
```cpp
if (frameQueue.size() > 5) {
  auto &oldFrame = frameQueue.front();
  if (oldFrame.gpuTexture) {
    g_nv12Pool.put(oldFrame.gpuTexture);
  }
  frameQueue.erase(frameQueue.begin()); // DROPS DECODED FRAMES!
}
```

---

## Proposed Remediation Architecture

To eliminate corruption propagation, the C++ receiver engine requires the following targeted changes:

1. **RTP Depacketizer Integrity Tracking**:
   - Add an `auCorrupted_` boolean flag to `RtpHevcDepacketizer`.
   - Set `auCorrupted_ = true` whenever sequence gap (`!contiguous`), FU abort, or packet loss occurs within an access unit.
   - Pass `completeAu = (!auCorrupted_ && marker)` to callbacks.

2. **Incomplete Frame Dropping in Receiver Callback**:
   - In `PhoneCamClient` and `main.cpp`, inspect `complete`. If `complete == false`, drop the frame before pushing to decoder/playout buffer and issue a PLI keyframe request.

3. **Decoder Keyframe Synchronization Gate**:
   - Implement a state machine in `main.cpp`: after packet loss or decode error, set `waitingForKeyframe = true`.
   - Drop all incoming non-keyframe P-frames until an IDR/CRA keyframe containing valid VPS/SPS/PPS parameter sets is received.

4. **RTP Timestamp-Based Playout Buffer Scheduling**:
   - Schedule frames in `PlayoutBuffer` using normalized RTP timestamps (PTS) rather than frame arrival time.

5. **NACK Timing Tuning**:
   - Reduce `gapTimeoutPackets_` from `256` to `16-32` packets for real-time video.
   - Adjust NACK max retries (e.g. 2-3 retries at 10ms) to fit within the 50ms playout delay budget.
