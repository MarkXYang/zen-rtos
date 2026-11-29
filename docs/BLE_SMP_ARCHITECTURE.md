# ZenRTOS BLE 5.3 Security Manager Architecture (`ZenSMP`)

This document describes the architecture, cryptographic primitives, L2CAP `CID 0x0006` state machine, HCI LE link encryption integration, and `ZenKV` bond persistence design for **Phase 11 (`ZenSMP`)** of **ZenRTOS**.

---

## 1. Layered Architecture Overview

`ZenSMP` runs directly on L2CAP fixed channel **`CID 0x0006`** alongside `ZenBLE`'s GATT server/client (`CID 0x0004`), reusing our pure freestanding **Zen-C** AES-128 cipher and persisting bonded peer keys into **Phase 10 `ZenKV` NVS** (`0x3E0000..0x3FFFFF`) with **zero heap allocation**.

```mermaid
flowchart TD
    subgraph APP["Application & Shell (bsp/esp32c6/wifi.zc)"]
        SH["zensh> ble bonds | ble unbond | ble auth [open|enc] | ble status"]
        GATT["GATT / NUS Access Control\nEnforce ATT_ERR_INSUFFICIENT_ENC (0x0F)\nwhen Encrypted Mode is Enabled"]
    end

    subgraph HOST["ZenBLE Host Stack (Pure Zen-C, 100% Static RAM)"]
        MUX["L2CAP Fixed-Channel Demux (ble/zen_ble_gatt.zc)\nCID 0x0004 -> ATT/GATT\nCID 0x0006 -> ZenSMP"]
        SMP["ZenSMP Engine (ble/zen_ble_smp.zc)\nPairing Req/Rsp, Confirm/Random, Key Dist\nBluetooth Core Spec e(), c1(), s1(), AES-CMAC"]
        GAP["ZenBLE HCI / GAP (ble/zen_ble.zc)\nHCI Encryption Change (0x08)\nHCI LE LTK Request (0x3E sub 0x05)\nHCI LE LTK Request Reply (0x201A) / Neg (0x201B)"]
    end

    subgraph STORE["Persistent Flash Storage (Phase 10)"]
        KV["ZenKV Dual-Bank NVS (storage/zen_kv.zc)\nKeys: ble.b0 .. ble.b3 (Peer Addr, LTK, EDIV, Rand)"]
    end

    subgraph CTRL["ESP32-C6 BLE 5.3 Controller"]
        VHCI["bsp/esp32c6/ble_osi.c + libble_app.a\nHardware AES-CCM Link-Layer Encryption"]
    end

    SH --> SMP
    GATT --> MUX
    MUX --> SMP
    SMP --> GAP
    SMP --> KV
    GAP --> VHCI
```

---

## 2. Cryptographic Primitives (`ble/zen_ble_smp.zc`)

All cryptographic functions are implemented in pure freestanding Zen-C with **zero external libraries** and verified against official **Bluetooth Core Spec Vol 3, Part H** and **RFC 4493** test vectors (`TEST 29`):

| Function | Spec Reference | Definition | Purpose |
|---|---|---|---|
| `smp_aes128_enc(k, in, out)` | FIPS 197 | Standard 10-round AES-128 ECB | Core block cipher |
| `smp_e(key, data, out)` | BT Core Vol 3 Pt H §2.2.1 | `AES-128(key_be, data_be)` (with BLE little-endian ↔ big-endian byte reversal) | Security function `e()` |
| `smp_c1(k, r, preq, pres, iat, ia, rat, ra, out)` | BT Core Vol 3 Pt H §2.2.3 | `e(k, e(k, r ⊕ p1) ⊕ p2)` | Pairing Confirm value |
| `smp_s1(k, r1, r2, out)` | BT Core Vol 3 Pt H §2.2.4 | `e(k, r1[0..7] \|\| r2[0..7])` | Short-Term Key (`STK`) derivation |
| `smp_aes_cmac(key, msg, len, out)` | RFC 4493 / BT §2.2.5 | Subkey `K1`/`K2` + CBC-MAC over AES-128 | Foundation for LESC (`f4`/`f5`/`f6`/`g2`) & signed writes |

> **Byte-Order Convention (Critical in BLE SMP):**
> On-air SMP PDUs carry 128-bit values (`Mconfirm`, `Mrand`, `Sconfirm`, `Srand`, `LTK`) in **little-endian** order (`octet[0]` = LSB), while FIPS 197 AES-128 operates in **big-endian** order (`octet[0]` = MSB). `smp_e()` handles the exact 16-byte reversal cleanly at the boundary so every higher-level function matches the Bluetooth Core Specification byte-for-byte.

---

## 3. LE Pairing, Link Encryption & Key Distribution Sequence

When a Central (Linux BlueZ `bluetoothctl pair 40:4C:CA:53:A2:A6` or a phone) initiates pairing with `ZenRTOS-C6` (Peripheral, `NoInputNoOutput` Just Works, `Bonding=1`):

```mermaid
sequenceDiagram
    participant C as Central (BlueZ / Phone)
    participant SMP as ZenSMP (CID 0x0006)
    participant HCI as ESP32-C6 BLE 5.3 LL
    participant KV as ZenKV NVS (Flash)

    C->>SMP: 0x01 Pairing Request (preq: IO, OOB, AuthReq, MaxKeySz, Init/Resp KeyDist)
    SMP-->>C: 0x02 Pairing Response (pres: NoInputNoOutput, Bonding=1, RespKeyDist=EncKey)
    C->>SMP: 0x03 Pairing Confirm (Mconfirm)
    SMP->>SMP: Generate Srand (16 B), compute Sconfirm = c1(TK=0, Srand, preq, pres, ...)
    SMP-->>C: 0x03 Pairing Confirm (Sconfirm)
    C->>SMP: 0x04 Pairing Random (Mrand)
    SMP->>SMP: Verify c1(TK=0, Mrand, ...) == Mconfirm
    alt Confirm Mismatch
        SMP-->>C: 0x05 Pairing Failed (0x04 Confirm Value Failed)
    else Confirm Matches
        SMP-->>C: 0x04 Pairing Random (Srand)
        SMP->>SMP: Derive STK = s1(TK=0, Srand, Mrand)
        C->>HCI: LL_ENC_REQ (EDIV=0, Rand=0)
        HCI->>SMP: HCI LE Long Term Key Request (0x3E sub 0x05, EDIV=0, Rand=0)
        SMP->>HCI: HCI LE LTK Request Reply (0x201A, key = STK)
        HCI->>C: LL_ENC_RSP + LL_START_ENC_REQ (Hardware AES-CCM Active)
        HCI->>SMP: HCI Encryption Change (0x08, Enabled=1)
        SMP->>SMP: Generate 128-bit LTK + EDIV + Rand
        SMP-->>C: 0x06 Encryption Information (LTK) [over encrypted link]
        SMP-->>C: 0x07 Master Identification (EDIV, Rand) [over encrypted link]
        SMP->>KV: Persist Bond Record ("ble.b0" -> Peer Addr, LTK, EDIV, Rand)
    end
```

### Reconnect Re-Encryption Flow (After Reboot)
When a previously bonded peer reconnects after an ESP32-C6 power cycle:
1. Central sends `LL_ENC_REQ` with the stored `(EDIV, Rand)`.
2. ESP32-C6 Controller fires `HCI LE Long Term Key Request (0x3E, sub 0x05)`.
3. `ZenSMP` looks up `(Peer BD_ADDR, EDIV, Rand)` in its 4-slot bond table (auto-loaded from `ZenKV` NVS on init!).
4. If found, `ZenSMP` replies with `HCI LE LTK Request Reply (0x201A)` containing the saved 128-bit `LTK` → hardware AES-CCM link encryption resumes immediately without re-pairing!
5. If not found, `ZenSMP` replies with `HCI LE LTK Request Negative Reply (0x201B)`.

---

## 4. `ZenKV` Persistent Bond Record Format

Up to **4 bonded peers** (`ble.b0` .. `ble.b3`) are persisted in `ZenKV` NVS as fixed 36-byte binary blobs:

```text
+0x00  valid     : u8     = 0x01
+0x01  addr_type : u8     = 0 (Public) | 1 (Random)
+0x02  peer_addr : u8[6]  = Peer BD_ADDR (MSB-first)
+0x08  ediv      : u16    = Little-endian EDIV
+0x0A  pad       : u16    = 0x0000
+0x0C  rand      : u8[8]  = 64-bit Rand (LE)
+0x14  ltk       : u8[16] = 128-bit Long-Term Key (LE)
Total = 36 bytes per bond (CRC-32 protected by ZenKV!)
```

---

## 5. GATT Security Enforcement (`ble auth`)

- **`ble auth open`** *(default)*: Allows unencrypted GATT reads/writes for quick testing.
- **`ble auth enc`**: Requires an active hardware-encrypted link (`zen_ble_is_encrypted() == true`) before permitting writes to NUS RX (`0x000F`) or CCCD (`0x0012`); unencrypted writes receive `ATT_ERR_INSUFFICIENT_ENC (0x0F)`, automatically triggering pairing on phones and Linux BlueZ!

---

## 6. Verification Plan (`TEST 29`)

1. **Bluetooth Core Spec Vol 3 Part H Crypto Vectors**:
   - Verify `zen_ble_smp_c1()` against Core Spec §D.2 (`c1` sample data).
   - Verify `zen_ble_smp_s1()` against Core Spec §D.3 (`s1` sample data).
   - Verify `zen_ble_smp_aes_cmac()` against **RFC 4493** Test Vectors (0-byte, 16-byte, 40-byte messages).
2. **Full SMP Pairing State Machine + HCI Encryption**:
   - Drive `Pairing Request` → `Pairing Response` → `Confirm` → `Random` → `HCI LE LTK Request (EDIV=0)` → `HCI LE LTK Reply (STK)` → `HCI Encryption Change (1)` → `Encryption Info (LTK)` + `Master ID (EDIV, Rand)`.
3. **Bond Persistence Across Reboot**:
   - Verify bond is saved in `ZenKV`, reload bond table from mock flash (`zen_ble_smp_init()`), simulate reconnect `HCI LE LTK Request (EDIV, Rand)`, and verify `ZenSMP` replies with the exact saved 128-bit `LTK`!
