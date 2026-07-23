## 2026-07-21T18:50:30Z
Audit access-unit reconstruction and playout buffer in desktop/core/rtp_hevc.cpp, rtp_hevc.h, phonecam_client.cpp, playout_buffer.cpp, and desktop/windows/src/main.cpp.
Your Working Directory is C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\explorer_zfold5_depacketizer.
Objective:
Identify root causes of HEVC access-unit corruption propagation in the C++ receiver engine.
Key Audit Tasks:
1. Timestamp boundary bug: check if timestamp changes incorrectly mark damaged or incomplete frames as complete.
2. Incomplete AU decoding: verify if playout_buffer or rtp_hevc passes incomplete/damaged access units to the decoder when packets are lost.
3. Decoder synchronization gate: check if there is a gate requiring a clean keyframe (IDR/CRA/BLA with valid VPS/SPS/PPS) after packet loss before passing frames to decoder.
4. Access-unit identity preservation: ensure sequence numbers and frame boundaries are preserved without mixing NALUs from different frames.
5. NACK generator timing and playout jitter buffer recovery.
Write your analysis to analysis.md in your working directory and deliver handoff.md. Send a message to parent when done.
