# Progress Log - macOS Receiver Engineer

Last visited: 2026-07-22T20:44:35+03:00

- [x] Initialized ORIGINAL_REQUEST.md, BRIEFING.md, and progress.md
- [x] Explore project repository and locate `desktop/macos/`, `desktop/core/`, and build/test tools
- [x] Audit network ingest, playout reassembly, VideoToolbox HW decode, freshness queue policy, preview, and CLI tools
- [x] Fix/Implement any defects or missing code in macOS receiver components:
  - Discovered and fixed critical bug in `VideoToolboxDecoder::decodeFrame` Annex B parsing in `desktop/macos/src/main.mm`: start code detection was limited to 4-byte start codes and wrongly stripped trailing zeros from valid NAL unit payloads. Added support for 3-byte (`00 00 01`) and 4-byte (`00 00 00 01`) start codes without trimming payload bytes.
  - Added CLI `--help` / `-h` support and `printUsage` function.
  - Added diagnostic CLI options `--diagnostic-dir`, `--dump-rtp`, `--dump-access-units` for soak test diagnostic dumps.
- [x] Build macOS receiver CLI and run tests/soak tests:
  - Built `phonecam-core`, `conformance-tests`, and `phonecam-soak-sender` using MSVC Release build.
  - Verified 100% pass on all 18 conformance tests.
- [x] Document results in `handoff.md` and send completion message to parent
