# Orchestrator Context & Open Questions Summary

## Project Overview
PhoneCamRedux Continuous Research and Fix Program aims to achieve a production-ready, wireless-first phone camera streaming experience for Android & iPhone senders targeting Windows & macOS receivers with platform-native virtual camera integration.

## Key Open Research Questions (to be maintained in `docs/open-questions.md`)
1. **Transport Evolution**: Should the default wireless mode remain custom HEVC/RTP or move to WebRTC?
2. **SRT Evaluation**: Is SRT a better "pro Wi-Fi" path than hand-rolled UDP recovery?
3. **4K60 Capacity**: What is the measured 4K60 ceiling per device and network?
4. **Product Baseline**: Is 1080p60 the current real product baseline?
5. **Windows VCam**: Does Windows require a driver-backed custom media source for reliable camera publication in this project?
6. **iPhone Cable Fallback**: What is the simplest robust iPhone cable fallback worth supporting?
7. **Queue Policy**: Which queue policy gives the best freshness/latency tradeoff in real use?

## Priority Directives
- Wireless-first: Wi-Fi stream is primary. Cable is fallback only.
- Freshness over smooth lag: Bound queues, drop old frames, maintain ultra-low latency.
- Platform-native virtual camera: IMFVirtualCamera on Windows, CoreMediaIO Extension on macOS.
- Strict Honesty & Forensic Audit: No unverified metrics or hardcoded outputs.
