#!/usr/bin/env bash
# Fetch standalone Espressif xtensa-esp-elf GCC 13.2.0 bare-metal toolchain
# for ESP-WROOM-32 (ESP32 Xtensa LX6) into third_party/xtensa-esp-elf/.
set -euo pipefail

DEST_DIR="${1:-third_party/xtensa-esp-elf}"
RELEASE="esp-13.2.0_20240530"
TARBALL="xtensa-esp-elf-13.2.0_20240530-x86_64-linux-gnu.tar.xz"
URL="https://github.com/espressif/crosstool-NG/releases/download/${RELEASE}/${TARBALL}"

if [ -x "${DEST_DIR}/bin/xtensa-esp32-elf-gcc" ]; then
    echo "=== xtensa-esp32-elf-gcc already present in ${DEST_DIR}/bin ==="
    "${DEST_DIR}/bin/xtensa-esp32-elf-gcc" --version | head -n 1
    exit 0
fi

mkdir -p "$(dirname "${DEST_DIR}")"
TMP_TAR="$(mktemp /tmp/xtensa-esp-elf.XXXXXX.tar.xz)"
trap 'rm -f "${TMP_TAR}"' EXIT

echo "=== Downloading Espressif ${TARBALL} ==="
curl -fL --progress-bar "${URL}" -o "${TMP_TAR}"

echo "=== Extracting toolchain into ${DEST_DIR} ==="
rm -rf "${DEST_DIR}"
mkdir -p "${DEST_DIR}"
tar -xf "${TMP_TAR}" -C "${DEST_DIR}" --strip-components=1

echo "=== Done! Installed Xtensa ESP32 GCC toolchain ==="
"${DEST_DIR}/bin/xtensa-esp32-elf-gcc" --version | head -n 1
