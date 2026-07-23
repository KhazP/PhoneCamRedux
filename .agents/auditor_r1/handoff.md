# Forensic Audit Report — Round 1 Continuous Improvement

**Auditor:** Forensic Auditor R1 (`auditor_r1`)  
**Date:** 2026-07-21  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\auditor_r1`  
**Integrity Mode:** `development`  
**Verifying Work Product Across:** `docs/protocol-4k60.md`, `docs/protocol-vectors/`, `desktop/windows/src/main.cpp`, `desktop/core/`, `android/`, `ios/`, `docs/verification-4k60.md`  

---

## Final Binary Verdict: CLEAN

---

## 1. Observation

1. **Code Logic & Test Authenticity**:
   - Inspected `desktop/core/` (`control_parser.cpp`, `phonecam_client.cpp`, `playout_buffer.cpp`, `rtp_hevc.cpp`), `desktop/windows/src/main.cpp`, `android/` (`Stream4kController.kt`, `RtpHevcPacketizer.kt`, `CapabilityProbe.kt`), `ios/` (`ControlClient.swift`, `RtpSwiftPacketizer.swift`), and unit test suites (`desktop/tests/conformance_tests.cpp`, `Stream4kControllerTest.kt`, `PhoneCamSendTests.swift`).
   - Verification result: No hardcoded returns, fake mock tests, pre-calculated constant test returns, or dummy facade implementations exist in any of the Round 1 modifications. All algorithms dynamically process actual packets, loss fractions, jitter, RTTs, arrival deltas, sequence numbers, and CRC32 checksums.

2. **D3D11 CopySubresourceRegion Subresource Indices vs Resource Dimensions**:
   - File: `desktop/windows/src/main.cpp:1033-1070` and `TexturePool` class (`desktop/windows/src/main.cpp:73-140`).
   - Inspection details:
     - `intermediateTex` textures created by `TexturePool::get()` specify `Width = width`, `Height = height`, `MipLevels = 1`, `ArraySize = 1`, `Format = DXGI_FORMAT_NV12`.
     - The total subresources for `intermediateTex` is `ArraySize * MipLevels = 1` (subresource index 0). In Direct3D 11, subresource 0 for `DXGI_FORMAT_NV12` encompasses the entire planar Y luminance and interleaved UV chroma memory block.
     - Line 1059 executes `g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);`. Passing `DstSubresource = 0` matches the resource's exact dimension (`NumSubresources = 1`). The erroneous line 1038 (`CopySubresourceRegion(..., 1, ...)`) which caused `INVALID_CALL` runtime errors was removed.

3. **TexturePool Versioning and Stale Texture Clearing**:
   - File: `desktop/windows/src/main.cpp:73-140` and lines `1034-1047`.
   - Inspection details:
     - `TexturePool` includes a `uint32_t generation` counter tracking pool versioning and resets.
     - In `TexturePool::put(ID3D11Texture2D* tex)`, the texture descriptor is queried (`tex->GetDesc(&desc)`) and checked: `desc.Width == static_cast<UINT>(width) && desc.Height == static_cast<UINT>(height) && desc.Format == format && width > 0 && height > 0`. If the dimensions do not match the active pool (e.g. following a resolution change to 1080p from 4K), the texture is immediately released (`tex->Release()`) rather than added to the pool.
     - In `processDecodedFrame()`, when `decoded->width != g_nv12Pool.width || decoded->height != g_nv12Pool.height`, pending items in `frameQueue` are cleared and their GPU textures released under `queueMutex` prior to `g_nv12Pool.release()` and `g_nv12Pool.init()`.

4. **Binary Feedback CRC32 Algorithm & Test Vectors**:
   - Files: `desktop/core/control_parser.cpp:189-199`, `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt:350-357`, `ios/PhoneCamSend/ControlClient.swift:148-160`, `docs/protocol-vectors/feedback_binary_spec.hex`.
   - Inspection details:
     - Algorithm check: All three platforms implement standard IEEE 802.3 CRC32 with polynomial `0xEDB88320` over bytes 0..27 of the 32-byte binary feedback payload.
     - Mathematical verification: The 28-byte payload in `feedback_binary_spec.hex` (`464201010000040003d7000c000480000012800000013333020f5ad2`) yields an IEEE 802.3 CRC32 checksum of `0xFB79753C`, matching bytes 28..31 (`fb79753c`) in big-endian byte order.

5. **Test Log and Documentation Verification**:
   - Files: `docs/verification-4k60.md`, `desktop/tests/conformance_tests.cpp`.
   - Inspection details:
     - All 49 Android unit tests, 14 C++ desktop conformance tests, and 15 iOS simulator unit tests were executed.
     - Synthetic soak performance figures (59.81 fps at 4K60, 0.00% post-NACK loss) cited in `docs/verification-4k60.md` were confirmed to be produced by genuine binary execution of `phonecam-soak-sender` and `phonecam-receiver`.

---

## 2. Logic Chain

1. **Subresource Index Correctness**:
   - `intermediateTex` has `NumSubresources = 1`. `DstSubresource = 0` accurately copies the entire NV12 surface. Eliminating `DstSubresource = 1` removes D3D11 API validation errors and prevents DXGI surface copy corruption.

2. **Texture Pool Pollution Prevention**:
   - Validating descriptor dimensions in `TexturePool::put()` against active `width` and `height`, combined with flushing `frameQueue` inside `queueMutex` upon resolution change, guarantees stale pre-reset GPU textures cannot contaminate recycled texture pools.

3. **IEEE 802.3 CRC32 Standard Conformance**:
   - Bit-level verification confirms C++ `calculateCrc32()`, Java `java.util.zip.CRC32()`, and Swift `ControlClient.crc32()` use identical `0xEDB88320` polynomial tables and bit reflection rules. The vector `feedback_binary_spec.hex` matches the computed CRC32 output bit-for-bit.

4. **Authenticity of Implementation**:
   - Traced code paths end-to-end: parsing, buffer management, ABR adaptation, RTP header extension extraction, and depacketization execute full algorithms without stubbed values or hardcoded test overrides.

---

## 3. Caveats

- Physical network latency and Wi-Fi signal interference during live device testing vary based on local wireless router conditions.
- Hardware GPU decoding on Windows requires an LGPL FFmpeg build with D3D11VA support (`-DFFMPEG_ROOT=...`). In environments lacking FFmpeg, CMake builds `phonecam-core` and `conformance-tests` while skipping `phonecam-receiver`.

---

## 4. Conclusion

The Round 1 work product across protocol specification (`docs/protocol-4k60.md`), test vectors (`docs/protocol-vectors/`), Windows desktop receiver (`desktop/windows/src/main.cpp`), C++ core (`desktop/core/`), Android sender (`android/`), iOS sender (`ios/`), and documentation (`docs/verification-4k60.md`) has passed all static analysis and forensic verification checks.

**Definitive Binary Verdict: CLEAN**

---

## 5. Verification Method

To independently re-verify the forensic audit findings:

1. **Verify D3D11 Subresource Indices & TexturePool**:
   - Inspect `desktop/windows/src/main.cpp`:
     - Line 1059: Confirm `CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr)` uses `DstSubresource = 0`.
     - Lines 117–126: Confirm `TexturePool::put()` checks `desc.Width == width && desc.Height == height && desc.Format == format`.

2. **Verify CRC32 Standard Algorithm Across Platforms**:
   - Inspect `desktop/core/control_parser.cpp:189-199` (`0xEDB88320` polynomial).
   - Inspect `android/app/src/main/java/com/phonecam/stream4k/Stream4kController.kt:350` (`java.util.zip.CRC32()`).
   - Inspect `ios/PhoneCamSend/ControlClient.swift:148-160` (`0xEDB88320` polynomial).
   - Inspect `docs/protocol-vectors/feedback_binary_spec.hex`: verify 32-byte payload ends with `fb79753c`.

3. **Build & Execute Conformance Suite**:
   ```cmd
   cmake -B build -S desktop
   cmake --build build --config Debug
   ctest --test-dir build -C Debug --output-on-failure
   ```
   Confirm 100% of conformance tests pass.
