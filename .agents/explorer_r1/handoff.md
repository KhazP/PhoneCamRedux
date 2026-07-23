# Handoff Report — Explorer 1 (Round 1 4K60 Continuous Improvement)

**Date:** 2026-07-21  
**Agent:** Explorer 1  
**Working Directory:** `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1`  
**Target Handoff Recipient:** Orchestrator & Implementer Agents  

---

## 1. Observation

1. **NV12 Plane Copy Bug**:
   - File: `desktop/windows/src/main.cpp`, Lines 1037--1038
   - Exact code:
     ```cpp
     g_d3d11Context->CopySubresourceRegion(intermediateTex, 0, 0, 0, 0, decTex, slice, nullptr);
     g_d3d11Context->CopySubresourceRegion(intermediateTex, 1, 0, 0, 0, decTex, decDesc.ArraySize + slice, nullptr);
     ```
   - Description: `intermediateTex` is created with `ArraySize = 1` and `MipLevels = 1` in `DXGI_FORMAT_NV12`. It has only 1 subresource (index 0). Line 1038 attempts to access `DstSubresource = 1` and `SrcSubresource = decDesc.ArraySize + slice`, both of which are out-of-bounds for D3D11 resource arrays.

2. **TexturePool Race / Stale Texture Pollution**:
   - File: `desktop/windows/src/main.cpp`, Line 972, Lines 1022--1025, Line 1283
   - Exact code:
     ```cpp
     // Line 1022-1025:
     if (g_nv12Pool.width != decoded->width || g_nv12Pool.height != decoded->height) {
       g_nv12Pool.release();
       g_nv12Pool.init(g_d3d11Device, decoded->width, decoded->height, DXGI_FORMAT_NV12);
     }
     // Line 1283:
     {
       std::lock_guard<std::mutex> qLock(queueMutex);
       g_nv12Pool.put(df.gpuTexture);
     }
     ```
   - Description: `g_nv12Pool.release()` clears `pool` on resolution change without invalidating pending frames in `frameQueue`. Main thread calls `g_nv12Pool.put(df.gpuTexture)` on old frame textures, polluting the new resolution pool with stale texture dimensions.

3. **Packetizer Ring Buffer Size & Doc Drift**:
   - Files: `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt:19`, `ios/PhoneCamSend/RtpSwiftPacketizer.swift:19`, `docs/verification-4k60.md:75`
   - Android code: `private val history = arrayOfNulls<ByteArray>(256)`
   - iOS code: `private var history = [Data?](repeating: nil, count: 256)`
   - Doc claim (`docs/verification-4k60.md:75`): `"65536-packet ring buffer"`
   - Description: Doc claims 64k ring buffer, but source code allocates 256 entries. At 4K60 35 Mbps (~3125 pkts/sec), 256 packets wrap around in ~82 ms, breaking NACK retransmission for RTT > 80 ms.

4. **Missing 1080p30 Tier & Feedback Wire Spec Gaps**:
   - Files: `docs/protocol-4k60.md:54-58`, `Stream4kController.kt:378-382`, `ControlClient.swift:52-56`
   - Description: 1080p30 (4-8 Mbps) is required in `ORIGINAL_REQUEST.md` backlog item P0, but missing in spec and implementations. Control feedback JSON only carries `loss_fraction` and `jitter_ms`, missing `nack_rate`, `rtt_ms`, `arrival_delta_ms`, and congestion state.

---

## 2. Logic Chain

1. **Observing Line 1038 in `desktop/windows/src/main.cpp`**:
   - `intermediateTex` is constructed with `ArraySize = 1` and `MipLevels = 1`.
   - Total subresource count for `intermediateTex` is $1 \times 1 = 1$ (index 0).
   - Attempting to pass `DstSubresource = 1` to `CopySubresourceRegion` triggers a D3D11 runtime validation error (`Subresource index out of range`).
   - Therefore, UV plane copying is dropped/failed during D3D11VA decoding.

2. **Observing Resolution Transition in `TexturePool`**:
   - When ABR steps down from 4K60 to 1080p60, `processDecodedFrame` re-initializes `g_nv12Pool` with width=1920, height=1080.
   - However, `frameQueue` still holds 4K `DecodedFrame` objects submitted prior to re-initialization.
   - When the rendering loop processes these 4K frames and calls `g_nv12Pool.put(df.gpuTexture)`, a 4K D3D11 texture is placed into the 1080p pool vector.
   - The next call to `g_nv12Pool.get()` returns a 4K texture when a 1080p texture is expected, causing D3D11 VideoProcessor dimension mismatch.

3. **Observing Sender NACK History Buffer**:
   - Code allocates `history` array of size 256 (`sequenceNumber % 256`).
   - At 35 Mbps (4K60), ~3,125 RTP packets are transmitted per second.
   - 256 packets correspond to $\frac{256}{3125} \approx 81.9\text{ ms}$ of media history.
   - Any NACK request received $> 81.9\text{ ms}$ after initial send results in sequence number mismatch in `getPacket()`, returning `null` and failing retransmission.

4. **Synthesizing Network Adaptation Requirements**:
   - To sustain 4K60 video streaming over lossy WiFi, loss-based signals must be augmented with delay-based signals (inter-arrival delta, RTT, NACK rate).
   - Designing a 32-byte binary wire specification alongside a expanded JSON feedback protocol provides zero-overhead feedback for UDP and backward compatibility for control channels.

---

## 3. Caveats

- Physical hardware WiFi testing (Samsung Z Fold 5 over live 5GHz WiFi router) was not executed in this read-only audit turn; analysis is based on static code tracing, spec auditing, and mathematical network modeling.
- Hardware GPU decoding behavior on macOS (VideoToolbox) and Windows (D3D11VA) under extreme resolution switching was evaluated via code path analysis.

---

## 4. Conclusion

The 4K60 streaming pipeline has sound baseline components, but contains 3 critical defects and 2 protocol gaps that prevent reliable wireless 4K60 streaming:
1. **Windows D3D11 NV12 plane-copy out-of-bounds bug** (line 1038) breaks GPU chroma plane copying.
2. **TexturePool race condition** corrupts GPU resources upon ABR resolution changes.
3. **NACK history buffer truncation** (256 entries) causes retransmission failure under realistic RTTs ($>80\text{ ms}$).
4. **Missing 1080p30 tier** and **incomplete feedback wire spec** block full WebRTC GCC delay-based adaptive bitrate control.

Detailed fix designs, binary wire formats, 4-tier ladder rules, protocol vector plans, and latency percentile designs are fully documented in `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1\analysis.md`.

---

## 5. Verification Method

1. **Verify NV12 Subresource Bug**:
   - Inspect `desktop/windows/src/main.cpp:1037-1038`.
   - Confirm `intermediateTex` has `ArraySize = 1` and `MipLevels = 1`.
   - Invalidation condition: `DstSubresource` parameter equal to `1` on a 1-subresource texture.

2. **Verify NACK History Ring Buffer Size**:
   - Inspect `android/app/src/main/java/com/phonecam/stream4k/RtpHevcPacketizer.kt:19`.
   - Inspect `ios/PhoneCamSend/RtpSwiftPacketizer.swift:19`.
   - Confirm array capacity is 256 rather than 4,096 or 65,536.

3. **Verify Detailed Analysis Document**:
   - Inspect `C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1\analysis.md`.
