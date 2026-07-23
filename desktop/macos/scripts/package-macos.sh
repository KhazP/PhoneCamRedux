#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/../../.." && pwd)"

echo "Configuring CMake Release build for macOS..."
cmake -B "${ROOT_DIR}/desktop/build" -S "${ROOT_DIR}/desktop" -DPHONECAM_TARGET=macos

echo "Building macOS release targets..."
cmake --build "${ROOT_DIR}/desktop/build" --config Release

STAGE_DIR="${ROOT_DIR}/desktop/build/package_macos_stage"
rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}"

if [[ -f "${ROOT_DIR}/desktop/build/macos/Release/phonecam-receiver" ]]; then
    cp "${ROOT_DIR}/desktop/build/macos/Release/phonecam-receiver" "${STAGE_DIR}/"
elif [[ -f "${ROOT_DIR}/desktop/build/macos/phonecam-receiver" ]]; then
    cp "${ROOT_DIR}/desktop/build/macos/phonecam-receiver" "${STAGE_DIR}/"
fi

if [[ -d "${ROOT_DIR}/desktop/build/macos/Release/PhoneCamCMIO.systemextension" ]]; then
    cp -R "${ROOT_DIR}/desktop/build/macos/Release/PhoneCamCMIO.systemextension" "${STAGE_DIR}/"
elif [[ -d "${ROOT_DIR}/desktop/build/macos/PhoneCamCMIO.systemextension" ]]; then
    cp -R "${ROOT_DIR}/desktop/build/macos/PhoneCamCMIO.systemextension" "${STAGE_DIR}/"
fi

if [[ -f "${ROOT_DIR}/desktop/macos/PhoneCamCMIO.entitlements" ]]; then
    cp "${ROOT_DIR}/desktop/macos/PhoneCamCMIO.entitlements" "${STAGE_DIR}/"
    cp "${ROOT_DIR}/desktop/macos/PhoneCamReceiver.entitlements" "${STAGE_DIR}/"
fi

cp "${ROOT_DIR}/README.md" "${STAGE_DIR}/"
cp "${ROOT_DIR}/LICENSE" "${STAGE_DIR}/"
if [[ -f "${ROOT_DIR}/docs/user-actions.md" ]]; then
    cp "${ROOT_DIR}/docs/user-actions.md" "${STAGE_DIR}/"
fi

TAR_PATH="${ROOT_DIR}/phonecam-macos-universal.tar.gz"
rm -f "${TAR_PATH}"

echo "Creating tarball ${TAR_PATH}..."
tar -czf "${TAR_PATH}" -C "${STAGE_DIR}" .

echo "macOS packaging complete: ${TAR_PATH}"
