#!/usr/bin/env bash
# Fetch pinned Espressif ESP32 (ESP-WROOM-32) Wi-Fi, PHY, Coex & RTC prebuilt Xtensa
# static libraries, Mask ROM symbol linker scripts, and headers into third_party/esp32_wifi/.
set -euo pipefail

DEST_DIR="${1:-third_party/esp32_wifi}"
mkdir -p "${DEST_DIR}/lib" "${DEST_DIR}/ld" "${DEST_DIR}/include/local"

echo "=== Fetching ESP32 Wi-Fi, PHY, Coex & RTC Static Libraries into ${DEST_DIR} ==="

# Pinned to exact submodule commits of espressif/esp-idf @ v5.3.2
WIFI_COMMIT="75710820e86e573220002b3aab4f5e43ad10d4ec"
COEX_COMMIT="7953ba459a01d5c08f038cad8eaabb4e37d2505d"
PHY_COMMIT="1f551c5367daa87a29e0c4f724d6cf809a1841ad"
BT_COMMIT="5c4a62c1d4577d1352d28708c790ba2b4f741842"
IDF_TAG="v5.3.2"

WIFI_BASE="https://raw.githubusercontent.com/espressif/esp32-wifi-lib/${WIFI_COMMIT}/esp32"
for lib in libnet80211.a libpp.a libcore.a; do
    echo "  -> ${lib} (${WIFI_COMMIT:0:8})"
    curl -fsSL "${WIFI_BASE}/${lib}" -o "${DEST_DIR}/lib/${lib}"
done

COEX_BASE="https://raw.githubusercontent.com/espressif/esp-coex-lib/${COEX_COMMIT}/esp32"
echo "  -> libcoexist.a (${COEX_COMMIT:0:8})"
curl -fsSL "${COEX_BASE}/libcoexist.a" -o "${DEST_DIR}/lib/libcoexist.a"

PHY_BASE="https://raw.githubusercontent.com/espressif/esp-phy-lib/${PHY_COMMIT}/esp32"
for lib in libphy.a librtc.a; do
    echo "  -> ${lib} (${PHY_COMMIT:0:8})"
    curl -fsSL "${PHY_BASE}/${lib}" -o "${DEST_DIR}/lib/${lib}"
done

BT_BASE="https://raw.githubusercontent.com/espressif/esp32-bt-lib/${BT_COMMIT}/esp32"
echo "  -> libbtdm_app.a (${BT_COMMIT:0:8})"
curl -fsSL "${BT_BASE}/libbtdm_app.a" -o "${DEST_DIR}/lib/libbtdm_app.a"

echo "=== Fetching ESP32 Mask ROM Linker Scripts (${IDF_TAG}) ==="
IDF_ROM_BASE="https://raw.githubusercontent.com/espressif/esp-idf/${IDF_TAG}/components/esp_rom/esp32/ld"
for ld in esp32.rom.ld esp32.rom.api.ld esp32.rom.libgcc.ld; do
    echo "  -> ${ld}"
    curl -fsSL "${IDF_ROM_BASE}/${ld}" -o "${DEST_DIR}/ld/${ld}"
done

echo "=== Fetching ESP-IDF Wi-Fi & PHY Headers (${IDF_TAG}) ==="
IDF_WIFI_INC="https://raw.githubusercontent.com/espressif/esp-idf/${IDF_TAG}/components/esp_wifi/include"
IDF_PHY_BASE="https://raw.githubusercontent.com/espressif/esp-idf/${IDF_TAG}/components/esp_phy"
curl -fsSL "${IDF_WIFI_INC}/esp_private/wifi_os_adapter.h" -o "${DEST_DIR}/include/wifi_os_adapter.h"
curl -fsSL "${IDF_WIFI_INC}/esp_wifi.h" -o "${DEST_DIR}/include/esp_wifi.h"
curl -fsSL "${IDF_WIFI_INC}/esp_wifi_types.h" -o "${DEST_DIR}/include/esp_wifi_types.h"
curl -fsSL "${IDF_WIFI_INC}/local/esp_wifi_types_native.h" -o "${DEST_DIR}/include/local/esp_wifi_types_native.h"
curl -fsSL "${IDF_WIFI_INC}/esp_wifi_crypto_types.h" -o "${DEST_DIR}/include/esp_wifi_crypto_types.h"
curl -fsSL "${IDF_WIFI_INC}/esp_wifi_types_generic.h" -o "${DEST_DIR}/include/esp_wifi_types_generic.h"
curl -fsSL "${IDF_PHY_BASE}/include/esp_phy_init.h" -o "${DEST_DIR}/include/esp_phy_init.h"
curl -fsSL "${IDF_PHY_BASE}/include/esp_private/phy.h" -o "${DEST_DIR}/include/phy.h"
curl -fsSL "${IDF_PHY_BASE}/esp32/include/phy_init_data.h" -o "${DEST_DIR}/include/phy_init_data.h"
curl -fsSL "${IDF_PHY_BASE}/esp32/phy_init_data.c" -o "${DEST_DIR}/include/phy_init_data.c"

echo "=== Done! Downloaded ESP32 Wi-Fi blobs & ROM scripts to ${DEST_DIR} ==="
ls -lh "${DEST_DIR}/lib" "${DEST_DIR}/ld"
