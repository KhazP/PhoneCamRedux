## 2026-07-21T15:40:28Z
You are Worker Desktop for Round 1 of PhoneCamRedux 4K60 continuous improvement.
Your working directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_desktop.

MANDATORY INTEGRITY WARNING:
DO NOT CHEAT. All implementations must be genuine. DO NOT hardcode test results, create dummy/facade implementations, or circumvent the intended task. A Forensic Auditor will independently verify your work. Integrity violations WILL be detected and your work WILL be rejected.

Instructions:
1. Read C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_r1\analysis.md and handoff.md.
2. Fix D3D11 NV12 plane copy bug in desktop/windows/src/main.cpp:
   - Fix CopySubresourceRegion out-of-bounds subresource index access (lines 1037-1038) where DstSubresource=1 was attempted on a 1-subresource NV12 texture. Ensure Y and UV interleaved data are copied correctly within subresource 0 boundaries or using proper subresource indices for decTex.
3. Fix TexturePool race condition / stale texture pollution on resolution change in main.cpp:
   - Ensure TexturePool::release() and TexturePool::put() do not pollute newly initialized pool with stale frames from frameQueue. Clear pending queue frames or track pool version/resolution generation tags.
4. Implement C++ Core ABR feedback receiver and latency percentile tracker in desktop/core/:
   - Parse 32-byte binary feedback packets and JSON v1.1 feedback messages in PhoneCamClient.
   - Implement 4-tier ladder response and delay overuse detection in C++ core.
   - Calculate p50 and p95 capture-to-render latency percentiles from RTP header extension timestamps and print stats in receiver output.
5. Run build and CTest test suite for desktop core and Windows receiver (using cmake/ctest or MSBuild/Ninja). Confirm all tests pass.
6. Write C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\worker_desktop\handoff.md detailing code changes, build commands, test outputs, and verification.
7. Send a completion message back to orchestrator (parent: 140e8365-9979-4335-b492-a2a7614f2a39).
