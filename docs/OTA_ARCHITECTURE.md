# ZenRTOS Secure Over-The-Air Update Architecture (`ZenOTA`)

This document describes the architecture, streaming HTTP/HTTPS TLS 1.3 downloader, cryptographic SHA-256 verification pipeline, and `.iram1` atomic Slot B → Slot A committer for **Phase 12 (`ZenOTA`)** on the **Waveshare ESP32-C6-Pico**.

---

## 1. Layered Architecture Overview

`ZenOTA` streams firmware binaries directly into **Staging Slot B (`0x180000 – 0x2FFFFF`, 1.5 MB)** using a single static 4 KB RAM sector buffer (**zero heap allocation**), leaving **Active XIP Slot A (`0x000000 – 0x17FFFF`) completely untouched** during download and verification.

```mermaid
flowchart TD
    subgraph APP["Shell & Management Layer (bsp/esp32c6/wifi.zc)"]
        SH["zensh> ota fetch <http|https> <host> <port> <path> [sha256]\nzensh> ota status | ota verify | ota apply"]
    end

    subgraph NET["ZenRTOS Pure Zen-C Transport"]
        TLS["ZenTLS 1.3 (net/zen_tls.zc)\nX25519 + ChaCha20-Poly1305"]
        TCP["ZenTCP (net/zen_tcp.zc)\nHTTP/1.1 Streaming Client"]
        SHA["FIPS 180-4 SHA-256 (net/zen_tls_crypto.zc)\nStreaming Digest Verification"]
    end

    subgraph OTA["ZenOTA Engine (ota/zen_ota.zc, 100% Static RAM)"]
        BUF["4 KB Static Sector Buffer\nDirect-Boot Magic Check (0xAEDB041D)\nBounds Check (64 B .. 1.5 MB)"]
        META["ZenKV NVS Metadata (storage/zen_kv.zc)\nota.size | ota.sha256 | ota.valid"]
    end

    subgraph HAL["XIP-Safe Flash HAL & Atomic Committer (bsp/esp32c6/flash_hal.c -> .iram1)"]
        STAGE["bsp_flash_erase_sector / bsp_flash_write\nWrites Only to Slot B (>= 0x180000)"]
        COMMIT["bsp_ota_commit_and_reboot() [.iram1 ONLY]\n1. Disable IRQs + Suspend ICache\n2. Copy Verified Slot B -> Slot A (4 KB sectors)\n3. esp_rom_software_reset_system() (0x40000090)"]
    end

    SH --> OTA
    OTA --> TLS
    OTA --> TCP
    OTA --> SHA
    OTA --> BUF
    OTA --> META
    BUF --> STAGE
    OTA --> COMMIT
```

---

## 2. Flash Slot Layout & Zero-Brick Safety Model

| Flash Address | Size | Role | Touched During Download? | Touched During `ota apply`? |
|---|---|---|---|---|
| `0x000000 – 0x17FFFF` | **1,536 KB** | **Slot A (Active XIP)** | **NEVER** (hardware-guarded) | **Only after full SHA-256 + magic verify** |
| `0x180000 – 0x2FFFFF` | **1,536 KB** | **Slot B (OTA Staging)** | Sector-by-sector streaming write | Read-only source for `.iram1` copy |
| `0x300000 – 0x3DFFFF` | **896 KB** | **`ZenFS` Partition** | Untouched | Untouched |
| `0x3E0000 – 0x3FFFFF` | **128 KB** | **`ZenKV` NVS** | Stores `ota.size`, `ota.sha256` | Preserved across firmware upgrades! |

### Failure Modes & Guarantees
1. **Wi-Fi Drop / Server Reset Mid-Download**: Slot A is untouched; `ota.valid` is not set; device continues running normally.
2. **Corrupt / Tampered Firmware Binary**: Direct-Boot magic (`0xAEDB041D` at offsets `+0x00` and `+0x04`) or full-image **SHA-256** mismatch rejects the image immediately before `ota.valid` is ever marked.
3. **Double-Verify Before Commit**: `ota apply` re-reads all of Slot B from NOR flash and recomputes SHA-256 from scratch immediately before entering the `.iram1` committer.
4. **No XIP Fetch During Slot A Overwrite**: `bsp_ota_commit_and_reboot()` runs 100% from HP SRAM (`.iram1`) with interrupts masked and ICache suspended, calling only ESP32-C6 Mask ROM routines (`esp_rom_spiflash_read`, `esp_rom_spiflash_erase_sector`, `esp_rom_spiflash_write`, and `software_reset`), never returning to Flash XIP.

---

## 3. Streaming OTA Fetch, Verify & Commit Sequence

```mermaid
sequenceDiagram
    participant User as zensh> CLI
    participant OTA as ZenOTA (ota/zen_ota.zc)
    participant Net as ZenTCP / ZenTLS 1.3
    participant SlotB as Flash Slot B (0x180000)
    participant IRAM as bsp_ota_commit_and_reboot (.iram1)
    participant SlotA as Flash Slot A (0x000000)

    User->>OTA: ota fetch https host 443 /fw.bin <expected_sha256>
    OTA->>Net: Connect (TCP or TLS 1.3) + GET /fw.bin HTTP/1.1
    Net-->>OTA: HTTP/1.1 200 OK (Content-Length: N)
    OTA->>OTA: Parse headers, init SHA-256, verify N <= 1.5 MB
    loop Stream body in chunks into 4 KB sector buffer
        Net-->>OTA: Body bytes
        OTA->>OTA: Update SHA-256 + check 0xAEDB041D magic on sector 0
        OTA->>SlotB: Erase 4 KB sector + Write 4 KB
    end
    OTA->>OTA: Finalize SHA-256 & compare with expected_sha256
    alt Hash or Magic Mismatch
        OTA-->>User: OTA REJECTED (Slot A untouched)
    else Verified OK
        OTA->>OTA: Save ota.size + ota.sha256 + ota.valid=1 in ZenKV
        OTA-->>User: Staged & Verified! Run 'ota apply' to install & reboot.
    end

    User->>OTA: ota apply
    OTA->>SlotB: Re-read full image & re-verify SHA-256 + magic
    OTA->>IRAM: bsp_ota_commit_and_reboot(size)
    IRAM->>IRAM: csrrci mstatus, 8 + Cache_Suspend_ICache()
    loop For each 4 KB sector (0 .. size)
        IRAM->>SlotB: esp_rom_spiflash_read(0x180000 + off, ram_4k, 4096)
        IRAM->>SlotA: esp_rom_spiflash_erase_sector(off / 4096)
        IRAM->>SlotA: esp_rom_spiflash_write(off, ram_4k, 4096)
    end
    IRAM->>IRAM: software_reset() -> Reboot into new Slot A firmware!
```

---

## 4. Verification Plan (`TEST 30`)

1. **Streaming Write + SHA-256 Verification**:
   - Build a synthetic 12 KB Direct-Boot image (valid `0xAEDB041D` header at `+0x00`/`+0x04`), stream it in irregular chunk sizes (e.g., 513 B, 1024 B, 777 B) via `zen_ota_begin()` / `zen_ota_write()` / `zen_ota_finish()` into mock Slot B (`0x180000`).
   - Verify computed SHA-256 matches `zen_sha256()` byte-for-byte, `ota.valid == 1` persisted in `ZenKV`, and `zen_ota_verify_staged()` succeeds.
2. **Security & Corruption Rejection**:
   - Verify invalid Direct-Boot magic is rejected.
   - Verify expected SHA-256 mismatch is rejected.
   - Flip 1 bit in mock Slot B flash → verify `zen_ota_verify_staged()` and `zen_ota_apply()` refuse to commit!
3. **Atomic Commit**:
   - Call `zen_ota_apply()` on valid staged image → verify mock `bsp_ota_commit_and_reboot()` copies the exact 12 KB image into mock Slot A!
