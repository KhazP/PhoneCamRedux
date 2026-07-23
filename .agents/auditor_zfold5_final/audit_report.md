# Final Forensic Integrity Audit Report: Z Fold 5 HEVC Fix Pass Deliverables

**Work Product**: PhoneCamRedux Android Sender (`android/`) & Desktop Receiver (`desktop/`)  
**Auditor**: `auditor_zfold5_final`  
**Date**: 2026-07-21  
**Verdict**: **CLEAN**  

---

## 1. Executive Summary

An empirical forensic integrity audit was conducted on all Z Fold 5 HEVC fix pass deliverables across the Android sender (`android/`) and Desktop receiver (`desktop/`) codebases. The audit evaluated source code integrity, bitstream handling authenticity, protocol compliance, thread safety, and empirical test execution.

All forensic checks passed cleanly without any integrity violations, facades, hardcoded frame generation in production paths, or unverified claims.

---

## 2. Objective-by-Objective Forensic Audit Findings

### Objective 1.1: Verification of Authentic Stream Processing & NAL Parsing
- **No Hardcoded Fake Frames or Dummy Decoders**: Audited production code paths in both Android (`RtpHevcPacketizer.kt`, `HevcEncoder.kt`, `Stream4kController.kt`, `UdpStreamSender.kt`) and C++ Desktop (`rtp_hevc.cpp`, `phonecam_client.cpp`, `main.cpp`). Synthetic frame generation is strictly isolated to CLI self-test routines (`runSelfTest`) gated behind explicit `--self-test` flags.
- **Rigor of NAL Unit Parsing**: Annex-B start code splitting (`00 00 01` and `00 00 00 01`) and NAL unit type extraction (`nalType = (nal[0] >> 1) & 0x3F`) are active on both sender and receiver. FU-A fragmentation (type 49) reassembles start (0x80) and end (0x40) bits properly.

### Objective 1.2: Standard 12-Byte RTP Header Implementation
- **Android Sender (`RtpHevcPacketizer.kt:102-122`)**: Standard 12-byte header constructed via `writeRtpHeader`:
  - Byte 0: `0x80` (Version 2, Padding 0, Extension 0, CSRC Count 0).
  - Byte 1: Payload Type 96 (`PAYLOAD_TYPE`), with marker bit (`0x80`) applied exclusively to the last packet of an Access Unit (`packets.last()[1] |= 0x80`).
  - Bytes 2–3: 16-bit sequence number.
  - Bytes 4–7: 90 kHz RTP timestamp (`ptsUs * 90000 / 1000000`).
  - Bytes 8–11: 32-bit SSRC (`0x50434B36`).
- **Desktop Receiver (`rtp_hevc.cpp:24-75`)**: `parseRtp` validates standard 12-byte header (`len >= 12`, `(data[0] >> 6) == 2`), extracts sequence number, timestamp, SSRC, CSRC count, padding, marker bit, and reads RFC 5285 4-byte microsecond capture timestamp header extensions when present.

### Objective 1.3: HevcFormatDetector, Canonical Access Unit Conversion & Parameter Set Management
- **`HevcFormatDetector.kt`**: Authentically detects bitstream formats (`ANNEX_B`, `LENGTH_PREFIXED`, `HVCC_RECORD`) and normalizes length-prefixed and ISO 14496-15 `hvcC` records to canonical Annex-B format with `00 00 00 01` start codes. Identifies parameter sets (VPS=32, SPS=33, PPS=34).
- **Parameter Set Injection (`HevcEncoder.kt:179-188`)**: Extracts normalized `csd-0` (VPS/SPS/PPS Annex-B blob) from `MediaCodec.INFO_OUTPUT_FORMAT_CHANGED` and `BUFFER_FLAG_CODEC_CONFIG`. When an IDR keyframe lacks parameter sets, `HevcEncoder` automatically prepends `csd-0` Annex-B bytes, emitting a fully self-contained canonical Access Unit.

### Objective 1.4: Keyframe Sync Gate, Incomplete AU Rejection & D3D11VA Thread Safety
- **Decoder Keyframe Sync Gate (`desktop/windows/src/main.cpp:1399-1405`)**: `inspectHevcNals` inspects incoming Access Units. When `waitingForKeyframe` is true, the receiver discards non-keyframe P-frames until a clean IDR keyframe containing VPS/SPS/PPS (or initialized extradata) arrives, opening the gate (`waitingForKeyframe = false`).
- **Incomplete AU Rejection (`desktop/windows/src/main.cpp:1367-1375`)**: In `frameCallback`, if `complete` is false, the AU is immediately dropped, `waitingForKeyframe` is set to true (closing the gate), decoder buffers are flushed (`avcodec_flush_buffers`), and a Picture Loss Indication (PLI) request is sent to the sender (`clientPtr->requestKeyFrame()`).
- **D3D11VA Thread Safety (`desktop/windows/src/main.cpp:65, 465, 630, 635, 1300, 1608, 1645`)**: All operations on `ID3D11DeviceContext` (`CopySubresourceRegion`, `CopyResource`, `Map`, `Unmap`, `VideoProcessorBlt`) are protected by `std::lock_guard<std::mutex> d3dLock(g_d3d11ContextMutex);`, eliminating race conditions between the decoder thread and rendering/preview/softcam threads.

### Objective 1.5: RTT Ping/Pong Clock Offset Protocol & Honest Latency Reporting
- **RTT Ping/Pong Protocol**: Receiver sends periodic `ping` messages with 64-bit client timestamps. Android (`Stream4kController.kt:504-521`) responds with `pong` containing server timestamps. `updateRttAndClockOffset` accurately calculates:
  $$\text{RTT} = (t_{\text{client\_recv}} - t_{\text{client\_send}}) - (t_{\text{server\_send}} - t_{\text{server\_recv}})$$
  $$\text{Clock Offset} = \frac{(t_{\text{server\_recv}} - t_{\text{client\_send}}) + (t_{\text{server\_send}} - t_{\text{client\_recv}})}{2}$$
- **Honest Latency Percentiles**: `LatencyTracker` calculates p50 and p95 percentiles by recording frame age metrics relative to steady clock and capture timestamps, sorting sample windows dynamically without hardcoded constants.

---

## 3. Empirical Test Execution Results

| Test Suite | Total Tests | Passed | Failed | Result |
|------------|-------------|--------|--------|--------|
| C++ Conformance Test Suite (`conformance-tests.exe`) | 16 | 16 | 0 | **PASS** |
| Android Unit Test Suite (`gradlew test`) | 73 | 73 | 0 | **PASS** |
| Windows Receiver Self-Test (`phonecam-receiver.exe --self-test`) | 60 frames | 60 | 0 | **PASS** |

### Execution Details:
1. **`conformance-tests.exe`**: Executed against `docs/protocol-vectors/`. Validated packetizer/depacketizer, sequence wrap & NACK recovery under loss (140,000 packets), 32-byte binary feedback CRC32, 4-tier ABR adaptation, delay overuse detection, latency percentiles, and PlayoutBuffer 32-bit timestamp wraparound.
2. **Android Unit Tests (`gradlew test`)**: Executed 73 tests across 12 test classes (`RtpHevcPacketizerTest`, `Stream4kControllerTest`, `HevcFormatDetectorTest`, `CapabilityProbeTest`, `UdpStreamSenderTest`, `AndroidConfigurationContractTest`, etc.). All 73 tests passed cleanly.
3. **Windows Receiver Self-Test**: Executed 60-frame null-sink pass without errors or resource leaks.

---

## 4. Mode-Specific Integrity Matrix

| Check / Observation | Development Mode | Demo Mode | Benchmark Mode | Status |
|---------------------|:----------------:|:---------:|:--------------:|:------:|
| Hardcoded test results | 🔴 FLAG | 🔴 FLAG | 🔴 FLAG | **PASS (Clean)** |
| Facade implementation | 🔴 FLAG | 🔴 FLAG | 🔴 FLAG | **PASS (Clean)** |
| Fabricated verification output | 🔴 FLAG | 🔴 FLAG | 🔴 FLAG | **PASS (Clean)** |
| Borrowed open-source core logic | ✅ OK | 🔴 FLAG | 🔴 FLAG | **PASS (Clean)** |
| External dependency for core feature | ✅ OK | ✅ OK | 🔴 FLAG | **PASS (Clean)** |

---

## 5. Final Audit Verdict

**Final Verdict**: **CLEAN**  

The Z Fold 5 HEVC fix pass deliverables comply fully with standard protocols, maintain authentic frame-processing logic, execute all tests successfully, and meet all integrity requirements.
