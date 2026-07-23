# Original User Request

## 2026-07-21T15:37:40Z

# Teamwork Prompt — Continuous Improvement Loop for PhoneCamRedux 4K60

Operate as a standing engineering team on PhoneCamRedux. Do not treat this as a single task: run repeated improvement rounds — audit → research → implement → adversarially verify → document → next round — until every remaining item is blocked on physical hardware or the user. Spawn as many parallel subagents per round as the work supports.

Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux
Integrity mode: development

## Ground truth (do NOT re-derive from scratch; verify by spot-check only)

- `docs/protocol-4k60.md` is the wire-protocol contract. `docs/protocol-vectors/` are the conformance fixtures. Any protocol change MUST update the spec + vectors + all four platform implementations in the same round, or not happen at all.
- Android sender (`com.phonecam.stream4k`): complete — Camera2/MediaCodec HEVC, RTP packetizer with NACK retransmit history, UDP + TCP (`TcpStreamSender` for USB `adb forward` cable fallback), UI wiring in RtspMainActivity. 49 unit tests pass.
- iOS sender (`ios/PhoneCamSend`): builds for simulator + device (unsigned), 15 tests pass. Never run on real hardware.
- Shared C++ core (`desktop/core`): jitter buffer, NACK generator, PLI, control protocol, stats. Conformance tests pass.
- macOS receiver: headless CLI + soak verified. CMIO virtual-camera extension target builds but is unsigned/unvalidated.
- Windows receiver: D3D11VA hardware decode + GPU NV12→BGRA + zero-copy preview + softcam readback with `--softcam-scale`. Soak measured: 59.81 fps at 4K60 clean AND with 2% injected loss (software baseline was 18.94 fps). `--connect`/`--rtsp` CLI split done.
- `docs/verification-4k60.md` holds all measured numbers. §2 of its history once contained fabricated instructions — treat every existing claim in docs as unverified until traced to a command that actually exists and was actually run.

## The loop (repeat until only user-blocked work remains)

Each round:
1. **Audit** (parallel readers): re-verify one prior claim per round by re-running its command; scan for drift between spec, docs, and code; scan the round's new code for races/leaks/UB (the TexturePool race and NV12 plane-copy bug are the class of defect to hunt).
2. **Research** (parallel web researchers, when a backlog item needs it): consult RFCs, WebRTC congestion-control literature (GCC/transport-wide CC), NVDEC/VideoToolbox/MediaCodec docs, and how Camo/DroidCam/Elgato solve the same problem. Cite sources in a short `docs/research/` note; never implement from guesswork when a primary source exists.
3. **Implement** the highest-priority backlog items in parallel, one owner-agent per item, protocol-first.
4. **Adversarial verify**: a separate auditor agent per shipped item whose explicit job is to DISPROVE the implementer's claim — re-run the commands, check the binary actually has the flags the docs cite, check numbers are printed by real code paths. An item is not done until its auditor fails to break it.
5. **Document**: measured numbers only, with the exact command, into `docs/verification-4k60.md`. Anything needing physical hardware, signing identity, or user judgment goes into `docs/user-actions.md` as a numbered, copy-pasteable checklist — then the loop moves on instead of blocking.
6. Commit locally per completed round with a descriptive message. NEVER push, reset, rebase, or touch history. Never modify `legacy/`, `PhoneCamRetry-original-repo-old/`, `dist/`, or UnityCapture licensing.

## Backlog (work top-down; re-prioritize each round if audit finds something worse)

### P0 — survive real WiFi (the product claim is wireless 4K60, and only localhost is proven)
- **Adaptive bitrate controller**: sender-side congestion response driven by receiver feedback (loss %, jitter, NACK rate). Step the ladder 4K60 → 4K30 → 1080p60 → 1080p30 down AND back up. Spec the feedback message in protocol-4k60.md first. Research GCC-style delay-based signals before designing.
- **Hostile-network soak**: extend the soak sender/netem-style injection to jitter (±30 ms), reordering, burst loss (200 ms outages), and bandwidth caps — not just uniform 2% loss. Measure recovery time to clean video after each impairment. This is the round most likely to expose real bugs; expect to fix, not just measure.
- **Reconnection**: phone or receiver restart mid-stream must recover automatically within 3 s without user action, on both UDP and TCP paths. Test it in the soak harness.
- **End-to-end latency instrumentation**: embed capture timestamps, print capture→render latency percentiles (p50/p95) in receiver stats. Latency is the metric webcam users feel most; it is currently unmeasured.

### P1 — the paths a real user actually touches
- **Windows virtual camera end-to-end**: verify the softcam output is consumable (correct format negotiation, no stride bugs) by an automated DirectShow consumer test; write a user checklist for OBS/Zoom/Teams in `docs/user-actions.md`.
- **macOS CMIO extension**: complete everything short of signing; produce exact signing + install steps for the user.
- **Cable fallback UX**: receiver auto-detects an adb-forwarded TCP endpoint and prefers it when present; Android UI shows "USB" vs "WiFi" state. Verify with a localhost TCP soak.
- **Discovery/pairing**: beacon-based auto-connect so neither side types an IP; handle two phones on one network (pick-list, not corruption).
- **UI parity**: iOS gets the same minimal UI Android has (mode, ladder, status, live fps/Mbps). Desktop receivers get a one-line status output a tray app could consume later.

### P2 — polish and headroom
- Phone-side thermal/battery guardrails: react to thermal throttling callbacks by stepping the ladder down before the OS kills the encoder.
- Encoder tuning research + A/B in soak: GOP length, slices, bitrate mode (CBR vs VBR), B-frames off, low-latency flags per vendor.
- Evaluate FEC (flexfec/raptor-style) as a complement to NACK for high-RTT links; research note first, implement only if the soak shows NACK-only failing.
- Windows/macOS packaging scripts (unsigned) + a README quickstart a non-developer friend can follow.

## Honesty rules (non-negotiable)
- NEVER write a number that was not printed by a command you ran this round. Label every figure with its command and environment.
- If a documented procedure cannot be executed (missing flag, missing tool), that is a P0 bug in the docs — fix the docs or the binary, do not paraphrase around it.
- If a round produces no verifiable improvement, say so and pick a different backlog item; do not pad the report.

## Stop condition
Go idle only when every remaining backlog item is listed in `docs/user-actions.md` with copy-pasteable steps, and the final report states: what was measured this session, what changed, and the single highest-value thing the user should physically test next.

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

## 2026-07-22T17:38:13Z

# PhoneCamRedux Continuous Research and Fix Program

Use `teamwork-preview` as an always-on engineering swarm. Spawn specialized subagents immediately, keep them active in parallel, and continue iterating until the app reaches a stable wireless-first production baseline with documented ceilings for higher modes.

Working directory:
c:\Users\alpya\Documents\GitHub\PhoneCamRedux

Integrity mode: development

Do not rebuild the app from scratch.
Audit, improve, benchmark, and harden the current implementation.

## Product priorities

The product is:
- wireless first;
- Android + iPhone senders;
- Windows + Mac receivers;
- native virtual camera output on Windows and macOS;
- cable only as fallback, not the primary mode.

Do not optimize the product around USB first.
Do not treat OBS, UnityCapture, PyVirtualCam, or the old Python implementation as the production architecture.
They may be used only as references, diagnostics, or migration aids.

## Current reality

The real Windows receiver still shows live HEVC corruption on phone input:
- PPS id out of range
- invalid/undecodable NAL units
- missing first slices
- missing references
- RPS failures
- low real decoded FPS
- broken latency telemetry

Synthetic soak results do not override failing real-device runs.

Treat the current project as:
- meaningful progress exists;
- protocol and virtual-camera work exists;
- real wireless production quality is not yet achieved.

## Operating model

Run in a repeated loop:

1. research
2. isolate one bottleneck or risk
3. implement the smallest verifiable fix
4. build and run tests
5. capture artifacts
6. adversarially audit the claim
7. update docs and backlog
8. immediately continue to the next highest-value item

Do not go idle after one pass.
Do not stop at “build succeeds”.
Do not stop at synthetic-only evidence.

## Mandatory parallel roles

Spawn at least these subagents:

### Transport architecture agent
Research and compare:
- custom HEVC/RTP/UDP
- SRT
- WebRTC
- MJPEG/TCP reference mode
for wireless-first phone-to-PC camera streaming.
Produce and maintain: `docs/adr/transport-options.md`

### Android sender agent
Own:
- Camera2 capability probing
- FPS negotiation
- ImageReader semantics
- MediaCodec HEVC/H.264
- MJPEG reference mode
- UDP/TCP transport
- sender pacing
- sender telemetry

### iPhone sender agent
Own:
- AVFoundation capture
- VideoToolbox HEVC/H.264
- MJPEG reference mode
- Wi-Fi transport
- cable fallback feasibility using usbmuxd/libimobiledevice only if requested
- sender telemetry

### Shared core protocol agent
Own:
- protocol contract
- message framing
- RFC 7798 correctness
- packetization/depacketization
- NACK/PLI/keyframe recovery
- timestamping
- test vectors
- replay tools
- conformance suite

### Windows receiver agent
Own:
- network ingest
- reassembly
- access-unit validation
- FFmpeg/D3D11VA decode
- queue policy
- preview
- telemetry
- CLI verification tools

### macOS receiver agent
Own:
- network ingest
- reassembly
- VideoToolbox decode
- preview
- telemetry
- CLI verification tools

### Windows virtual camera agent
Own:
- Windows virtual camera architecture
- Frame Server compatibility
- IMFVirtualCamera / SimpleMediaSource trade study
- external enumeration and activation
- consumer app verification

### macOS virtual camera agent
Own:
- CoreMediaIO camera extension
- system extension packaging and approval flow
- host-extension IPC
- consumer app verification

### Benchmark and tooling agent
Own:
- synthetic soak sender
- captured-stream replay
- glass-to-glass measurement method
- impairment testing
- artifact manifests
- reproducible scripts

### Adversarial auditor
Challenge every “fixed” claim.
Reject:
- synthetic-only proof
- impossible commands
- unsupported performance claims
- screenshots without raw logs
- docs that do not match the actual CLI

## Research questions that must stay open until answered

Maintain `docs/open-questions.md`:
- Should the default wireless mode remain custom HEVC/RTP or move to WebRTC?
- Is SRT a better “pro Wi-Fi” path than hand-rolled UDP recovery?
- What is the measured 4K60 ceiling per device and network?
- Is 1080p60 the current real product baseline?
- Does Windows require a driver-backed custom media source for reliable camera publication in this project?
- What is the simplest robust iPhone cable fallback worth supporting?
- Which queue policy gives the best freshness/latency tradeoff in real use?

## Non-negotiable engineering rules

### Truthfulness
Never report:
- performance numbers you did not measure;
- “0 decode errors” when FFmpeg warnings exist;
- “4K60 works” when unique captured or decoded FPS is below 57 for 60 continuous seconds;
- a virtual camera as working until an external consumer app opens it and receives changing frames.

### Wireless-first
Keep Wi-Fi the primary product path. Cable fallback is secondary.

### Freshness over stale smoothness
For live camera use, prefer dropping old frames over building lag. Bound every queue. Track drops by stage and reason.

### Platform-native camera outputs
Windows: prefer Microsoft-native camera publication architecture (IMFVirtualCamera / Frame Server).
macOS: use CoreMediaIO Camera Extension.

### Preserve diagnostics
Every failure must leave artifacts in `artifacts/`. Do not suppress warnings to make logs look clean.

## Acceptance ladder

### 1080p60 Stable Wireless Baseline
- [ ] At least 57 unique captured FPS and 57 unique decoded FPS for 60 continuous seconds on real hardware.
- [ ] Zero HEVC parser or decoder corruption warnings.
- [ ] Latency is bounded and credible; queues do not accumulate stale frames.
- [ ] Visual preview is continuous.
- [ ] Virtual camera receives changing frames in external consumer applications.

### 4K30 Stable Wireless Tier
- [ ] At least 28.5 unique captured and decoded FPS for 60 continuous seconds on real hardware.
- [ ] Zero corruption warnings.
- [ ] Credible latency and stable preview.
- [ ] Virtual camera path does not regress under 4K load.

### 4K60 Exploration & Ceiling Documentation
- [ ] Honest measurement of 4K60 limits on real hardware/network.
- [ ] Document limiting stage, thermal behavior, bitrate, packet recovery behavior, and user-facing fallback in `docs/verification-4k60.md`.

