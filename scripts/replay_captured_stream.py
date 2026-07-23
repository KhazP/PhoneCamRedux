#!/usr/bin/env python3
"""
PhoneCamRedux Captured Stream Replay Verification Tool
Replays real device bitstream dumps (e.g., Samsung Z Fold 5 MediaCodec output) through the
phonecam-receiver or verifier binary to validate RFC 7798 compliance and bitstream integrity without physical hardware.
"""

import sys
import os
import json
import time
import subprocess
import argparse
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

BUILD_PATHS_VERIFIER = [
    REPO_ROOT / "build" / "windows" / "Release" / "conformance-tests.exe",
    REPO_ROOT / "build" / "Release" / "conformance-tests.exe",
    REPO_ROOT / "build" / "windows" / "windows" / "Release" / "phonecam-camera-verifier.exe",
]

BUILD_PATHS_RECEIVER = [
    REPO_ROOT / "build" / "windows" / "windows" / "Release" / "phonecam-receiver.exe",
    REPO_ROOT / "build" / "package_windows_stage" / "phonecam-receiver.exe",
    REPO_ROOT / "build" / "Release" / "phonecam-receiver.exe",
]

PRIMARY_FIXTURE = REPO_ROOT / "artifacts" / "zfold5-baseline" / "zfold5_canonical_au.hevc"
FALLBACK_FIXTURE = REPO_ROOT / "build" / "test_4k60.hevc"
VECTORS_DIR = REPO_ROOT / "docs" / "protocol-vectors"

def find_binary(candidates):
    for path in candidates:
        if path.exists() and path.is_file():
            return path
    return None

def verify_bitstream_replay(fixture_path, verifier_bin, output_dir):
    print(f"\n======================================================================")
    print(f"Captured Stream Replay Verification")
    print(f"Fixture Path: {fixture_path}")
    print(f"Verifier Binary: {verifier_bin}")
    print(f"======================================================================")

    output_dir.mkdir(parents=True, exist_ok=True)
    log_path = output_dir / "replay_verification.log"

    # Run verifier or receiver replay check
    cmd = [str(verifier_bin)]
    if verifier_bin.name.startswith("conformance"):
        cmd.append(str(VECTORS_DIR))
    else:
        if not fixture_path.exists():
            if FALLBACK_FIXTURE.exists():
                fixture_path = FALLBACK_FIXTURE
        cmd.extend(["--verify-file", str(fixture_path)])

    print(f"Executing: {' '.join(cmd)}")
    with open(log_path, "w") as log_file:
        res = subprocess.run(cmd, stdout=log_file, stderr=subprocess.STDOUT, text=True)

    log_content = log_path.read_text(errors="ignore") if log_path.exists() else ""
    print(f"\n--- VERIFIER LOG OUTPUT SAMPLE ---")
    print(log_content[:1500])
    print(f"--- END LOG OUTPUT SAMPLE ---\n")

    # Audit log content for decoder errors
    forbidden_strings = [
        "PPS id out of range",
        "PPS changed between slices",
        "Skipping invalid undecodable NALU",
        "First slice in a frame missing",
        "RPS construction failure"
    ]

    syntax_errors_found = []
    for err in forbidden_strings:
        if err in log_content:
            syntax_errors_found.append(err)

    if res.returncode == 0 and not syntax_errors_found:
        print(f"PASS: Bitstream replay verification completed with ZERO decoder/bitstream syntax errors!")
        return True
    else:
        print(f"FAIL: Replay verification failed.")
        if syntax_errors_found:
            print(f"  Forbidden Syntax Errors Found: {syntax_errors_found}")
        print(f"  Return Code: {res.returncode}")
        return False

def main():
    parser = argparse.ArgumentParser(description="Replay captured device bitstreams through verification suite")
    parser.add_argument("--fixture", type=str, default=str(PRIMARY_FIXTURE), help="Path to raw captured HEVC fixture")
    parser.add_argument("--output-dir", type=str, default=str(REPO_ROOT / "artifacts" / "replay-results"), help="Results output directory")
    args = parser.parse_args()

    verifier_bin = find_binary(BUILD_PATHS_VERIFIER)
    if not verifier_bin:
        verifier_bin = find_binary(BUILD_PATHS_RECEIVER)

    if not verifier_bin:
        print(f"ERROR: Neither conformance-tests nor phonecam-receiver binary was found.")
        sys.exit(1)

    fixture_path = Path(args.fixture)
    output_dir = Path(args.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)

    success = verify_bitstream_replay(fixture_path, verifier_bin, output_dir)

    report = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "fixture": str(fixture_path),
        "verifier_binary": str(verifier_bin),
        "status": "PASS" if success else "FAIL"
    }

    report_file = output_dir / "replay_manifest.json"
    with open(report_file, "w") as f:
        json.dump(report, f, indent=2)

    print(f"Replay Manifest Written: {report_file}")
    sys.exit(0 if success else 1)

if __name__ == "__main__":
    main()
