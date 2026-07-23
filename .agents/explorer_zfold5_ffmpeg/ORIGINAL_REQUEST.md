## 2026-07-21T18:50:30Z
Audit decoder input, parameter-set handling, keyframe gating, decoder recovery, and D3D11VA behavior in desktop/windows/src/main.cpp and desktop/core/.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_zfold5_ffmpeg.
Objective:
Determine why FFmpeg & D3D11VA produce repeated errors:
- PPS id out of range
- PPS changed between slices
- Skipping invalid undecodable NALU
- First slice in a frame missing
- Missing POC references, RPS construction failures
Key Audit Tasks:
1. Examine FFmpeg decoder context initialization (AVCodecContext, AVCodecParserContext, extradata vs in-band NALUs).
2. Audit Annex-B start code requirement (0x00000001) for FFmpeg parser/decoder input. Are start codes preserved or stripped during depacketization?
3. Check parameter-set (VPS/SPS/PPS) handling in FFmpeg: does FFmpeg receive valid VPS/SPS/PPS before slice NALUs?
4. Audit keyframe gating & flush: does the receiver flush AVCodecContext or request PLI when decoding fails?
5. Audit D3D11VA hardware acceleration decoder behavior under corrupted input.
Write your analysis to analysis.md in your working directory and deliver handoff.md. Send a message to parent when done.
