# Handoff Report — HEVC Access-Unit Corruption & Playout Buffer Audit

## 1. Observation

Direct code observations across the receiver engine codebase:

- **Timestamp Boundary Bug (`desktop/core/rtp_hevc.cpp:252-254`)**:
  ```cpp
  if (auActive_ && packet.timestamp != auTimestamp_) {
      emitAccessUnit(true);
  }
  ```
  `emitAccessUnit(true)` sets `complete = true` unconditionally whenever `packet.timestamp` changes, even if packet loss occurred in the previous access unit.

- **Incomplete AU Handling (`desktop/windows/src/main.cpp:1291`)**:
  ```cpp
  auto frameCallback = [&](const uint8_t* data, size_t len, uint32_t timestamp, bool) {
  ```
  The 4th callback parameter (`complete` boolean) is unnamed and unused. Damaged access units are passed directly to `avcodec_send_packet()`.

- **Missing Decoder Keyframe Gate (`desktop/windows/src/main.cpp:1303-1308`)**:
  When `avcodec_send_packet()` fails, `requestKeyFrame()` is called, but no flag or state machine stops subsequent P-frames from being sent to FFmpeg while awaiting the keyframe.

- **AU Discontinuity Corruption (`desktop/core/rtp_hevc.cpp:245-248`, `330-338`)**:
  Sequence gaps (`!contiguous`) call `abortFu()`, which clears `fuBuffer_`, but `auBuffer_` is not cleared or marked corrupted. Subsequent packets for the same timestamp append NAL units directly to `auBuffer_`.

- **NACK & Playout Buffer Timing Mismatch (`desktop/core/rtp_hevc.h:40`, `desktop/core/playout_buffer.cpp:16`, `desktop/windows/src/main.cpp:1238`)**:
  - `gapTimeoutPackets_` defaults to 256.
  - `PlayoutBuffer::push()` calculates `playoutTime = arrivalTime + targetDelayMs_` instead of RTP PTS scheduling.
  - Depacketizer burst releases cause `main.cpp` to drop decoded frames (`frameQueue.size() > 5`).

---

## 2. Logic Chain

1. **Premise**: In RTP streaming, packet loss (dropped UDP datagrams) causes gaps in sequence numbers and missing NAL unit fragments (FUs).
2. **Observation**: `RtpHevcDepacketizer` does not track an internal `auCorrupted_` flag when sequence gaps or FU aborts occur. Furthermore, when `packet.timestamp != auTimestamp_` occurs, it calls `emitAccessUnit(true)`.
3. **Deduction**: Damaged or truncated frames are mislabeled as `complete = true`.
4. **Observation**: `main.cpp`'s `frameCallback` ignores the `complete` flag entirely and forwards all payloads to FFmpeg.
5. **Deduction**: Corrupted NAL units enter the decoder, corrupting FFmpeg's decoded picture buffer (DPB).
6. **Observation**: `main.cpp` has no keyframe gate after packet loss/decode errors.
7. **Deduction**: FFmpeg continues decoding subsequent P-frames against corrupted reference frames, causing visual distortion to propagate across all frames until an IDR keyframe arrives.
8. **Observation**: `PlayoutBuffer` calculates playout time based on wall-clock `arrivalTime` rather than stream PTS, and `main.cpp` caps `frameQueue` size at 5.
9. **Deduction**: When NACK resolution emits bursts of queued packets, `PlayoutBuffer` dumps them all at once, leading to queue overflow and dropped decoded frames in `main.cpp`.

---

## 3. Caveats

- Audit was conducted via read-only analysis of source code (`rtp_hevc.cpp`, `rtp_hevc.h`, `playout_buffer.cpp`, `playout_buffer.h`, `phonecam_client.cpp`, `phonecam_client.h`, `main.cpp`).
- Sender-side behavior (Android app RTP packetization & timestamp generation) was not in scope for this audit.
- Software vs. D3D11VA hardware decoder error handling in FFmpeg may differ slightly (hardware decoders may fail silently or drop surfaces instead of returning error codes from `avcodec_send_packet`).

---

## 4. Conclusion

HEVC access-unit corruption propagation in the C++ receiver engine is caused by a multi-layered failure in stream integrity enforcement:
1. `rtp_hevc.cpp` misidentifies damaged frames as complete on timestamp boundaries and splices NAL units across sequence gaps.
2. `phonecam_client.cpp` & `playout_buffer.cpp` pass incomplete frames downstream.
3. `main.cpp` ignores frame completeness and lacks a keyframe gate, feeding damaged P-frames directly to FFmpeg.
4. Playout buffer scheduling and NACK gap timing cause burst flooding and frame dropping.

---

## 5. Verification Method

To verify these findings independently:

1. **Inspect Timestamp Boundary & Completeness Bug**:
   Review `desktop/core/rtp_hevc.cpp` lines 252–254 and line 285. Confirm `emitAccessUnit(true)` is called without checking whether sequence numbers were contiguous or FUs were aborted during the AU.

2. **Inspect Unused `complete` Flag in `main.cpp`**:
   Review `desktop/windows/src/main.cpp` line 1291. Confirm the 4th parameter of `frameCallback` is `bool` without a parameter name.

3. **Inspect Playout Time Calculation**:
   Review `desktop/core/playout_buffer.cpp` line 16. Confirm `frame.playoutTime` is computed from `arrivalTime + std::chrono::milliseconds(targetDelayMs_)`.

4. **Run Unit & Conformance Tests**:
   Run `desktop/tests/conformance_tests.cpp` or build target tests using CMake (`ctest` or test executables) to verify receiver behavior under simulated packet drop scenarios.
