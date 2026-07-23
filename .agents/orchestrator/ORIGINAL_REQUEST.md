# Original User Request

## 2026-07-21T21:48:00Z

# PhoneCamRedux Teamwork Fix Pass — Real Z Fold 5 HEVC Stream Corruption

Use `teamwork-preview` as an active engineering swarm. Spawn multiple specialized subagents immediately and keep them working in parallel until the real Samsung Galaxy Z Fold 5 stream is fixed and independently verified.

Working directory:
`C:\Users\alpya\Documents\GitHub\PhoneCamRedux`

Do not rebuild the project from scratch. Audit and repair the current implementation.

## Current real-hardware failure

The Android app streams 4K HEVC from a Samsung Galaxy Z Fold 5 to the Windows receiver using PhoneCam RTP/UDP.

The connection and D3D11VA initialization succeed, but the live stream remains severely corrupted. The terminal repeatedly reports:
- `PPS id out of range`
- `PPS changed between slices`
- `Skipping invalid undecodable NALU`
- `First slice in a frame missing`
- Missing POC references
- RPS construction failures

Observed real-hardware performance:
- Approximately 0.09–3.33 decoded FPS
- Approximately 8.5–14.2% reported loss
- Latency permanently reported as 0 ms
- Virtual camera opens at 1920×1080@60, but merely repeats the few successfully decoded frames

The previous pass fixed only the old clock-epoch latency error. It did not fix the HEVC stream.

Synthetic loopback results are not proof that the Android path works. The synthetic sender feeds known-valid Annex-B HEVC and therefore bypasses Samsung MediaCodec output handling, Android access-unit parsing, Android packetization behavior, phone-side pacing and the real Wi-Fi path.

## Required teamwork structure

Spawn at least these parallel roles:
1. Android Bitstream Forensics Agent
   - Audit MediaCodec output, codec configuration and access-unit construction.
2. RTP Packetization Agent
   - Audit Android RFC 7798 packetization, timestamps, marker bits, fragmentation and retransmission history.
3. Desktop Depacketization Agent
   - Audit access-unit reconstruction, loss handling, NACK timing and corruption propagation.
4. Windows FFmpeg Agent
   - Audit decoder input, parameter-set handling, keyframe gating, decoder recovery and D3D11VA behavior.
5. Network and Pacing Agent
   - Audit real UDP loss, socket buffers, burst sending, sender queues, receiver starvation and Wi-Fi behavior.
6. Verification Agent
   - Build reproducible corpus replay, corruption tests and real-device test scripts.
7. Adversarial Auditor
   - Independently challenge every claimed fix and reject synthetic-only evidence.

The orchestrator must coordinate findings, resolve contradictions and merge only evidence-backed fixes.

## Phase 0 — Preserve and reproduce the failure

Before changing behavior:
1. Run the exact real receiver command:
   `"C:\Users\alpya\Documents\GitHub\PhoneCamRedux\build\windows-receiver\windows\Release\phonecam-receiver.exe" --connect 192.168.1.220 --width 3840 --height 2160 --fps 60`
2. Capture:
   - Full Windows receiver output
   - Android `adb logcat`
   - Negotiated width, height, FPS and bitrate
   - Encoder codec name
   - MediaCodec output format
   - `csd-0`, `csd-1` and `csd-2` presence and sizes
   - Phone sender FPS, encoded Mbps, queue depth and dropped access units
   - RTP packets sent, retransmitted and rejected
   - Receiver UDP datagrams, reordered packets, genuine unrecovered packets and dropped access units
3. Save the baseline evidence under: `artifacts/zfold5-baseline/`
Do not overwrite or reinterpret the original logs.

## Phase 1 — Determine the actual Samsung HEVC format
Audit:
- `android/app/src/main/java/com/phonecam/stream4k/HevcEncoder.kt`
- `RtpHevcPacketizer.kt`
- `UdpStreamSender.kt`
- `Stream4kController.kt`

The current encoder code assumes MediaCodec HEVC output is Annex-B. That assumption must be proven or removed.
Implement robust format detection:
- Detect 3-byte or 4-byte Annex-B start codes.
- Detect 4-byte length-prefixed HEVC access units.
- Parse `csd-0` as either Annex-B or HEVCDecoderConfigurationRecord/hvcC when applicable.
- Convert to one canonical internal access-unit representation exactly once.
- Never treat an entire length-prefixed buffer as one NAL.
- Never prepend stale or duplicated VPS/SPS/PPS blindly.
- Validate each NAL header and declared length before packetization.
- Reject malformed access units with an explicit diagnostic reason.

Add diagnostic dumping:
- Raw MediaCodec output before conversion
- Canonical access unit before packetization
- NAL count and NAL types
- Access-unit byte length
- PTS
- Keyframe flag
- SHA-256 hash

Dump at least the first codec-config unit, first IDR and several inter frames.
The resulting pre-packetization stream must decode successfully with standalone FFmpeg before networking is considered.

## Phase 2 — Fix access-unit corruption propagation
Audit:
- `desktop/core/rtp_hevc.cpp`
- `desktop/core/rtp_hevc.h`
- `desktop/core/phonecam_client.cpp`
- `desktop/core/playout_buffer.cpp`
- `desktop/windows/src/main.cpp`

Known suspicious behavior that must be corrected:
A. Timestamp boundary incorrectly marks damaged frames complete
B. Never decode incomplete access units
C. Add a decoder synchronization gate
D. Preserve access-unit identity

## Phase 3 — Byte-exact sender/receiver comparison
Add a development-only diagnostic mode (`--diagnostic-dir <path>`, `--dump-rtp`, `--dump-access-units`). Compare pre-packetization Android access units vs post-reassembly Windows access units.

## Phase 4 — Fix real UDP loss and pacing
Paced packet transmission, safe configurable RTP payload size (1,200 vs 1,400 bytes), separate loss/reorder/NACK/drop metrics.

## Phase 5 — Fix latency measurement honestly
Clock-offset estimation via RTT ping/pong or relative transit metrics. Eliminate false 0 ms latency reports.

## Phase 6 — Required automated regression tests
Captured Z Fold 5 MediaCodec replay tests, 20 required edge test cases.

## Real-device acceptance criteria
Continuous real Samsung Galaxy Z Fold 5 test over Wi-Fi for at least 60 seconds satisfying all 14 criteria listed.

## Deliverables
All deliverables and `docs/zfold5-root-cause.md` report.
