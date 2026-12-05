# Integration Plan & Next Steps: ZenRTOS on ESP8266 / ESP-01S (Xtensa LX106)

**Target Module / Board:** Espressif **ESP-01S** (`ESP8266EX`, 26 MHz XTAL, 1 MB / 8 Mbit XMC SPI Flash `JEDEC 0x144020`, USB-UART auto-reset programmer)  
**CPU Architecture:** Single-Core 32-bit **Tensilica Xtensa LX106** (Diamond 106Micro, **Call0 ABI**, no Windowed or Loop options) @ 52 MHz (boot) / 80 MHz / 160 MHz  
**Languages:** Zen-C (`.zc`), Freestanding C11 (`.c`), Xtensa Call0 Assembly (`.S`)  
**Toolchain:** Zen-C Transpiler (`zc`) + Espressif Bare-Metal `xtensa-lx106-elf-gcc` 8.4.0 (`-ffreestanding -nostdlib`)  
**OS Dependencies:** **Zero** (No ESP8266_RTOS_SDK runtime, no FreeRTOS, no Newlib)

---

## 1. Current Status — Phase 1 Complete & Hardware-Verified ✅

Phase 1 (bare-metal RTOS kernel, Call0 context switcher, ESP-01S BSP, `0xE9` image builder, and ROM SLIP flasher) is **implemented and verified on real ESP-01S hardware (`/dev/ttyUSB1`)**:

| Item | Status | Verified Details |
| :--- | :---: | :--- |
| **Toolchain** (`scripts/fetch_esp8266_toolchain.sh`) | ✅ | `xtensa-lx106-elf-gcc` 8.4.0 (`esp-2020r3`) |
| **LX106 Vectors** (`arch/xtensa/lx106/vectors.S`) | ✅ | 256B-aligned `VECBASE @ 0x40100000` (`+0x10/+0x20/+0x30/+0x50/+0x70`) |
| **LX106 Call0 Switcher** (`arch/xtensa/lx106/context.S`) | ✅ | 96B frame, 2 KB ISR stack, `CCOMPARE0` IRQ #6, `SW1` IRQ #7, peripheral dispatch |
| **Kernel Integration** (`kernel/rtos.c`) | ✅ | `RTOS_ARCH_XTENSA_LX106` (`rsil 15`, 24-word Call0 frame, `waiti 0`) |
| **ESP-01S BSP** (`bsp/esp8266/esp8266.zc`) | ✅ | 52 MHz boot clock, HW WDT disable, GPIO2 active-LOW LED, UART0 IRQ #5, `zensh>` |
| **Loader & Chip Guard** (`scripts/esp8266_load.py`) | ✅ | `0xE9` DOUT image (`@ 0x00000`), `--ram` mode, `0x40001000 == 0xFFF0C101` check |
| **Footprint** (`make esp8266`) | ✅ | **11,760 B** `.bin`, **8,880 / 32,768 B IRAM (27.1%)**, **16,592 / 81,920 B DRAM (20.3%)** |
| **Live Hardware Check** (`/dev/ttyUSB1`) | ✅ | 6 tasks scheduling at 1000 Hz, 4–6% CPU, `0xDEADBEEF` canaries PASS, `zensh>` responsive |

---

## 2. Key Hardware Constraints vs. ESP-WROOM-32

Planning the next phases must respect ESP8266's tighter silicon envelope:

| Resource | ESP-WROOM-32 (LX6) | **ESP8266 ESP-01S (LX106)** | Impact on Next Phases |
| :--- | :--- | :--- | :--- |
| **ABI** | Windowed ABI (`entry`/`retw`) | **Call0 ABI (`call0`/`ret`)** | All ROM wrappers & Wi-Fi blobs use Call0 ABI |
| **IRAM** | 128 KB (`0x40080000`) | **32 KB (`0x40100000`)** | Must move non-ISR code to Flash Cache XIP (`0x40200000`) before adding Wi-Fi/TLS |
| **DRAM** | 192–320 KB (`0x3FFB0000`) | **80 KB (`0x3FFE8000`)** | Static buffers & Wi-Fi heap must be sized tightly (~35–40 KB Wi-Fi heap + ~25 KB RTOS/net) |
| **SPI Flash** | 4 MB (`0x1000` boot) | **1 MB / 8 Mbit (`0x00000` boot, DOUT, `JEDEC 0x144020`)** | Universal 1 MB partition map fits Slot A + Slot B + `ZenFS` + `ZenKV` safely without wrap-around |
| **Radios** | Wi-Fi 4 + BLE 4.2 | **Wi-Fi 4 (`802.11b/g/n`) only** | No BLE hardware; focus wireless stack on Wi-Fi + `ZenNet` |

---

## 3. Universal 1 MB-Safe SPI Flash Partition Map (ESP-01S)

Works identically on both **1 MB (8 Mbit)** and **4 MB (32 Mbit)** ESP-01S modules without flash wrap-around:

```text
0x000000 .. 0x07FFFF  (512 KB)  Slot A Active Firmware (0xE9 image + Phase 3 IROM XIP)
0x080000 .. 0x0BFFFF  (256 KB)  Slot B OTA Staging   (mapped from logical 0x180000..0x1BFFFF)
0x0C0000 .. 0x0DFFFF  (128 KB)  ZenFS (32 x 4 KB)    (mapped from logical 0x300000..0x31FFFF)
0x0E0000 .. 0x0FFFFF  (128 KB)  ZenKV Bank 0 + 1     (mapped from logical 0x3E0000..0x3FFFFF)
```

---

## 4. Next Steps — Phased Roadmap

### Phase 2: ROM SPI Flash HAL, `ZenKV` NVS, `ZenFS`, and `ZenOTA` (Recommended Next)
**Goal:** Add persistent key-value storage, flash filesystem, and staging OTA verification on the ESP-01S 4 MB flash with zero external SDK dependencies.

1. **`bsp/esp8266/flash_hal.c` (IRAM-Resident ROM Wrapper)**:
   - Call ESP8266 Mask ROM SPI flash functions (`SPIUnlock`, `SPIEraseSector`, `SPIWrite`, `SPIRead` in `0x40004...`) from `.iram0.text` with `rtos_irq_save()` masking interrupts during flash operations.
   - Implement the standard ZenRTOS HAL contract (`zen_flash_read`, `zen_flash_write`, `zen_flash_erase_sector`, `zen_flash_kv_base`, `zen_flash_fs_base`, `zen_flash_ota_base`).
2. **Integrate Storage & OTA Modules**:
   - Link `storage/zen_kv.zc`, `storage/zen_fs.zc`, `ota/zen_ota.zc`, and `net/zen_tls_crypto.zc` (SHA-256) into `make esp8266`.
   - Accept ESP8266 `0xE9` image headers in `zen_ota.zc` (8-byte header, DOUT mode) alongside ESP32 and ESP32-C6.
3. **Shell Commands & Verification**:
   - Expose `kv set/get/del/list/stats/format`, `fs ls/write/cat/rm/df`, and `ota status/apply` in `bsp/esp8266/esp8266.zc`.
   - Verify persistence across `reboot` and power cycles on `/dev/ttyUSB1`.

---

### Phase 3: SPI Flash Cache XIP (`0x40200000`) & 80 / 160 MHz PLL
**Goal:** Break past the 32 KB IRAM ceiling so large networking/Wi-Fi code executes directly from flash (`IROM`) at full 80 MHz (or 160 MHz) CPU speed.

1. **`bsp/esp8266/xip_boot.c` & `bsp/esp8266/link_wifi.ld`**:
   - Place only vectors, `context.S`, `startup.S`, `flash_hal.c`, and `xip_boot.c` in the 32 KB `IRAM` (`0x40100000`).
   - Place general `.text` / `.literal` in `.irom0.text` mapped at `0x40210000` (flash offset `0x10000`).
   - Enable the 32 KB instruction cache via ROM `Cache_Read_Enable(0, 0, 1)` during early boot before jumping to `main()`.
   - Update `scripts/esp8266_load.py` to split `0x40200000+` XIP segments and flash them alongside the `0xE9` IRAM/DRAM image at `0x00000`.
2. **80 MHz / 160 MHz Clock Scaling**:
   - Configure ESP8266 PLL to 80 MHz (with optional 160 MHz via `DPORT 0x3FF00014` bit 0) and update `g_ccount_step` (`80000` or `160000` cycles/ms) and `UART0_CLKDIV` (`80000000 / 115200` or APB clock) cleanly.

---

### Phase 4: Bare-Metal Wi-Fi 4 (`802.11b/g/n`) & `ZenNet` Stack (`make esp8266-wifi`) ✅
**Goal:** Bring up full Wi-Fi STA/AP connectivity and ZenRTOS's native networking stack on the ESP-01S within its 80 KB DRAM budget.

1. **Wi-Fi Blobs & Fetch Script (`scripts/fetch_esp8266_wifi_blobs.sh`)**: ✅
   - Fetches pinned Espressif `ESP8266_RTOS_SDK` v3.4 Call0 static archives (`libnet80211.a`, `libpp.a`, `libcore.a`, `libphy.a`, `librtc.a`, `libclk.a`, `libhal.a`) and `eagle.rom.addr.v6.ld` into gitignored `third_party/esp8266_wifi/`.
2. **ZenRTOS Wi-Fi OSI Adapter (`bsp/esp8266/wifi_osi.c`, `wifi_libc.c`, `wifi_heap.zc`, `wifi.zc`, `sdkconfig.h`, `link_wifi.ld`)**: ✅
   - Maps Espressif Wi-Fi tasks (`stack_depth` in 32-bit words), queues, semaphores, timers, WDEV NMI (`ETS_WDEV_INUM` via dedicated `_NMIExceptionVector` stack in `arch/xtensa/lx106/context.S`), and `FRC1`/GPIO IRQs onto ZenRTOS primitives.
   - Early `rtc_init()` / `rtc_init_clk()` / `base_gpio_init()` + `register_chipv6_phy()` with `esp_wifi_set_max_tx_power(20)` (+5 dBm PA cap for 3.3 V USB-UART LDO stability) and 32-bit word-aligned `memcpy()` for WDEV key-slot MMIO (`0x3FF21400`) and IRAM.
   - Custom `ZENH` dynamic heap (`_ebss .. 0x3FFFFF00`, ~35 KB DRAM) fits Wi-Fi MAC + WPA2 + `ZenNet` inside the 80 KB DRAM envelope.
3. **Pure Zen-C WPA2-PSK & Native `ZenNet` Protocols (`bsp/esp32c6/wifi_wpa2.zc`, `net/zen_net.zc`, `bsp/esp8266/wifi.zc`)**: ✅
   - Hardware-verified on ESP-01S (`/dev/ttyUSB0`): `wifi scan`, `wifi connect` (4-way EAPOL + PTK `CCMP` + GTK `TKIP`), DHCPv4 bound (`10.0.0.27`), ICMP `ping` (`10.0.0.1` 12 ms, `1.1.1.1` 17 ms), `dns example.com`, and `sntp` UTC sync (`2026-12-05`).
   - Added `wifi save` / `wifi join` (`ZenKV`), `wifi txpwr`, `net static`, `net dhcp`, `net arp`, and L2/net diagnostics via `make esp8266-wifi` and `make flash-esp8266-wifi`.

---

### Phase 5: End-to-End Hardware Verification, Full `ZenNet` Protocols & Test Guide ✅
**Goal:** Wire the full `ZenTCP` / `ZenMQTT` / `ZenWS` / `ZenMDNS` / `ZenHTTPD` (`POST /api/ota`) stack inside ESP-01S's 80 KB DRAM envelope and document verification in [`docs/TEST_GUIDE_ESP8266_ESP01S.md`](TEST_GUIDE_ESP8266_ESP01S.md):
- Sized `ZenTCP` (`3` sockets x `768 B` RX ring + `512 B` RTX pool), `ZenHTTPD` (`384`-word stack, `512 B` RX/TX, compact dashboard), `ZenNet` (`512 B` ICMP reply), `flash_hal.c` (`256 B` commit chunk), `SysTimer` (`384` words), and `Shell` (`640` words) cleanly for `RTOS_ARCH_XTENSA_LX106` (~`25 KB` pre-Wi-Fi `ZENH` heap, ~`9 KB` free after connect).
- Added streaming `POST /api/ota` (with optional `?apply=1` + `100 Continue`) to `net/zen_httpd.zc`, unified XIP `0xE9` + `0x10000` flash/OTA binary generation in `scripts/esp8266_load.py --image-only`, and wired `http`, `mqtt`, `ws`, `mdns`, `httpd`, and `ota fetch http` in `bsp/esp8266/wifi.zc`.
- Verified `ZenKV`/`ZenFS` persistence, Wi-Fi scan, WPA2-PSK, DHCPv4, `ping`, `dns`, and `sntp` on ESP-01S hardware, plus full host test suite (`31/31 PASS` including `POST /api/ota`) and cross-target builds (`esp8266`, `esp8266-wifi`, `esp32-wifi`, `esp32c6-wifi`).
- Full hardware checklist for HTTP GET, MQTT pub/sub, WebSocket echo, HTTP/WS dashboard + mDNS, and LAN `POST /api/ota` documented in [`docs/TEST_GUIDE_ESP8266_ESP01S.md`](TEST_GUIDE_ESP8266_ESP01S.md).
