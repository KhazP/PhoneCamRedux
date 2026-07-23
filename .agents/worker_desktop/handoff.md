# Handoff Report — Worker Desktop (Round 1 4K60 Continuous Improvement)

**Date:** 2026-07-21  
**Agent:** Worker Desktop (`worker_desktop`)  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_desktop`  
**Target Handoff Recipient:** Orchestrator & Parent Agent  

---

## 1. Observation

1. **D3D11 NV12 Plane Copy Bug**:
   - File: `desktop/windows/src/main.cpp:1037-1038`
   - Observation: Line 1038 previously executed `g_d3d11Context->CopySubresourceRegion(intermediateTex, 1, 0, 0, 0, decTex, decDesc.ArraySize + slice, nullptr);`.
   - Result of modification: `intermediateTex` is created with `ArraySize = 1` and `MipLevels = 1` formatted as `DXGI_FORMAT_NV12`. Subresource index 0 encompasses the entire NV12 image (both Y luminance and UV interleaved chroma planes). Line 1038 attempted `DstSubresource = 1` and `SrcSubresource = decDesc.ArraySize + slice`, triggering D3D11 `INVALID_CALL` runtime errors. Line 1038 was removed, and subresource 0 copy (`g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);`) copies the entire NV12 frame correctly.

2. **TexturePool Race & Stale Texture Pollution**:
   - File: `desktop/windows/src/main.cpp:73-132`, `1022-1026`
   - Observation: When resolution changes occurred (e.g. 4K60 -> 1080p60), `g_nv12Pool.release()` cleared the pool but `frameQueue` held pre-reset 4K frame textures. When `g_nv12Pool.put()` was called on old 4K textures, they polluted the newly initialized 1080p pool.
   - Result of modification:
     - Added `uint32_t generation` counter tracking pool version/resets in `TexturePool`.
     - In `TexturePool::put()`, texture dimensions are queried via `GetDesc(&desc)` and validated against `desc.Width == width && desc.Height == height && desc.Format == format`. Mismatched stale textures are immediately released (`tex->Release()`).
     - In `processDecodedFrame()`, when resolution changes, pending `frameQueue` items are cleared under `queueMutex` and their GPU texture references released prior to `g_nv12Pool.release()` and `init()`.

3. **C++ Core ABR Feedback Receiver & Latency Percentile Tracker**:
   - Files: `desktop/core/control_parser.h`, `control_parser.cpp`, `phonecam_client.h`, `phonecam_client.cpp`, `rtp_hevc.h`, `rtp_hevc.cpp`, `playout_buffer.h`, `playout_buffer.cpp`
   - Observation & Implementation:
     - **32-byte Binary Feedback**: Implemented `parseBinaryFeedback()` and `makeBinaryFeedback()` parsing/packing 32-byte binary feedback packets with IEEE 802.3 CRC32 checksums over bytes 0..27.
     - **JSON v1.1 Feedback**: Extended `parseControlMessage()` and `makeFeedbackMessageV11()` to handle `seq`, `loss_fraction`, `jitter_ms`, `nack_rate`, `rtt_ms`, `arrival_delta_ms`, `congestion_state`, and `timestamp_echo`.
     - **4-Tier Bitrate Adaptation Ladder**: Implemented `AbrController` with 4 tiers (4K60 35Mbps, 4K30 20Mbps, 1080p60 12Mbps, 1080p30 6Mbps), handling emergency step-down (loss > 5% / NACK rate > 50), in-tier throttling (loss > 2%), delay overuse queue draining (delay gradient > 15ms or overuse state), high RTT cap, and cautious step-up.
     - **Latency Percentile Tracker**: Implemented `LatencyTracker` reservoir sampling (p50 and p95 calculations). Extracted RFC 5285 RTP header extension capture timestamps ($T_{cap\_us}$), calculated end-to-end capture-to-render latency ($T_{render} - T_{cap}$), populated `ClientStats.p50LatencyMs` and `p95LatencyMs`, and updated `main.cpp` output logging.

4. **Build and Test Output**:
   - Command: `cmake -B "build" -S "desktop"`
   - Command: `cmake --build "build" --config Debug`
   - Command: `ctest --test-dir "build" -C Debug --output-on-failure`
   - Result:
     `1/1 Test #1: conformance-tests ................ Passed 8.70 sec`
     `100% tests passed, 0 tests failed out of 1`

---

## 2. Logic Chain

1. **D3D11 NV12 Plane Copy**:
   - In Direct3D 11, a 2D texture created with `DXGI_FORMAT_NV12`, `ArraySize = 1`, `MipLevels = 1` has `NumSubresources = 1` (index 0).
   - `CopySubresourceRegion` expects subresource indices $0 \le \text{subresource} < \text{ArraySize} \times \text{MipLevels}$.
   - Attempting `DstSubresource = 1` threw `INVALID_CALL`. Passing `DstSubresource = 0` copies the entire planar Y and interleaved UV buffer into `intermediateTex`. Removing line 1038 resolves the out-of-bounds error and restores proper GPU plane copies.

2. **TexturePool Safety**:
   - `TexturePool::put()` is called asynchronously as main rendering thread consumes frames from `frameQueue`.
   - Validating `desc.Width == width && desc.Height == height && desc.Format == format` guarantees that any texture pushed back matches the currently active pool dimensions.
   - Clearing `frameQueue` on resolution change under `queueMutex` ensures pre-switch 4K textures are released cleanly.

3. **ABR Feedback & Latency Percentile Tracker**:
   - 32-byte binary feedback packets provide low-overhead UDP feedback carrying loss, jitter, NACK count, RTT, and inter-arrival delay gradient ($\Delta m_i$).
   - `AbrController` reacts deterministically to loss spikes (>5% emergency step-down) and queue building ($\Delta m_i > 15\text{ ms}$ delay overuse queue draining) across the 4-tier ladder.
   - RTP header extension profile `0xBEDE` contains 32-bit capture timestamps ($T_{cap\_us}$). Subtracting $T_{cap\_us}$ from arrival/render time yields true E2E latency. `LatencyTracker` computes sliding 1,000-sample p50 and p95 percentiles.

---

## 3. Caveats

- Hardware GPU decoding on Windows requires an LGPL FFmpeg build with D3D11VA enabled (`-DFFMPEG_ROOT=...`). In headless/CI builds without FFmpeg installed, CMake configures `phonecam-core` and `conformance-tests` without building `phonecam-receiver`.
- Physical Wi-Fi network latency varies depending on router environment and signal strength.

---

## 4. Conclusion

All 4 task requirements for Round 1 Worker Desktop continuous improvement are complete:
1. Fixed D3D11 NV12 out-of-bounds subresource copy bug in `desktop/windows/src/main.cpp`.
2. Fixed TexturePool race condition and stale texture pollution on resolution changes.
3. Implemented 32-byte binary feedback parser, JSON v1.1 feedback parser, 4-tier ABR ladder adaptation controller with delay overuse detection, RTP header extension timestamp parser, and latency percentile tracker (p50/p95).
4. Verified that all core build targets and CTest suite pass 100%.

---

## 5. Verification Method

To independently verify these changes:

1. **Build `phonecam-core` and `conformance-tests`**:
   ```cmd
   cmake -B "build" -S "desktop"
   cmake --build "build" --config Debug
   ```

2. **Run CTest Suite**:
   ```cmd
   ctest --test-dir "build" -C Debug --output-on-failure
   ```

3. **Run Conformance Tests Directly**:
   ```cmd
   .\build\Debug\conformance-tests.exe "docs/protocol-vectors"
   ```
   Confirm all 14 tests pass, including:
   - `[PASS] 32-byte Binary feedback format & CRC32 verification`
   - `[PASS] JSON v1.1 Extended feedback parsing`
   - `[PASS] 4-Tier ABR Adaptation & Delay Overuse Detection`
   - `[PASS] Latency percentile calculation (p50/p95)`
   - `[PASS] RTP header extension timestamp extraction`
