# ZenRTOS Next-Generation Roadmap (Phases 10–13)

This document outlines the architecture, ESP32-C6 hardware/ROM integration, flash memory layout, and phased implementation plan for the next four major subsystems in **ZenRTOS**:

1. **Phase 10 — `ZenKV` & `ZenFS`** ✅ *(Completed & Hardware-Verified — see [STORAGE_ARCHITECTURE.md](STORAGE_ARCHITECTURE.md))*: XIP-Safe Flash HAL, Wear-Leveled Key-Value NVS, Lightweight Flash Filesystem, and Saved Wi-Fi Reconnect.
2. **Phase 11 — `ZenSMP`** ✅ *(Completed & Hardware-Verified — see [BLE_SMP_ARCHITECTURE.md](BLE_SMP_ARCHITECTURE.md))*: BLE 5.3 Security Manager (L2CAP `CID 0x0006` LE Pairing, AES-CMAC, Hardware AES-CCM Link Encryption, and `ZenKV` Bond Persistence across Reset).
3. **Phase 12 — `ZenOTA`** ✅ *(Completed & Hardware-Verified — see [OTA_ARCHITECTURE.md](OTA_ARCHITECTURE.md))*: Zero-Brick Streaming Firmware Updates over HTTP & TLS 1.3 HTTPS with SHA-256 Verification and `.iram1` Atomic Slot B → Slot A Commit.
4. **Phase 13 — `Zen154`** ✅ *(Completed & Hardware-Verified — see [IEEE802154_ARCHITECTURE.md](IEEE802154_ARCHITECTURE.md))*: Bare-Metal IEEE 802.15.4-2015 Radio Driver (250 kbps O-QPSK Channels 11–26) + RFC 6282 6LoWPAN IPHC/UDP Compression.

All protocol, storage, security, and framing logic will follow ZenRTOS's core design rule: **100% freestanding Zen-C (`.zc`), 100% static RAM buffers (zero heap allocation), 0 compiler warnings across all 4 MCU targets, and deterministic Linux host unit tests.**

---

## System Architecture & Dependency Order

```mermaid
flowchart LR
    P10["Phase 10: ZenKV + ZenFS\n(SPI NOR Flash HAL, CRC-32 KV,\nSaved Wi-Fi & Configs)"]
    P11["Phase 11: ZenSMP\n(BLE 5.3 Pairing, AES-CMAC,\nLTK Bonding in ZenKV)"]
    P12["Phase 12: ZenOTA\n(HTTPS TLS 1.3 & Web OTA,\nSHA-256 Staging Slot B)"]
    P13["Phase 13: Zen154 + 6LoWPAN\n(IEEE 802.15.4 Ch 11-26,\nIPv6 Mesh Border Router)"]

    P10 --> P11
    P10 --> P12
    P12 --> P13
```

> [!TIP]
> **Why start with Phase 10 (`ZenKV` / Flash HAL)?**
> Persistent flash storage unlocks **saved Wi-Fi credentials** (auto-connect on boot + persisting BLE `wifi:<ssid>:<pass>` provisioning), **BLE LTK bond keys** (Phase 11), and **OTA boot metadata + staging sectors** (Phase 12).

---

## ESP32-C6 4 MB QSPI Flash Partition Map

Currently, `zen_rtos_esp32c6_wifi.bin` (Kernel + Wi-Fi 6 + IPv4/IPv6 + MQTT + WS + mDNS + HTTPD + TLS 1.3 + BLE 5.3) occupies **687 KB** (`0x000000 – 0x0AC000`), leaving **> 3.3 MB** of unused QSPI NOR flash on the Waveshare ESP32-C6-Pico:

| Flash Offset | Size | Region | Purpose |
|---|---|---|---|
| `0x000000 – 0x17FFFF` | **1,536 KB** | **Slot A (`Active XIP`)** | Direct-Boot XIP firmware (`0x42000000`), headroom for > 2x current image |
| `0x180000 – 0x2FFFFF` | **1,536 KB** | **Slot B (`OTA Staging`)** | Downloaded OTA firmware image; verified via SHA-256 before activation |
| `0x300000 – 0x3DFFFF` | **896 KB** | **`ZenFS` Partition** | Log-structured embedded filesystem for web assets, telemetry logs, and scripts |
| `0x3E0000 – 0x3FFFFF` | **128 KB** | **`ZenKV` (NVS A/B)** | Dual-bank (64 KB + 64 KB) wear-leveled key-value store with CRC-32 & atomic GC |

---

## Phase 10: Flash Storage, `ZenKV` NVS & `ZenFS`

### 10.1 Hardware Layer (`bsp/esp32c6/flash_hal.c` + Host Mock)
- Uses ESP32-C6 ROM functions already linked via `esp32c6.rom.ld` (`esp_rom_spiflash_unlock`, `esp_rom_spiflash_erase_sector`, `esp_rom_spiflash_write`, `esp_rom_spiflash_read`).
- Executes inside `.iram1` (HP SRAM) with interrupts masked (`rtos_irq_save()`), wrapping every erase/write in `Cache_Suspend_ICache()` → flash op → `Cache_Invalidate_Addr()` → `Cache_Resume_ICache()` so XIP instruction fetches from `0x42000000` never collide with SPI1 flash writes.
- Provides an identical RAM-backed 256 KB flash emulator in `tests/host/test_scheduler.c` (including simulated mid-write power loss).

### 10.2 `ZenKV` Wear-Leveled Key-Value Store (`storage/zen_kv.zc`)
- **Record Format**: `[magic: u16 (0x5A4B), flags: u8, klen: u8, vlen: u16, seq: u16, key[32], val[..256], crc32: u32]` (4-byte aligned).
- **Power-Loss Safety**: Append-only writes into the active 64 KB bank; when full, live keys are compacted to the standby 64 KB bank before erasing the old bank. Partial/corrupt tail records fail CRC-32 and are safely skipped on mount.
- **Built-in Integrations**:
  - `wifi save <ssid> <pass>` / `wifi autoconnect on` (auto-joins saved AP on boot).
  - BLE Wi-Fi provisioning (`wifi:<ssid>:<pass>` over NUS) persists credentials directly into `ZenKV`.
  - Shell commands: `kv set <k> <v>`, `kv get <k>`, `kv del <k>`, `kv list`, `kv stats`, `kv format`.

### 10.3 `ZenFS` Micro Flash Filesystem (`storage/zen_fs.zc`)
- Flat/path-prefix log-structured file store supporting up to 32 files across the 896 KB partition with 4 KB sector wear leveling and CRC-32 per chunk.
- Shell commands: `fs ls`, `fs write <name> <text>`, `fs cat <name>`, `fs rm <name>`, `fs df`.
- **Verification (`TEST 28`)**: Mount/format, KV overwrite/delete, sector full → automatic A/B garbage collection, simulated torn-write power-cut recovery, and `ZenFS` file read/write/delete.

---

## Phase 11: `ZenSMP` — BLE 5.3 Security Manager, Pairing & Bonding

### 11.1 Protocol Scope (`ble/zen_ble_smp.zc`)
- **L2CAP Fixed Channel `CID 0x0006`**: Implements SMP `Pairing Request (0x01)`, `Pairing Response (0x02)`, `Pairing Confirm (0x03)`, `Pairing Random (0x04)`, `Pairing Failed (0x05)`, `Encryption Information (0x06)`, `Master Identification (0x07)`, and `Identity Information (0x08)`.
- **Cryptographic Engine (Pure Zen-C)**:
  - Bluetooth Core Spec `e()` (AES-128), `c1()` confirm value generation, `s1()` STK derivation, and **RFC 4493 `AES-CMAC`** (`f4`, `f5`, `f6`, `g2` primitives for LE Secure Connections).
- **HCI LE Encryption Integration (`ble/zen_ble.zc`)**:
  - Handles `HCI_LE_Long_Term_Key_Request` (`0x3E` subevent `0x05`) → `LE_LTK_Request_Reply` (`0x201A`), `LE_Start_Encryption` (`0x2019`), and `Encryption_Change` (`0x08`).
- **Bond Persistence**: Saves peer `BD_ADDR` + `LTK` + `EDIV` + `Rand` + `IRK` in `ZenKV` (`ble_bond_0..3`) so bonded phones/Linux PCs reconnect and encrypt seamlessly across reboots.
- **Shell & Verification (`TEST 29`)**:
  - `ble pair`, `ble auth [open | encrypted]`, `ble bonds`, `ble unbond`.
  - `TEST 29`: Official Bluetooth Core Spec Vol 3 Part H cryptographic test vectors (`c1`, `s1`, `AES-CMAC`) + full SMP pairing and reconnect LTK encryption flow.

---

## Phase 12: `ZenOTA` — Secure Firmware Updates over HTTPS (TLS 1.3) & Web

### 12.1 Zero-Brick Architecture (`ota/zen_ota.zc` + `bsp/esp32c6/ota_boot.c`)
1. **Streaming Download to Staging Slot B (`0x180000`)**:
   - Streams firmware in 1 KB TCP/TLS chunks over `ZenTLS 1.3` (`https://<host>/<fw.bin>`) or LAN HTTP `POST /api/ota` (`zen_httpd.zc`), buffering 4 KB in static RAM before erasing/writing each 4 KB sector in Slot B.
   - Slot A (`0x000000`) is **never modified** during download — any network drop or power loss leaves the running firmware 100% intact.
2. **Cryptographic Verification**:
   - Validates ESP32-C6 Direct-Boot header (`0xAEDB041D` at `+0x00` and `+0x04`), image bounds (`<= 1.5 MB`), and full-image **SHA-256** digest (reusing `net/zen_tls_crypto.zc`) against the expected manifest hash before marking Slot B `VALID` in `ZenKV`.
3. **Atomic `.iram1` Commit & Reboot**:
   - Self-contained `.iram1` commit routine copies verified Slot B → Slot A (with progress indicator in `ZenKV` so even a power cut during copy resumes cleanly on boot) and triggers `LP_WDT` / `SYS_RESET` reboot into the new firmware.
- **Shell & Verification (`TEST 30`)**:
  - `ota status`, `ota fetch <https_url> [expected_sha256]`, `ota apply`.
  - `TEST 30`: Streaming chunked OTA write to mock flash Slot B, SHA-256 verification, tampered-byte rejection, and atomic slot commit.

---

## Phase 13: `Zen154` — Native IEEE 802.15.4 Radio & 6LoWPAN Border Router

### 13.1 Silicon Advantage on ESP32-C6 (Zero Extra Blobs!)
Unlike Wi-Fi and BLE, the ESP32-C6 **IEEE 802.15.4-2015 Subsystem** (`ZB_MAC` @ `0x600A3000`, 2.4 GHz O-QPSK 250 kbps, Channels 11–26) uses open register definitions and shares `libphy.a` + `libbtbb.a` + `libcoexist.a` (**already linked** in `zen_rtos_esp32c6_wifi.elf`). We can drive it directly from bare-metal C/Zen-C with **zero closed-source 802.15.4/Zigbee blobs**.

### 13.2 Phased Sub-Architecture
- **Phase 13A — Bare-Metal 802.15.4 PHY/MAC (`bsp/esp32c6/zb_hal.c` + `ieee802154/zen_154.zc`)**:
  - Enables `MODEM_SYSCON` ZB/IEEE802154 clocks & PLIC interrupt, configures channel (`11..26`), TX power, hardware CSMA/CA, hardware `Imm-ACK`, PAN ID (`0xCAFE`), 16-bit short address, and factory EUI-64 MAC.
  - Shell tools: `zbee init [chan] [pan_id] [short_addr]`, `zbee edscan` (Energy Detection spectrum scan across Ch 11–26), `zbee sniff [sec]` (live 802.15.4/Zigbee/Thread packet sniffer), `zbee tx <dst_short|0xFFFF> <msg>`.
- **Phase 13B — Pure Zen-C 6LoWPAN & Wi-Fi Border Router (`ieee802154/zen_6lowpan.zc`)**:
  - Implements **RFC 4944 / RFC 6282 6LoWPAN** IPHC + UDP NHC header compression/decompression, bridging 802.15.4 mesh packets directly into **`ZenNet6` (`net/zen_net6.zc`)** and **`ZenMQTT`**.
- **Verification (`TEST 31`)**:
  - IEEE 802.15.4-2015 MAC frame encoder/decoder, ITU-T CRC-16 FCS vector check, and RFC 6282 6LoWPAN IPv6/UDP header compression round-trip (`64-byte IPv6/UDP` ↔ `11-byte 6LoWPAN` header).

---

## Estimated Footprint Impact (`zen_rtos_esp32c6_wifi.bin`)

| Phase | Module(s) | Est. Flash (`XIP`) | Static RAM (`.bss`) | New Blobs |
|---|---|---|---|---|
| Baseline (Current) | Kernel + Wi-Fi 6 + ZenNet4/6 + TLS 1.3 + BLE 5.3 | `687 KB` | Static + `135 KB` radio heap free | — |
| **Phase 10** | `flash_hal.c` + `zen_kv.zc` + `zen_fs.zc` | `+8 KB` | `~1.5 KB` | None (ROM) |
| **Phase 11** | `zen_ble_smp.zc` (SMP + AES-CMAC + Bonding) | `+7 KB` | `~0.8 KB` | None |
| **Phase 12** | `zen_ota.zc` + `.iram1` committer + `/api/ota` | `+6 KB` | `~4.2 KB` (shared 4 KB sector buf) | None |
| **Phase 13** | `zb_hal.c` + `zen_154.zc` + `zen_6lowpan.zc` | `+12 KB` | `~2.5 KB` | None (`libbtbb` reused) |
| **Total (All 4)** | Complete Tri-Radio Secure IoT OS | **~720 KB** (< 48% of Slot A) | **~9 KB** | **0** |
