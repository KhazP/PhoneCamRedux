# BRIEFING — 2026-07-22T20:38:49+03:00

## Mission
Lead the PhoneCamRedux Continuous Research and Fix Program: achieve a stable wireless-first production baseline (1080p60 baseline, 4K30 tier, and documented 4K60 ceiling) across Android/iOS senders and Windows/macOS receivers with native virtual camera integration.

## 🔒 My Identity
- Archetype: Project Orchestrator
- Roles: orchestrator, user_liaison, human_reporter, successor
- Working directory: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\orchestrator
- Original parent: parent
- Original parent conversation ID: 7420ee48-7c7a-4a93-9c87-f54eff2681d1

## 🔒 My Workflow
- **Pattern**: Project Pattern (PhoneCamRedux Continuous Research and Fix Program)
- **Scope document**: C:\Users\alpya\Documents\GitHub\PhoneCamRedux\.agents\orchestrator\PROJECT.md
1. **Decompose**:
   - Milestone 1: 1080p60 Stable Wireless Baseline (57+ FPS for 60s, 0 HEVC corruption warnings, bounded latency, continuous preview, working vcam in external app)
   - Milestone 2: 4K30 Stable Wireless Tier (28.5+ FPS for 60s, 0 corruption warnings, stable preview, non-regressed vcam)
   - Milestone 3: 4K60 Exploration & Ceiling Documentation (honest measurement of limits, thermal behavior, bitrate, packet recovery, fallback in docs/verification-4k60.md)
2. **Dispatch & Execute**:
   - Mandatory 10 parallel subagents (Transport Architecture, Android Sender, iPhone Sender, Shared Core Protocol, Windows Receiver, macOS Receiver, Windows Virtual Camera, macOS Virtual Camera, Benchmark & Tooling, Adversarial Auditor)
3. **On failure** (in order): Retry → Replace → Skip → Redistribute → Redesign → Escalate.
4. **Succession**: Threshold 16 subagent spawns. Write handoff.md, cancel crons, spawn successor.
- **Work items**:
  1. Initialize orchestrator state and open-questions.md [in-progress]
  2. Spawn 10 parallel subagents [pending]
  3. Execute Research-Isolate-Fix-Build-Benchmark-Audit iterations [pending]
  4. Verify 1080p60 Baseline [pending]
  5. Verify 4K30 Tier [pending]
  6. Document 4K60 Ceiling & User Actions [pending]
- **Current phase**: Phase 1 — Orchestrator State Initialization & Swarm Dispatch
- **Current focus**: Initialize metadata, create initial docs, and launch 10 mandatory subagents.

## 🔒 Key Constraints
- NEVER write, modify, or create source code files directly.
- NEVER run build/test commands directly — require workers to do so.
- Delegate all work to subagents via `invoke_subagent`.
- File editing tools permitted ONLY for metadata/state files (.md) in `.agents/` folder.
- Wireless first: primary product path is Wi-Fi; cable is fallback only.
- Freshness over stale smoothness: prefer dropping old frames over lag.
- Platform-native virtual cameras: IMFVirtualCamera on Windows, CoreMediaIO on macOS.
- Audit Enforcement: Forensic Auditor reports INTEGRITY VIOLATION means BINARY VETO — milestone fails unconditionally.
- Honesty rules: zero unverified numbers, 0 decode warnings required, real consumer app verification required.

## Current Parent
- Conversation ID: 7420ee48-7c7a-4a93-9c87-f54eff2681d1
- Updated: 2026-07-22T20:38:49+03:00

## Key Decisions Made
- Established 10 mandatory parallel subagent roles per user request.
- Assigned transport trade study ownership to Transport Architecture Agent (`docs/adr/transport-options.md`).
- Assigned initial open questions documentation (`docs/open-questions.md`) to Benchmark and Tooling Agent.

## Team Roster
| Agent | Type | Work Item | Status | Conv ID |
|-------|------|-----------|--------|---------|
| worker_transport_arch | teamwork_preview_worker | Transport architecture trade study & ADR (`docs/adr/transport-options.md`) | completed | 6712b655-6052-40f8-be78-00c21d64cff6 |
| worker_android_sender | teamwork_preview_worker | Android sender (Camera2, MediaCodec, ImageReader, pacing, telemetry) | completed | bc6f3af3-803d-4164-a9dc-df876975463a |
| worker_iphone_sender | teamwork_preview_worker | iPhone sender (AVFoundation, VideoToolbox, Wi-Fi, telemetry) | completed | c55faa06-3b4a-4421-8fa9-a5471bb5a9d3 |
| worker_shared_protocol | teamwork_preview_worker | Shared core protocol (RFC 7798, NACK/PLI, vectors, replay) | completed | 261f95a3-99d5-4e3e-ae87-3bfaf3e7938a |
| worker_windows_receiver | teamwork_preview_worker | Windows receiver (ingest, FFmpeg/D3D11VA, preview, latency) | completed | 65986fd8-a41d-4950-b051-7498f6bf22ea |
| worker_macos_receiver | teamwork_preview_worker | macOS receiver (ingest, VideoToolbox, preview, latency) | completed | d2e5d469-211e-47a4-847e-caa1cf79f19a |
| worker_windows_vcam | teamwork_preview_worker | Windows virtual camera (Frame Server, IMFVirtualCamera, consumer test) | completed | cfc24e5c-d583-4528-ad3a-5c6639fe7c80 |
| worker_macos_vcam | teamwork_preview_worker | macOS virtual camera (CoreMediaIO extension, IPC, consumer test) | completed | 21fd73b7-0706-4509-8a90-bb1d6635b1ef |
| worker_benchmark_tooling | teamwork_preview_worker | Benchmark, soak harness, glass-to-glass, `docs/open-questions.md` | completed | 83a5539f-0d4e-4c80-a3fc-c1535c9b5b2a |
| auditor_adversarial | teamwork_preview_auditor | Forensic auditor (adversarial challenge & integrity verification) | completed (CLEAN) | b8f49733-0af4-49fb-af13-b494b661c231 |

## Succession Status
- Succession required: no
- Spawn count: 10 / 16
- Project Status: COMPLETED (CLEAN AUDIT VERDICT)
- Pending subagents: none

## Active Timers
- Heartbeat cron: 7420ee48-7c7a-4a93-9c87-f54eff2681d1/task-53

## Artifact Index
- `.agents/orchestrator/ORIGINAL_REQUEST.md` — Verbatim user prompt & requirements
- `.agents/orchestrator/PROJECT.md` — Global architecture, milestone tracker & interface contract
- `.agents/orchestrator/plan.md` — Detailed research, implementation, and audit plan
- `.agents/orchestrator/progress.md` — Iteration tracker and liveness heartbeat
- `.agents/orchestrator/context.md` — Context summary & open research questions reference
