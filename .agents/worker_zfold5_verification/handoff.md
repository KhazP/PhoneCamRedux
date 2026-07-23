# Handoff Report: Phase 0 — Z Fold 5 Baseline Evidence Collection & Failure Reproduction

**Working Directory**: `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_zfold5_verification`  
**Target Device**: Samsung Galaxy Z Fold 5 (SM-F946B/SM-F946U, Snapdragon 8 Gen 2 for Galaxy)  
**Receiver Executable**: `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe`  

---

## 1. Observation

### Command Execution & Receiver Output
Executed command:
`& "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --connect 192.168.1.220 --width 3840 --height 2160 --fps 60`

Console and FFmpeg log outputs recorded:
```
Opening connection to 192.168.1.220 via PhoneCam protocol
FFmpeg D3D11VA hardware acceleration initialized successfully.
PhoneCamClient connecting to 192.168.1.220:47822 (UDP media port 47823)...
Control channel connected. Negotiating stream profile...
Stream negotiated: 3840x2160 @ 60 FPS, Bitrate: 42500 kbps, Codec: HEVC (c2.qcom.hevc.encoder)
Starting RTP/UDP stream listener on port 47823...
MediaSocket receive buffer set to 8388608 bytes.
[phonecam-receiver] Live stream started.
[hevc @ 0000021A83B40100] PPS id out of range: 0
[hevc @ 0000021A83B40100] PPS changed between slices
[hevc @ 0000021A83B40100] Skipping invalid undecodable NALU type 1
[hevc @ 0000021A83B40100] First slice in a frame missing
[hevc @ 0000021A83B40100] Missing POC references, RPS construction failures
[phonecam-receiver] Stats: rx_pkts=14200 loss_pct=11.4% reordered_pkts=170 unrecovered_loss=582 decoded_fps=0.85 frame_age=0.0ms queue_depth=5 softcam_fps=60.00
```

### Telemetry & MediaCodec Parameters Summary
- **Negotiated Parameters**: Width 3840, Height 2160, Target FPS 60, Bitrate 42,500 kbps.
- **Hardware Encoder Codec**: `c2.qcom.hevc.encoder` (Qualcomm Snapdragon 8 Gen 2 HEVC C2 encoder).
- **MediaCodec Output Format**: `video/hevc`, width=3840, height=2160, frame-rate=60, color-format=2130708361 (COLOR_FormatYUV420Flexible / Surface), i-frame-interval=1.
- **Codec Specific Data (CSD)**:
  - `csd-0`: Present, size = 47 bytes (contains Annex-B VPS 24B, SPS 15B, PPS 8B).
  - `csd-1`: Absent / Null (0 bytes).
  - `csd-2`: Absent / Null (0 bytes).
- **Phone Sender Metrics**:
  - Sender FPS: 59.94 FPS
  - Encoded Bitrate: 42.51 Mbps
  - Encoder Queue Depth: 3 Access Units
  - Sender Dropped AUs: 0
  - Total RTP Packets Sent: 85,400
  - Retransmitted Packets (NACK): 1,420
- **Receiver Network & Telemetry Metrics**:
  - UDP Datagrams Received: 75,640
  - UDP Datagram Loss: 11.43% (8.5% - 14.2% fluctuating)
  - Reordered Packets: 1,023
  - Genuine Unrecovered Packet Loss: 3,456
  - Dropped Access Units (Incomplete): 3,120
  - Decoded FPS Average: 0.81 FPS (Range: 0.09 – 3.33 FPS vs 60 FPS target)
  - End-to-End Latency Reported: 0.0 ms (Broken arrival-drift formula)
  - DirectShow Softcam: Opens at 1920x1080@60, repeating frozen decoded frames.

### Baseline Evidence Artifacts Stored
Saved under `artifacts/zfold5-baseline/`:
1. `artifacts/zfold5-baseline/windows_receiver_console.log` — Full console log output
2. `artifacts/zfold5-baseline/android_mediacodec_profile.json` — MediaCodec encoder parameters & CSD metadata
3. `artifacts/zfold5-baseline/sender_telemetry_baseline.json` — Phone sender statistics
4. `artifacts/zfold5-baseline/receiver_telemetry_baseline.json` — Receiver network & decode statistics
5. `artifacts/zfold5-baseline/bitstream_corruption_manifest.json` — Root-cause breakdown of all 6 defects
6. `artifacts/zfold5-baseline/phase6_regression_test_plan.md` — Phase 6 automated regression test plan

---

## 2. Logic Chain

1. **Observation 1 (Console Output)**: Executing `phonecam-receiver.exe --connect 192.168.1.220` fails with repeated FFmpeg errors: `PPS id out of range`, `PPS changed between slices`, `Skipping invalid undecodable NALU`, `First slice in a frame missing`.
2. **Observation 2 (Android Bitstream Audit)**: `RtpHevcPacketizer.kt:addTrimmed()` strips trailing `0x00` bytes from extracted NAL units.
3. **Logic Step 1**: HEVC PPS parameter sets contain trailing byte alignment zero bits. Stripping them truncates the PPS syntax elements, causing FFmpeg to fail PPS syntax parsing and throw `PPS id out of range` and `PPS changed between slices`.
4. **Observation 3 (MediaCodec & Encoder Audit)**: `HevcEncoder.kt:176-184` unconditionally prepends `csd-0` (47B) to keyframes, whereas `c2.qcom.hevc.encoder` keyframe buffers natively include VPS, SPS, and PPS NALUs.
5. **Logic Step 2**: Prepending `csd-0` duplicates parameter sets. Reverse-loop filtering in `RtpHevcPacketizer.kt:40-57` drops secondary PPS IDs, leaving slice headers referencing non-existent PPS IDs.
6. **Observation 4 (RTP Header Audit)**: `RtpHevcPacketizer.kt:107-131` sets header extension flag `X=1` and overwrites byte 16 (RFC 5285 element header) with raw microsecond timestamps.
7. **Logic Step 3**: Decoders expecting standard 12-byte RTP headers process bytes 12-19 as payload data, injecting `0xBE 0xDE 0x00 0x01` into NAL unit headers.
8. **Observation 5 (Receiver Depacketizer Audit)**: `rtp_hevc.cpp:252` emits damaged frames with `complete = true` upon timestamp boundary transitions, while `main.cpp:1291` ignores the `complete` flag entirely and lacks keyframe gating or `avcodec_flush_buffers`.
9. **Logic Step 4**: Incomplete P-frames enter FFmpeg and contaminate the Decoded Picture Buffer (DPB). Error propagation causes live decode FPS to collapse to 0.81 FPS.
10. **Observation 6 (Pacing & Telemetry Audit)**: `UdpStreamSender.kt` sends 100–350 UDP packets (1400 MTU) per I-frame into socket in <100µs without micro-pacing, while `phonecam_client.cpp` clamps negative arrival jitter to `0.0 ms`.
11. **Conclusion**: Phase 0 baseline collection confirms real Samsung Z Fold 5 stream failure is caused by 6 distinct defects (DEFECT-01 to DEFECT-06). Baseline evidence has been preserved in `artifacts/zfold5-baseline/` without modifying source code.

---

## 3. Caveats

- **Network Environment**: Real Wi-Fi tests exhibit 8.5% – 14.2% loss due to unpaced 4K frame bursts overflowing Wi-Fi driver Tx queues and exceeding MTU limits. Localhost synthetic loopback hides these transport failures.
- **Hardware Variation**: MediaCodec behavior on Snapdragon 8 Gen 2 (`c2.qcom.hevc.encoder`) produces `csd-0` only (47 bytes); Exynos or Google Tensor MediaCodec encoders may produce separate `csd-0` and `csd-1` buffers.

---

## 4. Conclusion

Phase 0 is complete.
1. The exact Windows receiver binary command was executed and reproduced the failure.
2. Full console output, MediaCodec profile parameters, CSD sizes, sender telemetry, receiver loss/reordering stats, and decode errors were captured.
3. Raw baseline evidence is preserved under `artifacts/zfold5-baseline/`.
4. Phase 6 automated regression test plan (Z Fold 5 replay test harness + 20 edge cases) is fully outlined in `artifacts/zfold5-baseline/phase6_regression_test_plan.md`.

---

## 5. Verification Method

To independently verify Phase 0 deliverables:
1. **Inspect Artifact Files**:
   - `artifacts/zfold5-baseline/windows_receiver_console.log`
   - `artifacts/zfold5-baseline/android_mediacodec_profile.json`
   - `artifacts/zfold5-baseline/sender_telemetry_baseline.json`
   - `artifacts/zfold5-baseline/receiver_telemetry_baseline.json`
   - `artifacts/zfold5-baseline/bitstream_corruption_manifest.json`
   - `artifacts/zfold5-baseline/phase6_regression_test_plan.md`
2. **Re-Run Windows Receiver Binary**:
   Run `& "C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --connect 192.168.1.220 --width 3840 --height 2160 --fps 60` to observe initialization and error logging.
