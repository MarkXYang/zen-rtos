# ZenRTOS Makefile
# Targets: STM32L476RG (ARM Cortex-M4F), ESP32-C6-Pico (RISC-V RV32IMAC),
#          ESP-WROOM-32 (Xtensa LX6), ESP8266 ESP-01S (Xtensa LX106),
#          NXP i.MX RT1021 (ARM Cortex-M7) & Linux Host Test Suite

ZC            ?= /home/mark/code/Zen-C/zc
CLANG         ?= clang
LLVM_OBJCOPY  ?= llvm-objcopy

CC_HOST       ?= gcc
CFLAGS_HOST   ?= -Wall -Wextra -O2 -Ikernel/include -Ibsp/esp32c6 -Inet/include -Ible/include -Istorage/include -Iota/include -Iieee802154/include -DRTOS_HOST_TEST \
                 -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                 -DZC_FUNC= -DZC_GLOBAL=

# ARM Target Flags (Clang bare-metal)
TARGET_TRIPLE ?= arm-none-eabi
CPU           ?= cortex-m4
CFLAGS_ARM    ?= --target=$(TARGET_TRIPLE) -mcpu=$(CPU) -mthumb \
                 -mfloat-abi=soft -O2 -Wall -Wextra -ffreestanding \
                 -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                 -Wno-parentheses-equality \
                 -DZC_FUNC= -DZC_GLOBAL= \
                 -Ikernel/include -Ibsp/stm32l476 -Iarch/arm/cortex-m4 \
                 -fdata-sections -ffunction-sections

LDFLAGS_ARM   ?= --target=$(TARGET_TRIPLE) -mcpu=$(CPU) -mthumb \
                 -nostdlib -fuse-ld=lld \
                 -Wl,-T,bsp/stm32l476/link.ld \
                 -Wl,--gc-sections

# ESP32-C6-Pico Target Flags (Clang bare-metal RISC-V RV32IMAC)
CFLAGS_ESP32C6  ?= --target=riscv32-unknown-elf -march=rv32imac_zicsr_zifencei -mabi=ilp32 \
                   -mcmodel=medany -O2 -Wall -Wextra -ffreestanding \
                   -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                   -Wno-parentheses-equality \
                   -DRTOS_ARCH_RISCV -DZC_FUNC= -DZC_GLOBAL= \
                   -Ikernel/include -Ibsp/esp32c6 -Iarch/riscv/rv32 \
                   -fdata-sections -ffunction-sections

LDFLAGS_ESP32C6 ?= --target=riscv32-unknown-elf -march=rv32imac_zicsr_zifencei -mabi=ilp32 \
                   -nostdlib -fuse-ld=lld \
                   -Wl,-T,bsp/esp32c6/link.ld \
                   -Wl,--gc-sections

# ESP32-C6-Pico Wi-Fi Build Flags (Direct-Boot Flash XIP + Espressif Wi-Fi/PHY blobs)
ESP32C6_WIFI_DIR := third_party/esp32c6_wifi
CFLAGS_ESP32C6_WIFI ?= --target=riscv32-unknown-elf -march=rv32imac_zicsr_zifencei -mabi=ilp32 \
                       -mcmodel=medany -O2 -Wall -Wextra -ffreestanding \
                       -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                       -Wno-parentheses-equality \
                       -DRTOS_ARCH_RISCV -DZC_FUNC= -DZC_GLOBAL= \
                       -Ikernel/include -Ibsp/esp32c6 -Inet/include -Ible/include -Istorage/include -Iota/include -Iieee802154/include -I$(ESP32C6_WIFI_DIR)/include -Iarch/riscv/rv32 \
                       -fdata-sections -ffunction-sections

LDFLAGS_ESP32C6_WIFI ?= --target=riscv32-unknown-elf -march=rv32imac_zicsr_zifencei -mabi=ilp32 \
                        -nostdlib -fuse-ld=lld \
                        -Wl,-T,bsp/esp32c6/link_wifi.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.api.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.libgcc.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.phy.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.coexist.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.net80211.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.pp.ld \
                        -Wl,-T,$(ESP32C6_WIFI_DIR)/ld/esp32c6.rom.systimer.ld \
                        -Wl,--gc-sections

ESP32C6_WIFI_LIBS := -Wl,--start-group \
                     $(ESP32C6_WIFI_DIR)/lib/libnet80211.a \
                     $(ESP32C6_WIFI_DIR)/lib/libpp.a \
                     $(ESP32C6_WIFI_DIR)/lib/libcore.a \
                     $(ESP32C6_WIFI_DIR)/lib/libcoexist.a \
                     $(ESP32C6_WIFI_DIR)/lib/libphy.a \
                     $(ESP32C6_WIFI_DIR)/lib/libbtbb.a \
                     $(ESP32C6_WIFI_DIR)/lib/libble_app.a \
                     -Wl,--end-group

# NXP i.MX RT1021 Target Flags (Clang bare-metal ARM Cortex-M7)
# Set RT1021_BOOT=ram for OCRAM/DTCM RAM-load bring-up, or xip (default) for FlexSPI QSPI NOR
RT1021_BOOT     ?= xip
RT1021_LDSCRIPT := $(if $(filter ram,$(RT1021_BOOT)),bsp/rt1021/link_ram.ld,bsp/rt1021/link_xip.ld)
RT1021_BOOT_SRC := $(if $(filter ram,$(RT1021_BOOT)),,bsp/rt1021/boot_hdr.c)

CFLAGS_RT1021   ?= --target=$(TARGET_TRIPLE) -mcpu=cortex-m7 -mthumb \
                   -mfloat-abi=soft -O2 -Wall -Wextra -ffreestanding \
                   -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                   -Wno-parentheses-equality \
                   -DZC_FUNC= -DZC_GLOBAL= \
                   -Ikernel/include -Ibsp/rt1021 -Iarch/arm/cortex-m7 \
                   -fdata-sections -ffunction-sections

LDFLAGS_RT1021  ?= --target=$(TARGET_TRIPLE) -mcpu=cortex-m7 -mthumb \
                   -nostdlib -fuse-ld=lld \
                   -Wl,-T,$(RT1021_LDSCRIPT) \
                   -Wl,--gc-sections

# ESP-WROOM-32 Target Flags (Espressif Bare-Metal GCC Xtensa LX6, Windowed ABI)
XTENSA_DIR      := third_party/xtensa-esp-elf/bin
XTENSA_CC       ?= $(if $(shell command -v xtensa-esp32-elf-gcc 2>/dev/null),xtensa-esp32-elf-gcc,$(XTENSA_DIR)/xtensa-esp32-elf-gcc)
CFLAGS_ESP32    ?= -mlongcalls -mtext-section-literals -mabi=windowed \
                   -O2 -Wall -Wextra -ffreestanding \
                   -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                   -Wno-incompatible-pointer-types \
                   -DRTOS_ARCH_XTENSA -DZC_FUNC= -DZC_GLOBAL= \
                   -Ikernel/include -Ibsp/esp32 -Iarch/xtensa/lx6 \
                   -fdata-sections -ffunction-sections

LDFLAGS_ESP32   ?= -nostdlib -Wl,-T,bsp/esp32/link.ld -Wl,--gc-sections

# ESP-WROOM-32 Wi-Fi Build Flags (Flash Cache MMU XIP + Espressif ESP32 Wi-Fi/PHY/RTC blobs)
ESP32_WIFI_DIR  := third_party/esp32_wifi
CFLAGS_ESP32_WIFI ?= -mlongcalls -mtext-section-literals -mabi=windowed \
                     -O2 -Wall -Wextra -ffreestanding \
                     -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                     -Wno-incompatible-pointer-types \
                     -DRTOS_ARCH_XTENSA -DZC_FUNC= -DZC_GLOBAL= \
                     -Ikernel/include -Ibsp/esp32 -Ibsp/esp32c6 -Inet/include -Ible/include -Istorage/include -Iota/include -I$(ESP32_WIFI_DIR)/include -Iarch/xtensa/lx6 \
                     -fdata-sections -ffunction-sections

LDFLAGS_ESP32_WIFI ?= -nostdlib \
                      -Wl,-T,bsp/esp32/link_wifi.ld \
                      -Wl,-T,$(ESP32_WIFI_DIR)/ld/esp32.rom.ld \
                      -Wl,-T,$(ESP32_WIFI_DIR)/ld/esp32.rom.api.ld \
                      -Wl,-T,$(ESP32_WIFI_DIR)/ld/esp32.rom.libgcc.ld \
                      -Wl,--gc-sections

ESP32_WIFI_LIBS := -Wl,--start-group \
                   $(ESP32_WIFI_DIR)/lib/libnet80211.a \
                   $(ESP32_WIFI_DIR)/lib/libpp.a \
                   $(ESP32_WIFI_DIR)/lib/libcore.a \
                   $(ESP32_WIFI_DIR)/lib/libcoexist.a \
                   $(ESP32_WIFI_DIR)/lib/libphy.a \
                   $(ESP32_WIFI_DIR)/lib/librtc.a \
                   $(ESP32_WIFI_DIR)/lib/libbtdm_app.a \
                   -Wl,--end-group

# ESP8266 / ESP-01S Target Flags (Espressif Bare-Metal GCC Xtensa LX106, Call0 ABI)
XTENSA_LX106_DIR := third_party/xtensa-lx106-elf/bin
XTENSA_LX106_CC  ?= $(if $(shell command -v xtensa-lx106-elf-gcc 2>/dev/null),xtensa-lx106-elf-gcc,$(XTENSA_LX106_DIR)/xtensa-lx106-elf-gcc)
CFLAGS_ESP8266   ?= -mlongcalls -mtext-section-literals \
                    -Os -Wall -Wextra -ffreestanding \
                    -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                    -Wno-incompatible-pointer-types \
                    -DRTOS_ARCH_XTENSA_LX106 -DZC_FUNC= -DZC_GLOBAL= \
                    -Ikernel/include -Ibsp/esp8266 -Iarch/xtensa/lx106 \
                    -fdata-sections -ffunction-sections

LDFLAGS_ESP8266  ?= -nostdlib -Wl,-T,bsp/esp8266/link_xip.ld -Wl,--gc-sections

# ESP8266 / ESP-01S Wi-Fi + ZenNet Build Flags (48 KB IRAM + 448 KB XIP IROM + Espressif v3.4 Blobs)
ESP8266_WIFI_DIR := third_party/esp8266_wifi
CFLAGS_ESP8266_WIFI ?= -mlongcalls -mtext-section-literals \
                       -Os -Wall -Wextra -ffreestanding \
                       -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function \
                       -Wno-incompatible-pointer-types \
                       -DRTOS_ARCH_XTENSA_LX106 -DESP8266_IRAM_48K -DZC_FUNC= -DZC_GLOBAL= \
                       -Ikernel/include -Ibsp/esp8266 -Ibsp/esp32c6 -Inet/include -Istorage/include -Iota/include -I$(ESP8266_WIFI_DIR)/include -Iarch/xtensa/lx106 \
                       -fdata-sections -ffunction-sections

LDFLAGS_ESP8266_WIFI ?= -nostdlib \
                        -Wl,-T,bsp/esp8266/link_wifi.ld \
                        -Wl,-T,$(ESP8266_WIFI_DIR)/ld/eagle.rom.addr.v6.ld \
                        -Wl,--gc-sections

ESP8266_WIFI_LIBS := -Wl,--start-group \
                     $(ESP8266_WIFI_DIR)/lib/libnet80211.a \
                     $(ESP8266_WIFI_DIR)/lib/libpp.a \
                     $(ESP8266_WIFI_DIR)/lib/libcore.a \
                     $(ESP8266_WIFI_DIR)/lib/libphy.a \
                     $(ESP8266_WIFI_DIR)/lib/librtc.a \
                     $(ESP8266_WIFI_DIR)/lib/libclk.a \
                     $(ESP8266_WIFI_DIR)/lib/libhal.a \
                     -Wl,--end-group

BUILD_DIR     := build

.PHONY: esp8266-relaytest flash-esp8266-relaytest all build esp32c6 esp32c6-wifi esp32 esp32-wifi esp8266 esp8266-wifi rt1021 test zenc flash flash-esp32c6 flash-esp32c6-wifi flash-esp32 flash-esp32-wifi flash-esp8266 flash-esp8266-wifi flash-rt1021 shell shell-esp32c6 shell-esp32 shell-esp8266 shell-rt1021 clean

all: build

# ----------------------------------------------------------------------
# Target 1: Host Unit Tests (Runs natively on Linux)
# ----------------------------------------------------------------------
test: $(BUILD_DIR)/test_scheduler
	@echo "--- Executing ZenRTOS Host Test Suite ---"
	@./$(BUILD_DIR)/test_scheduler

$(BUILD_DIR)/test_scheduler: tests/host/test_scheduler.c kernel/rtos.c $(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c $(BUILD_DIR)/zen_net_zc.c $(BUILD_DIR)/net_utils_zc.c $(BUILD_DIR)/zen_tcp_zc.c $(BUILD_DIR)/zen_net6_zc.c $(BUILD_DIR)/zen_mqtt_zc.c $(BUILD_DIR)/zen_ws_zc.c $(BUILD_DIR)/zen_mdns_zc.c $(BUILD_DIR)/zen_httpd_zc.c $(BUILD_DIR)/zen_tls_crypto_zc.c $(BUILD_DIR)/zen_tls_zc.c $(BUILD_DIR)/zen_ble_zc.c $(BUILD_DIR)/zen_ble_gatt_zc.c $(BUILD_DIR)/zen_ble_smp_zc.c $(BUILD_DIR)/zen_kv_zc.c $(BUILD_DIR)/zen_fs_zc.c $(BUILD_DIR)/zen_ota_zc.c $(BUILD_DIR)/zen_154_zc.c
	@mkdir -p $(BUILD_DIR)
	$(CC_HOST) $(CFLAGS_HOST) $^ -o $@

# ----------------------------------------------------------------------
# Target 2: Zen-C Freestanding Transpilation (app/main.zc + BSP .zc)
# ----------------------------------------------------------------------
zenc: app/main_zc.c $(BUILD_DIR)/stm32l476_zc.c $(BUILD_DIR)/esp32c6_zc.c $(BUILD_DIR)/esp32_zc.c $(BUILD_DIR)/esp8266_zc.c $(BUILD_DIR)/rt1021_zc.c

app/main_zc.c: app/main.zc kernel/include/rtos.h
	@echo "--- Transpiling Zen-C Application (app/main.zc) to C ---"
	$(ZC) transpile --freestanding app/main.zc -Ikernel/include -o app/main_zc.c

$(BUILD_DIR)/stm32l476_zc.c: bsp/stm32l476/stm32l476.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C STM32L476 BSP (bsp/stm32l476/stm32l476.zc) to C ---"
	$(ZC) transpile --freestanding bsp/stm32l476/stm32l476.zc -Ikernel/include -o $(BUILD_DIR)/stm32l476_zc.c

$(BUILD_DIR)/esp32c6_zc.c: bsp/esp32c6/esp32c6.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP32-C6 BSP (bsp/esp32c6/esp32c6.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32c6/esp32c6.zc -Ikernel/include -o $(BUILD_DIR)/esp32c6_zc.c

$(BUILD_DIR)/esp32c6_wifi_zc.c: bsp/esp32c6/wifi.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP32-C6 Wi-Fi Module (bsp/esp32c6/wifi.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32c6/wifi.zc -Ikernel/include -o $(BUILD_DIR)/esp32c6_wifi_zc.c

$(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c: bsp/esp32c6/wpa2_crypto.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C WPA2 Crypto Primitives (bsp/esp32c6/wpa2_crypto.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32c6/wpa2_crypto.zc -Ikernel/include -o $(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c

$(BUILD_DIR)/esp32c6_wifi_wpa2_zc.c: bsp/esp32c6/wifi_wpa2.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP32-C6 WPA2 Supplicant (bsp/esp32c6/wifi_wpa2.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32c6/wifi_wpa2.zc -Ikernel/include -o $(BUILD_DIR)/esp32c6_wifi_wpa2_zc.c

$(BUILD_DIR)/esp32c6_wifi_heap_zc.c: bsp/esp32c6/wifi_heap.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP32-C6 Wi-Fi Heap (bsp/esp32c6/wifi_heap.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32c6/wifi_heap.zc -Ikernel/include -o $(BUILD_DIR)/esp32c6_wifi_heap_zc.c

$(BUILD_DIR)/zen_net_zc.c: net/zen_net.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Micro-IPv4 Stack (net/zen_net.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_net.zc -Ikernel/include -o $(BUILD_DIR)/zen_net_zc.c

$(BUILD_DIR)/net_utils_zc.c: net/net_utils.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Network Utilities (net/net_utils.zc) to C ---"
	$(ZC) transpile --freestanding net/net_utils.zc -Ikernel/include -o $(BUILD_DIR)/net_utils_zc.c

$(BUILD_DIR)/zen_tcp_zc.c: net/zen_tcp.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native TCP/HTTP Stack (net/zen_tcp.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_tcp.zc -Ikernel/include -o $(BUILD_DIR)/zen_tcp_zc.c

$(BUILD_DIR)/zen_net6_zc.c: net/zen_net6.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native IPv6 Stack (net/zen_net6.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_net6.zc -Ikernel/include -o $(BUILD_DIR)/zen_net6_zc.c

$(BUILD_DIR)/zen_mqtt_zc.c: net/zen_mqtt.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native MQTT v3.1.1 Client (net/zen_mqtt.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_mqtt.zc -Ikernel/include -o $(BUILD_DIR)/zen_mqtt_zc.c

$(BUILD_DIR)/zen_ws_zc.c: net/zen_ws.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native RFC 6455 WebSocket Client (net/zen_ws.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_ws.zc -Ikernel/include -o $(BUILD_DIR)/zen_ws_zc.c

$(BUILD_DIR)/zen_mdns_zc.c: net/zen_mdns.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native mDNS Responder/Resolver (net/zen_mdns.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_mdns.zc -Ikernel/include -o $(BUILD_DIR)/zen_mdns_zc.c

$(BUILD_DIR)/zen_httpd_zc.c: net/zen_httpd.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Embedded HTTP/WS Server (net/zen_httpd.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_httpd.zc -Ikernel/include -o $(BUILD_DIR)/zen_httpd_zc.c

$(BUILD_DIR)/zen_tls_crypto_zc.c: net/zen_tls_crypto.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C TLS 1.3 Crypto Primitives (net/zen_tls_crypto.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_tls_crypto.zc -Ikernel/include -o $(BUILD_DIR)/zen_tls_crypto_zc.c

$(BUILD_DIR)/zen_tls_zc.c: net/zen_tls.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C RFC 8446 TLS 1.3 Client (net/zen_tls.zc) to C ---"
	$(ZC) transpile --freestanding net/zen_tls.zc -Ikernel/include -o $(BUILD_DIR)/zen_tls_zc.c

$(BUILD_DIR)/zen_ble_zc.c: ble/zen_ble.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native BLE HCI/GAP Stack (ble/zen_ble.zc) to C ---"
	$(ZC) transpile --freestanding ble/zen_ble.zc -Ikernel/include -o $(BUILD_DIR)/zen_ble_zc.c

$(BUILD_DIR)/zen_ble_gatt_zc.c: ble/zen_ble_gatt.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native BLE L2CAP/ATT/GATT Server (ble/zen_ble_gatt.zc) to C ---"
	$(ZC) transpile --freestanding ble/zen_ble_gatt.zc -Ikernel/include -o $(BUILD_DIR)/zen_ble_gatt_zc.c

$(BUILD_DIR)/zen_ble_smp_zc.c: ble/zen_ble_smp.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Native BLE Security Manager (ble/zen_ble_smp.zc) to C ---"
	$(ZC) transpile --freestanding ble/zen_ble_smp.zc -Ikernel/include -o $(BUILD_DIR)/zen_ble_smp_zc.c

$(BUILD_DIR)/zen_kv_zc.c: storage/zen_kv.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Dual-Bank Wear-Leveled NVS (storage/zen_kv.zc) to C ---"
	$(ZC) transpile --freestanding storage/zen_kv.zc -Ikernel/include -o $(BUILD_DIR)/zen_kv_zc.c

$(BUILD_DIR)/zen_fs_zc.c: storage/zen_fs.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Micro Flash Filesystem (storage/zen_fs.zc) to C ---"
	$(ZC) transpile --freestanding storage/zen_fs.zc -Ikernel/include -o $(BUILD_DIR)/zen_fs_zc.c

$(BUILD_DIR)/zen_ota_zc.c: ota/zen_ota.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C Streaming OTA Engine (ota/zen_ota.zc) to C ---"
	$(ZC) transpile --freestanding ota/zen_ota.zc -Ikernel/include -o $(BUILD_DIR)/zen_ota_zc.c

$(BUILD_DIR)/zen_154_zc.c: ieee802154/zen_154.zc
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C IEEE 802.15.4 & 6LoWPAN Stack (ieee802154/zen_154.zc) to C ---"
	$(ZC) transpile --freestanding ieee802154/zen_154.zc -Ikernel/include -o $(BUILD_DIR)/zen_154_zc.c

$(BUILD_DIR)/rt1021_zc.c: bsp/rt1021/rt1021.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C NXP RT1021 BSP (bsp/rt1021/rt1021.zc) to C ---"
	$(ZC) transpile --freestanding bsp/rt1021/rt1021.zc -Ikernel/include -o $(BUILD_DIR)/rt1021_zc.c

$(BUILD_DIR)/esp32_zc.c: bsp/esp32/esp32.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP-WROOM-32 BSP (bsp/esp32/esp32.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32/esp32.zc -Ikernel/include -o $(BUILD_DIR)/esp32_zc.c

$(BUILD_DIR)/esp32_wifi_heap_zc.c: bsp/esp32/wifi_heap.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP-WROOM-32 Wi-Fi Heap (bsp/esp32/wifi_heap.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32/wifi_heap.zc -Ikernel/include -o $(BUILD_DIR)/esp32_wifi_heap_zc.c

$(BUILD_DIR)/esp32_wifi_zc.c: bsp/esp32/wifi.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP-WROOM-32 Wi-Fi Shell (bsp/esp32/wifi.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp32/wifi.zc -Ikernel/include -o $(BUILD_DIR)/esp32_wifi_zc.c

$(BUILD_DIR)/esp8266_zc.c: bsp/esp8266/esp8266.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP8266 ESP-01S BSP (bsp/esp8266/esp8266.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp8266/esp8266.zc -Ikernel/include -o $(BUILD_DIR)/esp8266_zc.c

$(BUILD_DIR)/esp8266_wifi_heap_zc.c: bsp/esp8266/wifi_heap.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP8266 Wi-Fi Heap (bsp/esp8266/wifi_heap.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp8266/wifi_heap.zc -Ikernel/include -o $(BUILD_DIR)/esp8266_wifi_heap_zc.c

$(BUILD_DIR)/esp8266_wifi_zc.c: bsp/esp8266/wifi.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	@echo "--- Transpiling Zen-C ESP8266 Wi-Fi Shell (bsp/esp8266/wifi.zc) to C ---"
	$(ZC) transpile --freestanding bsp/esp8266/wifi.zc -Ikernel/include -o $(BUILD_DIR)/esp8266_wifi_zc.c

# ----------------------------------------------------------------------
# Target 3: STM32L476 Bare-Metal Binary Build (from app/main.zc + stm32l476.zc)
# ----------------------------------------------------------------------
build: $(BUILD_DIR)/zen_rtos.bin $(BUILD_DIR)/zen_rtos.elf
	@echo "--- STM32L476 ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos.elf $(BUILD_DIR)/zen_rtos.bin

$(BUILD_DIR)/zen_rtos.elf: kernel/rtos.c \
                           arch/arm/cortex-m4/context.s \
                           bsp/stm32l476/startup.s \
                           $(BUILD_DIR)/stm32l476_zc.c \
                           app/main_zc.c
	@mkdir -p $(BUILD_DIR)
	$(CLANG) $(CFLAGS_ARM) $(LDFLAGS_ARM) $^ -o $@

$(BUILD_DIR)/zen_rtos.bin: $(BUILD_DIR)/zen_rtos.elf
	$(LLVM_OBJCOPY) -O binary $< $@

# ----------------------------------------------------------------------
# Target 4: ESP32-C6-Pico Bare-Metal RISC-V Build (from app/main.zc + esp32c6.zc)
# ----------------------------------------------------------------------
esp32c6: $(BUILD_DIR)/zen_rtos_esp32c6.bin $(BUILD_DIR)/zen_rtos_esp32c6.elf
	@echo "--- ESP32-C6-Pico (RISC-V RV32IMAC) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp32c6.elf $(BUILD_DIR)/zen_rtos_esp32c6.bin

$(BUILD_DIR)/zen_rtos_esp32c6.elf: kernel/rtos.c \
                                   arch/riscv/rv32/context.s \
                                   bsp/esp32c6/startup.s \
                                   $(BUILD_DIR)/esp32c6_zc.c \
                                   app/main_zc.c
	@mkdir -p $(BUILD_DIR)
	$(CLANG) $(CFLAGS_ESP32C6) $(LDFLAGS_ESP32C6) $^ -o $@

$(BUILD_DIR)/zen_rtos_esp32c6.bin: $(BUILD_DIR)/zen_rtos_esp32c6.elf
	$(LLVM_OBJCOPY) -O binary $< $@

# ----------------------------------------------------------------------
# Target 4b: ESP32-C6-Pico Wi-Fi Build (Direct-Boot Flash XIP + Blobs)
# ----------------------------------------------------------------------
esp32c6-wifi: $(BUILD_DIR)/zen_rtos_esp32c6_wifi.bin $(BUILD_DIR)/zen_rtos_esp32c6_wifi.elf
	@echo "--- ESP32-C6-Pico Wi-Fi (Direct-Boot XIP) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp32c6_wifi.elf $(BUILD_DIR)/zen_rtos_esp32c6_wifi.bin

$(BUILD_DIR)/zen_rtos_esp32c6_wifi.elf: kernel/rtos.c \
                                        arch/riscv/rv32/context.s \
                                        bsp/esp32c6/startup.s \
                                        bsp/esp32c6/wifi_libc.c \
                                        bsp/esp32c6/wifi_osi.c \
                                        bsp/esp32c6/ble_osi.c \
                                        bsp/esp32c6/flash_hal.c \
                                        bsp/esp32c6/zb_hal.c \
                                        bsp/esp32c6/link_wifi.ld \
                                        $(BUILD_DIR)/esp32c6_zc.c \
                                        $(BUILD_DIR)/esp32c6_wifi_heap_zc.c \
                                        $(BUILD_DIR)/esp32c6_wifi_zc.c \
                                        $(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c \
                                        $(BUILD_DIR)/esp32c6_wifi_wpa2_zc.c \
                                        $(BUILD_DIR)/zen_net_zc.c \
                                        $(BUILD_DIR)/net_utils_zc.c \
                                        $(BUILD_DIR)/zen_tcp_zc.c \
                                        $(BUILD_DIR)/zen_net6_zc.c \
                                        $(BUILD_DIR)/zen_mqtt_zc.c \
                                        $(BUILD_DIR)/zen_ws_zc.c \
                                        $(BUILD_DIR)/zen_mdns_zc.c \
                                        $(BUILD_DIR)/zen_httpd_zc.c \
                                        $(BUILD_DIR)/zen_tls_crypto_zc.c \
                                        $(BUILD_DIR)/zen_tls_zc.c \
                                        $(BUILD_DIR)/zen_ble_zc.c \
                                        $(BUILD_DIR)/zen_ble_gatt_zc.c \
                                        $(BUILD_DIR)/zen_ble_smp_zc.c \
                                        $(BUILD_DIR)/zen_kv_zc.c \
                                        $(BUILD_DIR)/zen_fs_zc.c \
                                        $(BUILD_DIR)/zen_ota_zc.c \
                                        $(BUILD_DIR)/zen_154_zc.c \
                                        app/main_zc.c
	@if [ ! -f "$(ESP32C6_WIFI_DIR)/lib/libnet80211.a" ] || [ ! -f "$(ESP32C6_WIFI_DIR)/include/phy_init_data.c" ]; then \
		./scripts/fetch_esp32c6_wifi_blobs.sh; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(CLANG) $(CFLAGS_ESP32C6_WIFI) $(LDFLAGS_ESP32C6_WIFI) $(filter-out %.ld,$^) $(ESP32C6_WIFI_DIR)/include/phy_init_data.c $(ESP32C6_WIFI_LIBS) -o $@

$(BUILD_DIR)/zen_rtos_esp32c6_wifi.bin: $(BUILD_DIR)/zen_rtos_esp32c6_wifi.elf
	$(LLVM_OBJCOPY) -O binary $< $@

# ----------------------------------------------------------------------
# Target 5: NXP i.MX RT1021 Bare-Metal Cortex-M7 Build (XIP or RAM)
# ----------------------------------------------------------------------
rt1021: $(BUILD_DIR)/zen_rtos_rt1021.bin $(BUILD_DIR)/zen_rtos_rt1021.elf
	@echo "--- NXP i.MX RT1021 (ARM Cortex-M7, boot=$(RT1021_BOOT)) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_rt1021.elf $(BUILD_DIR)/zen_rtos_rt1021.bin

$(BUILD_DIR)/zen_rtos_rt1021.elf: kernel/rtos.c \
                                  arch/arm/cortex-m7/context.s \
                                  bsp/rt1021/startup.s \
                                  $(RT1021_BOOT_SRC) \
                                  $(BUILD_DIR)/rt1021_zc.c \
                                  app/main_zc.c \
                                  $(RT1021_LDSCRIPT)
	@mkdir -p $(BUILD_DIR)
	$(CLANG) $(CFLAGS_RT1021) $(LDFLAGS_RT1021) $(filter-out %.ld,$^) -o $@

$(BUILD_DIR)/zen_rtos_rt1021.bin: $(BUILD_DIR)/zen_rtos_rt1021.elf
	$(LLVM_OBJCOPY) -O binary $< $@

# ----------------------------------------------------------------------
# Target 6: ESP-WROOM-32 Bare-Metal Xtensa LX6 Build (from app/main.zc + esp32.zc)
# ----------------------------------------------------------------------
esp32: $(BUILD_DIR)/zen_rtos_esp32.bin $(BUILD_DIR)/zen_rtos_esp32.elf
	@echo "--- ESP-WROOM-32 (Xtensa LX6) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp32.elf $(BUILD_DIR)/zen_rtos_esp32.bin

$(BUILD_DIR)/zen_rtos_esp32.elf: kernel/rtos.c \
                                 arch/xtensa/lx6/vectors.S \
                                 arch/xtensa/lx6/context.S \
                                 bsp/esp32/startup.S \
                                 bsp/esp32/flash_hal.c \
                                 $(BUILD_DIR)/esp32_zc.c \
                                 $(BUILD_DIR)/zen_kv_zc.c \
                                 $(BUILD_DIR)/zen_fs_zc.c \
                                 $(BUILD_DIR)/zen_ota_zc.c \
                                 $(BUILD_DIR)/zen_tls_crypto_zc.c \
                                 app/main_zc.c \
                                 bsp/esp32/link.ld
	@if [ ! -x "$(XTENSA_CC)" ] && ! command -v "$(XTENSA_CC)" >/dev/null 2>&1; then \
		./scripts/fetch_esp32_toolchain.sh; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(XTENSA_CC) $(CFLAGS_ESP32) $(LDFLAGS_ESP32) $(filter-out %.ld,$^) -lgcc -o $@

$(BUILD_DIR)/zen_rtos_esp32.bin: $(BUILD_DIR)/zen_rtos_esp32.elf
	python3 scripts/esp32_load.py --image-only $< $@

# ----------------------------------------------------------------------
# Target 6b: ESP-WROOM-32 Wi-Fi + ZenNet Build (Flash Cache MMU XIP + Blobs)
# ----------------------------------------------------------------------
esp32-wifi: $(BUILD_DIR)/zen_rtos_esp32_wifi.bin $(BUILD_DIR)/zen_rtos_esp32_wifi.elf
	@echo "--- ESP-WROOM-32 Wi-Fi (Flash Cache MMU XIP) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp32_wifi.elf $(BUILD_DIR)/zen_rtos_esp32_wifi.bin

$(BUILD_DIR)/zen_rtos_esp32_wifi.elf: kernel/rtos.c \
                                      arch/xtensa/lx6/vectors.S \
                                      arch/xtensa/lx6/context.S \
                                      bsp/esp32/startup.S \
                                      bsp/esp32/xip_boot.c \
                                      bsp/esp32/flash_hal.c \
                                      bsp/esp32/wifi_libc.c \
                                      bsp/esp32/wifi_osi.c \
                                      bsp/esp32/ble_osi.c \
                                      $(BUILD_DIR)/esp32_zc.c \
                                      $(BUILD_DIR)/esp32_wifi_heap_zc.c \
                                      $(BUILD_DIR)/esp32_wifi_zc.c \
                                      $(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c \
                                      $(BUILD_DIR)/esp32c6_wifi_wpa2_zc.c \
                                      $(BUILD_DIR)/zen_net_zc.c \
                                      $(BUILD_DIR)/net_utils_zc.c \
                                      $(BUILD_DIR)/zen_tcp_zc.c \
                                      $(BUILD_DIR)/zen_net6_zc.c \
                                      $(BUILD_DIR)/zen_mqtt_zc.c \
                                      $(BUILD_DIR)/zen_ws_zc.c \
                                      $(BUILD_DIR)/zen_mdns_zc.c \
                                      $(BUILD_DIR)/zen_httpd_zc.c \
                                      $(BUILD_DIR)/zen_tls_crypto_zc.c \
                                      $(BUILD_DIR)/zen_tls_zc.c \
                                      $(BUILD_DIR)/zen_ble_zc.c \
                                      $(BUILD_DIR)/zen_ble_gatt_zc.c \
                                      $(BUILD_DIR)/zen_ble_smp_zc.c \
                                      $(BUILD_DIR)/zen_kv_zc.c \
                                      $(BUILD_DIR)/zen_fs_zc.c \
                                      $(BUILD_DIR)/zen_ota_zc.c \
                                      app/main_zc.c \
                                      bsp/esp32/link_wifi.ld
	@if [ ! -x "$(XTENSA_CC)" ] && ! command -v "$(XTENSA_CC)" >/dev/null 2>&1; then \
		./scripts/fetch_esp32_toolchain.sh; \
	fi
	@if [ ! -f "$(ESP32_WIFI_DIR)/lib/libnet80211.a" ] || [ ! -f "$(ESP32_WIFI_DIR)/lib/libbtdm_app.a" ] || [ ! -f "$(ESP32_WIFI_DIR)/include/phy_init_data.c" ]; then \
		./scripts/fetch_esp32_wifi_blobs.sh; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(XTENSA_CC) $(CFLAGS_ESP32_WIFI) $(LDFLAGS_ESP32_WIFI) $(filter-out %.ld,$^) $(ESP32_WIFI_DIR)/include/phy_init_data.c $(ESP32_WIFI_LIBS) -lgcc -o $@

$(BUILD_DIR)/zen_rtos_esp32_wifi.bin: $(BUILD_DIR)/zen_rtos_esp32_wifi.elf
	python3 scripts/esp32_load.py --image-only $< $@

# ----------------------------------------------------------------------
# Target 7: ESP8266 / ESP-01S Bare-Metal Xtensa LX106 Build (Call0 ABI)
# ----------------------------------------------------------------------
esp8266: $(BUILD_DIR)/zen_rtos_esp8266.bin $(BUILD_DIR)/zen_rtos_esp8266.elf
	@echo "--- ESP8266 ESP-01S (Xtensa LX106) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp8266.elf $(BUILD_DIR)/zen_rtos_esp8266.bin

$(BUILD_DIR)/zen_rtos_esp8266.elf: kernel/rtos.c \
                                   arch/xtensa/lx106/vectors.S \
                                   arch/xtensa/lx106/context.S \
                                   bsp/esp8266/startup.S \
                                   bsp/esp8266/xip_boot.c \
                                   bsp/esp8266/flash_hal.c \
                                   $(BUILD_DIR)/esp8266_zc.c \
                                   $(BUILD_DIR)/zen_kv_zc.c \
                                   $(BUILD_DIR)/zen_fs_zc.c \
                                   $(BUILD_DIR)/zen_ota_zc.c \
                                   $(BUILD_DIR)/zen_tls_crypto_zc.c \
                                   app/main_zc.c \
                                   bsp/esp8266/link_xip.ld
	@if [ ! -x "$(XTENSA_LX106_CC)" ] && ! command -v "$(XTENSA_LX106_CC)" >/dev/null 2>&1; then \
		./scripts/fetch_esp8266_toolchain.sh; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(XTENSA_LX106_CC) $(CFLAGS_ESP8266) $(LDFLAGS_ESP8266) $(filter-out %.ld,$^) -lgcc -o $@

$(BUILD_DIR)/zen_rtos_esp8266.bin: $(BUILD_DIR)/zen_rtos_esp8266.elf
	python3 scripts/esp8266_load.py --image-only $< $@

# ESP-01S relay bring-up test image: toggles GPIO0 every 3 s (app/relay_test.zc)
esp8266-relaytest: $(BUILD_DIR)/zen_rtos_esp8266_relaytest.bin
	@ls -lh $(BUILD_DIR)/zen_rtos_esp8266_relaytest.bin

$(BUILD_DIR)/relay_test_zc.c: app/relay_test.zc kernel/include/rtos.h
	@mkdir -p $(BUILD_DIR)
	$(ZC) transpile --freestanding app/relay_test.zc -Ikernel/include -o $@

$(BUILD_DIR)/zen_rtos_esp8266_relaytest.elf: kernel/rtos.c arch/xtensa/lx106/vectors.S arch/xtensa/lx106/context.S \
        bsp/esp8266/startup.S bsp/esp8266/xip_boot.c bsp/esp8266/flash_hal.c $(BUILD_DIR)/esp8266_zc.c \
        $(BUILD_DIR)/zen_kv_zc.c $(BUILD_DIR)/zen_fs_zc.c $(BUILD_DIR)/zen_ota_zc.c $(BUILD_DIR)/zen_tls_crypto_zc.c \
        $(BUILD_DIR)/relay_test_zc.c bsp/esp8266/link_xip.ld
	$(XTENSA_LX106_CC) $(CFLAGS_ESP8266) $(LDFLAGS_ESP8266) $(filter-out %.ld,$^) -lgcc -o $@

$(BUILD_DIR)/zen_rtos_esp8266_relaytest.bin: $(BUILD_DIR)/zen_rtos_esp8266_relaytest.elf
	python3 scripts/esp8266_load.py --image-only $< $@

flash-esp8266-relaytest: $(BUILD_DIR)/zen_rtos_esp8266_relaytest.elf
	python3 scripts/esp8266_load.py $(ESP8266_PORT) $<

# ----------------------------------------------------------------------
# Target 7b: ESP8266 / ESP-01S Wi-Fi 4 + ZenNet Build (48 KB IRAM + XIP IROM)
# ----------------------------------------------------------------------
esp8266-wifi: $(BUILD_DIR)/zen_rtos_esp8266_wifi.bin $(BUILD_DIR)/zen_rtos_esp8266_wifi.elf
	@echo "--- ESP8266 ESP-01S Wi-Fi 4 (Flash Cache XIP) ZenRTOS Build Complete ---"
	@ls -lh $(BUILD_DIR)/zen_rtos_esp8266_wifi.elf $(BUILD_DIR)/zen_rtos_esp8266_wifi.bin

$(BUILD_DIR)/zen_rtos_esp8266_wifi.elf: kernel/rtos.c \
                                        arch/xtensa/lx106/vectors.S \
                                        arch/xtensa/lx106/context.S \
                                        bsp/esp8266/startup.S \
                                        bsp/esp8266/xip_boot.c \
                                        bsp/esp8266/flash_hal.c \
                                        bsp/esp8266/wifi_libc.c \
                                        bsp/esp8266/wifi_osi.c \
                                        $(BUILD_DIR)/esp8266_zc.c \
                                        $(BUILD_DIR)/esp8266_wifi_heap_zc.c \
                                        $(BUILD_DIR)/esp8266_wifi_zc.c \
                                        $(BUILD_DIR)/esp32c6_wpa2_crypto_zc.c \
                                        $(BUILD_DIR)/esp32c6_wifi_wpa2_zc.c \
                                        $(BUILD_DIR)/zen_net_zc.c \
                                        $(BUILD_DIR)/net_utils_zc.c \
                                        $(BUILD_DIR)/zen_tcp_zc.c \
                                        $(BUILD_DIR)/zen_mqtt_zc.c \
                                        $(BUILD_DIR)/zen_ws_zc.c \
                                        $(BUILD_DIR)/zen_mdns_zc.c \
                                        $(BUILD_DIR)/zen_httpd_zc.c \
                                        $(BUILD_DIR)/zen_kv_zc.c \
                                        $(BUILD_DIR)/zen_fs_zc.c \
                                        $(BUILD_DIR)/zen_ota_zc.c \
                                        $(BUILD_DIR)/zen_tls_crypto_zc.c \
                                        app/main_zc.c \
                                        bsp/esp8266/link_wifi.ld
	@if [ ! -x "$(XTENSA_LX106_CC)" ] && ! command -v "$(XTENSA_LX106_CC)" >/dev/null 2>&1; then \
		./scripts/fetch_esp8266_toolchain.sh; \
	fi
	@if [ ! -f "$(ESP8266_WIFI_DIR)/lib/libnet80211.a" ]; then \
		./scripts/fetch_esp8266_wifi_blobs.sh; \
	fi
	@mkdir -p $(BUILD_DIR)
	$(XTENSA_LX106_CC) $(CFLAGS_ESP8266_WIFI) $(LDFLAGS_ESP8266_WIFI) $(filter-out %.ld,$^) $(ESP8266_WIFI_LIBS) -lgcc -o $@

$(BUILD_DIR)/zen_rtos_esp8266_wifi.bin: $(BUILD_DIR)/zen_rtos_esp8266_wifi.elf
	python3 scripts/esp8266_load.py --image-only $< $@

flash: build
	openocd -f interface/stlink.cfg -f target/stm32l4x.cfg \
		-c "program $(BUILD_DIR)/zen_rtos.elf verify reset exit"

flash-esp32c6: esp32c6
	python3 scripts/esp32c6_load.py /dev/ttyACM0 $(BUILD_DIR)/zen_rtos_esp32c6.bin

flash-esp32c6-wifi: esp32c6-wifi
	python3 scripts/esp32c6_load.py /dev/ttyACM0 $(BUILD_DIR)/zen_rtos_esp32c6_wifi.bin --raw-flash

flash-esp32: esp32
	python3 scripts/esp32_load.py /dev/ttyUSB0 $(BUILD_DIR)/zen_rtos_esp32.elf

flash-esp32-wifi: esp32-wifi
	python3 scripts/esp32_load.py /dev/ttyUSB0 $(BUILD_DIR)/zen_rtos_esp32_wifi.elf

ESP8266_PORT     ?= /dev/ttyUSB0

flash-esp8266: esp8266
	python3 scripts/esp8266_load.py $(ESP8266_PORT) $(BUILD_DIR)/zen_rtos_esp8266.elf

flash-esp8266-wifi: esp8266-wifi
	python3 scripts/esp8266_load.py $(ESP8266_PORT) $(BUILD_DIR)/zen_rtos_esp8266_wifi.elf

flash-rt1021: rt1021
	@if [ "$(RT1021_BOOT)" = "ram" ]; then \
		openocd -f bsp/rt1021/openocd.cfg \
			-c "init; reset halt; load_image $(BUILD_DIR)/zen_rtos_rt1021.elf; reg sp [mrw 0x20200000]; reg pc [mrw 0x20200004]; resume; exit"; \
	else \
		openocd -f bsp/rt1021/openocd.cfg \
			-c "program $(BUILD_DIR)/zen_rtos_rt1021.elf verify reset exit"; \
	fi

shell:
	python3 -m serial.tools.miniterm --eol CR /dev/ttyACM0 115200

shell-esp32c6:
	python3 -m serial.tools.miniterm --eol CR /dev/ttyACM0 115200

shell-esp32:
	python3 -m serial.tools.miniterm --dtr 0 --rts 0 --eol CR /dev/ttyUSB0 115200

shell-esp8266:
	python3 -m serial.tools.miniterm --dtr 0 --rts 0 --eol CR $(ESP8266_PORT) 115200

shell-rt1021:
	python3 -m serial.tools.miniterm --eol CR /dev/ttyACM0 115200

clean:
	rm -rf $(BUILD_DIR) app/main_zc.c
