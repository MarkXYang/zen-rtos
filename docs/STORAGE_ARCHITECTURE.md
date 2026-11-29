# ZenRTOS Flash Storage Architecture (`ZenKV` & `ZenFS`)

This document describes the architecture, on-flash binary formats, XIP-safe SPI NOR Flash HAL, power-loss recovery model, and sequence flows for **Phase 10** of **ZenRTOS** on the **Waveshare ESP32-C6-Pico (4 MB QSPI NOR Flash)**.

---

## 1. Layered Architecture Overview

ZenRTOS separates hardware flash safety (`.iram1` C HAL) from the storage engines (`ZenKV` & `ZenFS`, written in **100% pure freestanding Zen-C** with **zero heap allocation**). The identical `bsp_flash_*` interface is backed by ESP32-C6 ROM on hardware and a bit-accurate NOR emulator (`dst[i] &= src[i]`) in the Linux host test suite (`TEST 28`).

```mermaid
flowchart TD
    subgraph APP["Application & Shell Layer (bsp/esp32c6/wifi.zc)"]
        SH["zensh> kv | fs | wifi save | wifi connect"]
        BLE["BLE NUS Wi-Fi Provisioning (ble prov)"]
        SMP["Future: Phase 11 BLE LTK Bonds & Phase 12 OTA Meta"]
    end

    subgraph STORAGE["Pure Zen-C Storage Engines (100% Static RAM, Zero Heap)"]
        KV["ZenKV (storage/zen_kv.zc)\nDual-Bank Append-Only NVS\n32-Key RAM Index + IEEE CRC-32\nAutomatic A/B Bank Compaction"]
        FS["ZenFS (storage/zen_fs.zc)\n32 x 4 KB Sector Filesystem\nPayload-First Power-Safe Commits\nFull Header + Payload CRC-32"]
    end

    subgraph HAL["XIP-Safe Flash HAL (bsp/esp32c6/flash_hal.c -> .iram1)"]
        GUARD["Bounds & Alignment Guard\nProtects Active XIP Slot A < 0x180000\n256 B Stack RAM Staging Buffer"]
        IRAM["IRAM Critical Section\ncsrrci mstatus, 8 -> Cache_Suspend_ICache()\nesp_rom_spiflash_config_param(4 MB) + unlock\nesp_rom_spiflash_erase / write / read\nCache_Resume_ICache() -> csrsi mstatus, 8"]
    end

    subgraph HW["ESP32-C6 Hardware / Host Test"]
        ROM["ESP32-C6 Mask ROM (0x40000144..0x4000069C)\nSPI1 Controller -> 4 MB QSPI NOR Flash"]
        EMU["Host Test Emulator (tests/host/test_scheduler.c)\n1 MB RAM NOR Model (AND-only writes)"]
    end

    SH --> KV
    SH --> FS
    BLE --> KV
    SMP --> KV
    KV --> GUARD
    FS --> GUARD
    GUARD --> IRAM
    IRAM --> ROM
    GUARD -. "RT-Host Test Build" .-> EMU
```

---

## 2. 4 MB QSPI NOR Flash Partition Map

The Waveshare ESP32-C6-Pico ships with a 4 MB QSPI NOR flash mapped to `0x42000000` in Direct-Boot XIP mode. The active firmware currently occupies **700 KB**, leaving **> 3.3 MB** for OTA staging and persistent storage:

| Flash Address | Size | Partition | Write-Guard | Description |
|---|---|---|---|---|
| `0x000000 – 0x17FFFF` | `1,536 KB` | **Slot A (Active XIP)** | **Protected (RO)** | Active Direct-Boot firmware (`0xAEDB041D` header @ `0x000000`) |
| `0x180000 – 0x2FFFFF` | `1,536 KB` | **Slot B (OTA Staging)** | RW (`>= 0x180000`) | Reserved for Phase 12 HTTPS/Web OTA staging & SHA-256 verification |
| `0x300000 – 0x31FFFF` | `128 KB` | **`ZenFS` Active Slots** | RW | 32 file slots × 4 KB erase sector (up to 4,032 B payload/file) |
| `0x320000 – 0x3DFFFF` | `768 KB` | **`ZenFS` Expansion** | RW | Reserved for future multi-sector / large asset expansion |
| `0x3E0000 – 0x3EFFFF` | `64 KB` | **`ZenKV` Bank 0** | RW | 16 × 4 KB sectors (Dual-bank A/B wear-leveling) |
| `0x3F0000 – 0x3FFFFF` | `64 KB` | **`ZenKV` Bank 1** | RW | 16 × 4 KB sectors (Standby / compaction target bank) |

---

## 3. XIP-Safe `.iram1` Flash HAL Design (`bsp/esp32c6/flash_hal.c`)

When the CPU executes instructions from Flash XIP (`0x42000000`), any SPI1 erase or program command takes over the flash bus. If an instruction cache miss or ISR fetch hits `0x42000000` while SPI1 is busy, the chip faults.

### Key Safety Mechanisms
1. **`.iram1` Placement (`__attribute__((section(".iram1"), noinline))`)**: All critical wrappers (`flash_ensure_config_iram`, `flash_erase_sector_iram`, `flash_write_chunk_iram`, `flash_read_chunk_iram`) execute exclusively from HP SRAM (`0x40800000`).
2. **Inline RISC-V IRQ Masking**: Uses `csrrci %0, mstatus, 8` and `csrsi mstatus, 8` directly inside `.iram1` so no Flash-resident kernel helper is ever called while ICache is suspended.
3. **256-Byte Stack RAM Staging**: Before suspending ICache, `bsp_flash_write()` copies up to 256 bytes from `src` (which may reside in Flash `.rodata`, e.g., string literals like `"wifi.ssid"`) into a 4-byte aligned HP SRAM stack buffer (`uint32_t tmp[64]`), padding any tail bytes with `0xFF`.
4. **4 MB ROM Geometry Init**: On first flash operation, `esp_rom_spiflash_config_param(0, 4 MB, 64 KB, 4 KB, 256 B, 0xFFFF)` overrides the ESP32-C6 ROM's default 2 MB `g_rom_flashchip.chip_size` so addresses `0x200000..0x3FFFFF` are fully accessible.
5. **Hardware Slot A Guard**: Any erase/write with `addr < 0x180000` or `addr + len > 0x400000` is rejected with `-1`.

```mermaid
sequenceDiagram
    participant Caller as ZenKV / ZenFS (Flash XIP)
    participant HAL as bsp_flash_write (XIP -> RAM Stage)
    participant IRAM as flash_write_chunk_iram (.iram1)
    participant ROM as ESP32-C6 Mask ROM (SPI1)

    Caller->>HAL: bsp_flash_write(0x3E0010, src, len)
    HAL->>HAL: Check addr >= 0x180000 & 4B aligned
    HAL->>HAL: Copy <=256 B from src (.rodata/RAM) to HP SRAM stack tmp[64]
    HAL->>IRAM: Call .iram1 wrapper (HP SRAM)
    IRAM->>IRAM: csrrci mstatus, 8 (Disable IRQs)
    IRAM->>ROM: Cache_Suspend_ICache()
    opt First Flash Access
        IRAM->>ROM: esp_rom_spiflash_config_param(4 MB)
        IRAM->>ROM: esp_rom_spiflash_unlock()
    end
    IRAM->>ROM: esp_rom_spiflash_write(addr, tmp, aligned_len)
    ROM-->>IRAM: 0 (OK)
    IRAM->>ROM: Cache_Resume_ICache(saved_state)
    IRAM->>IRAM: csrsi mstatus, 8 (Restore IRQs)
    IRAM-->>HAL: 0 (OK)
    HAL-->>Caller: 0 (OK)
```

---

## 4. `ZenKV` Dual-Bank Wear-Leveled NVS Design (`storage/zen_kv.zc`)

### 4.1 On-Flash Binary Layout

**Bank Header (16 bytes @ Bank Offset `0x0000`):**
```text
+0x00  magic   : u32 = 0x5A4B5631 ("ZKV1")
+0x04  gen     : u32 = monotonic generation (1, 2, 3, ...)
+0x08  reserved: u32 = 0x00000000
+0x0C  hdr_crc : u32 = IEEE CRC-32(bytes 0x00..0x0B)
```

**Append-Only Record (4-byte aligned, starting at Bank Offset `0x0010`):**
```text
+0x00       rec_magic : u16 = 0x5A4B ("ZK")  [0xFFFF = erased end-of-log]
+0x02       flags     : u8  = 0x01 (SET) | 0x02 (DELETE tombstone)
+0x03       klen      : u8  = 1..31
+0x04       vlen      : u16 = 0..256
+0x06       pad       : u16 = 0x0000
+0x08       key       : u8[klen]
+0x08+klen  val       : u8[vlen]
...         align_pad : 0xFF bytes to 4-byte boundary
+rsz-4      crc32     : u32 = IEEE CRC-32(bytes 0x00..rsz-5)
```

### 4.2 Mount, Torn-Write Recovery & A/B Compaction Flowchart

```mermaid
flowchart TD
    START(["zen_kv_init() on Boot"]) --> CHK["Read & Verify CRC-32 of\nBank 0 (0x3E0000) & Bank 1 (0x3F0000)"]
    CHK --> BOTH{"Any valid\nbank header?"}
    BOTH -- "No (Blank Flash)" --> FMT["zen_kv_format()\nErase Bank 0 & 1\nWrite Bank 0 Header (gen=1)"]
    BOTH -- "Yes" --> PICK["Select Valid Bank with\nHighest Generation (gen)"]
    PICK --> SCAN["Scan Records Linearly\nfrom Offset 0x0010"]
    SCAN --> EOF{"rec_magic == 0xFFFF?"}
    EOF -- "Yes" --> DONE(["Mount Complete\nRAM Index Ready (g_kv_tbl[32])"])
    EOF -- "No" --> CRC{"Header Valid &\nIEEE CRC-32 Match?"}
    CRC -- "No (Torn Power-Cut)" --> SKIP["Skip Corrupt Record\nPreserve All Prior Valid Keys"] --> SCAN
    CRC -- "Yes" --> TYPE{"flags == SET or DEL?"}
    TYPE -- "SET (0x01)" --> UPS["Upsert key -> (val_addr, vlen)\nin Static RAM Index"] --> SCAN
    TYPE -- "DEL (0x02)" --> REM["Mark Key Invalid\nin Static RAM Index"] --> SCAN
    FMT --> DONE
```

### 4.3 Atomic Wear-Leveled A/B Compaction Sequence
When `g_kv_cursor + rsz > 65,536 B`, `kv_compact()` migrates only live keys to the standby bank without ever risking data loss:

```mermaid
sequenceDiagram
    participant App as zen_kv_set()
    participant KV as kv_compact()
    participant B0 as Active Bank (e.g. Bank 0, gen=N)
    participant B1 as Standby Bank (e.g. Bank 1)

    App->>KV: Active bank full (cursor + rsz > 64 KB)
    KV->>B1: Erase all 16 sectors (0x3F0000..0x3FFFFF)
    loop For each valid key in g_kv_tbl[0..31]
        KV->>B0: bsp_flash_read(old_val_addr, vbuf, vlen)
        KV->>B1: Append SET record + CRC-32 at new_cursor
    end
    Note over B0,B1: If power fails before header commit, Bank 0 (gen=N) is still intact!
    KV->>B1: Write Bank Header ("ZKV1", gen=N+1, hdr_crc)
    Note over B0,B1: Bank 1 (gen=N+1) is now atomically the highest valid generation!
    KV->>B0: Erase old Bank 0 (16 sectors)
    KV-->>App: Compaction complete (active_bank=1, gen=N+1)
```

---

## 5. `ZenFS` Sector Filesystem Design (`storage/zen_fs.zc`)

`ZenFS` provides 32 fixed 4 KB file slots (`0x300000 .. 0x31FFFF`, up to 4,032 bytes per file) with zero fragmentation and payload-before-header power safety:

**Sector Layout (4,096 bytes per slot):**
```text
+0x00  magic    : u32 = 0x5A465331 ("ZFS1")
+0x04  size     : u32 = 0..4032
+0x08  crc32    : u32 = IEEE CRC-32(name[48] || payload[size])
+0x0C  name     : char[48] (null-terminated filename)
+0x3C  reserved : u32 = 0x00000000
+0x40  payload  : u8[size] (written BEFORE the 64-byte header!)
```

### Write Commit Sequence (Power-Loss Safe)
1. Locate existing slot for `name` (overwrite) or first free slot (`0..31`).
2. Erase the 4 KB sector (`magic` becomes `0xFFFFFFFF`).
3. Compute `crc32` over `name[48]` + `payload[size]`.
4. **Write `payload` first** at `sector_addr + 0x40`. (If power fails here, `magic` is still `0xFFFFFFFF`, so the incomplete file is ignored on reboot.)
5. **Write 64-byte header last** at `sector_addr + 0x00` to commit the file atomically.

---

## 6. Verification & Footprint Summary

- **Host Unit Test (`TEST 28` in [tests/host/test_scheduler.c](file:///home/mark/projects/zen-rtos/tests/host/test_scheduler.c))**:
  - Real NOR bit-AND flash emulator (`0x300000..0x3FFFFF`).
  - Verified blank auto-format, set/overwrite/delete + remount persistence, simulated mid-write torn record CRC-32 rejection, 320-write Bank 0 → Bank 1 compaction (`gen=1 -> 2`), and `ZenFS` CRUD + 1-bit flip CRC-32 corruption rejection.
- **Hardware Verification (Waveshare ESP32-C6-Pico)**:
  - Verified live `kv set` / `kv list` / `kv stats`, `fs write` / `fs cat`, and `wifi save` → hardware **RESET** → full persistence & `wifi connect` reconnect.
- **Flash Overhead**: `+13 KB` total (`build/zen_rtos_esp32c6_wifi.bin` = **700 KB**, 0 warnings across all 4 MCU targets, **28/28** host unit tests passing).
