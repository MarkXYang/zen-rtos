#!/usr/bin/env bash
# Fetch pinned Espressif ESP8266 (ESP-01S) Wi-Fi, PHY, RTC, CLK & HAL prebuilt
# Xtensa LX106 Call0 static libraries, Mask ROM linker scripts, and headers
# from espressif/ESP8266_RTOS_SDK into third_party/esp8266_wifi/.
set -euo pipefail

DEST_DIR="${1:-third_party/esp8266_wifi}"
mkdir -p "${DEST_DIR}/lib" "${DEST_DIR}/ld" "${DEST_DIR}/include/esp_private" "${DEST_DIR}/include/esp8266"

SDK_REF="v3.4"
SDK_BASE="https://raw.githubusercontent.com/espressif/ESP8266_RTOS_SDK/${SDK_REF}/components/esp8266"
NONOS_LD="https://raw.githubusercontent.com/espressif/ESP8266_NONOS_SDK/master/ld/eagle.rom.addr.v6.ld"

echo "=== Fetching ESP8266 Wi-Fi, PHY, RTC, CLK & HAL Static Libraries (${SDK_REF}) ==="
for lib in libnet80211.a libpp.a libcore.a libphy.a librtc.a libclk.a libhal.a; do
    echo "  -> ${lib}"
    curl -fsSL "${SDK_BASE}/lib/${lib}" -o "${DEST_DIR}/lib/${lib}"
done

echo "=== Fetching ESP8266 Mask ROM Linker Scripts ==="
curl -fsSL "${SDK_BASE}/ld/esp8266.rom.ld" -o "${DEST_DIR}/ld/esp8266.rom.ld"
curl -fsSL "${NONOS_LD}" -o "${DEST_DIR}/ld/eagle.rom.addr.v6.ld"

echo "=== Fetching ESP8266 Wi-Fi & PHY Headers (${SDK_REF}) ==="
for hdr in esp_wifi.h esp_wifi_types.h esp_wifi_osi.h esp_wifi_crypto_types.h esp_phy_init.h esp_aio.h esp_interface.h esp_system.h esp_attr.h; do
    curl -fsSL "${SDK_BASE}/include/${hdr}" -o "${DEST_DIR}/include/${hdr}"
done
for hdr in wifi.h phy_init_data.h esp_system_internal.h; do
    curl -fsSL "${SDK_BASE}/include/esp_private/${hdr}" -o "${DEST_DIR}/include/esp_private/${hdr}"
done
curl -fsSL "${SDK_BASE}/source/phy.h" -o "${DEST_DIR}/include/phy.h"

echo "=== Done! Downloaded ESP8266 Wi-Fi blobs & ROM scripts to ${DEST_DIR} ==="
ls -lh "${DEST_DIR}/lib" "${DEST_DIR}/ld"
