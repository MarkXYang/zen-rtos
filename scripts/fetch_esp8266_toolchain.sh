#!/usr/bin/env bash
# Fetch standalone Espressif xtensa-lx106-elf GCC 8.4.0 bare-metal toolchain
# for ESP8266 / ESP-01S (Xtensa LX106, Call0 ABI) into third_party/xtensa-lx106-elf/.
set -euo pipefail

DEST_DIR="${1:-third_party/xtensa-lx106-elf}"
TARBALL="xtensa-lx106-elf-gcc8_4_0-esp-2020r3-linux-amd64.tar.gz"
URL="https://dl.espressif.com/dl/${TARBALL}"

if [ -x "${DEST_DIR}/bin/xtensa-lx106-elf-gcc" ]; then
    echo "=== xtensa-lx106-elf-gcc already present in ${DEST_DIR}/bin ==="
    "${DEST_DIR}/bin/xtensa-lx106-elf-gcc" --version | head -n 1
    exit 0
fi

mkdir -p "$(dirname "${DEST_DIR}")"
TMP_TAR="$(mktemp /tmp/xtensa-lx106-elf.XXXXXX.tar.gz)"
trap 'rm -f "${TMP_TAR}"' EXIT

echo "=== Downloading Espressif ${TARBALL} ==="
curl -fL --progress-bar "${URL}" -o "${TMP_TAR}"

echo "=== Extracting toolchain into ${DEST_DIR} ==="
rm -rf "${DEST_DIR}"
mkdir -p "${DEST_DIR}"
tar -xzf "${TMP_TAR}" -C "${DEST_DIR}" --strip-components=1

echo "=== Done! Installed Xtensa LX106 (ESP8266) GCC toolchain ==="
"${DEST_DIR}/bin/xtensa-lx106-elf-gcc" --version | head -n 1
