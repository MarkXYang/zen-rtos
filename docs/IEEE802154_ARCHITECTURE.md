# ZenRTOS Native IEEE 802.15.4 & 6LoWPAN Architecture (`Zen154`)

This document describes the architecture, bare-metal ESP32-C6 `ZB_MAC` (`0x600A3000`) register driver, pure Zen-C IEEE 802.15.4-2015 MAC frame engine, and **RFC 6282 6LoWPAN** IPv6/UDP header compression layer for **Phase 13 (`Zen154`)** — completing ZenRTOS's **Tri-Radio (Wi-Fi 6 + BLE 5.3 + IEEE 802.15.4)** stack with **zero additional binary blobs**.

---

## 1. Layered Architecture Overview

Unlike Wi-Fi and BLE, the ESP32-C6's IEEE 802.15.4-2015 MAC/PHY subsystem (`0x600A3000`, 2.4 GHz O-QPSK 250 kbps, Channels `11–26`) is programmed directly via open memory-mapped registers while sharing `libphy.a` + `libbtbb.a` (already linked in ZenRTOS).

```mermaid
flowchart TD
    subgraph APP["Application & Shell (bsp/esp32c6/wifi.zc)"]
        SH["zensh> zbee init | edscan | sniff [sec] | tx <dst> <msg> | status"]
        BR["6LoWPAN-to-IPv6 / MQTTS Border Router Bridge"]
    end

    subgraph STACK["Pure Zen-C 802.15.4 & 6LoWPAN Stack (100% Static RAM)"]
        LOWPAN["RFC 6282 6LoWPAN Codec (ieee802154/zen_6lowpan.zc)\nLOWPAN_IPHC + LOWPAN_NHC (UDP)\n48-byte IPv6/UDP -> 7..11-byte Compressed Header"]
        MAC["IEEE 802.15.4-2015 MAC (ieee802154/zen_154.zc)\nData/Beacon/ACK Frame Encoder & Decoder\nITU-T CRC-16 FCS (0x1021), PAN/Short/EUI-64 Filter"]
    end

    subgraph HAL["Bare-Metal ZB_MAC HAL (bsp/esp32c6/zb_hal.c)"]
        REG["ESP32-C6 ZB_MAC @ 0x600A3000\nCMD (0x00) | CONF (0x04) | CHANNEL (0x48)\nED_CFG (0x54) | EVENT_STATUS (0x64)\nDMA_TX_ADDR (0xD0) | DMA_RX_ADDR (0xE0)"]
        CLK["MODEM_SYSCON ZB Clocks & Shared PHY/BTBB\nO-QPSK 250 kbps Channels 11..26 (2405..2480 MHz)"]
    end

    SH --> MAC
    BR --> LOWPAN
    LOWPAN --> MAC
    MAC --> REG
    REG --> CLK
```

---

## 2. ESP32-C6 `ZB_MAC` Hardware Register Map (`0x600A3000`)

| Offset | Register | Description |
|---|---|---|
| `0x00` | `CMD` | Hardware state machine command: `0x41` `TX_START`, `0x42` `RX_START`, `0x43` `CCA_TX_START`, `0x44` `ED_START`, `0x45` `STOP` |
| `0x04` | `CONF` | Bit 0 `AUTO_ACK_TX`, Bit 3 `AUTO_ACK_RX`, Bit 6 `COORDINATOR`, Bit 7 `PROMISCUOUS`, Bits `28..31` `MULTIPAN_MASK` |
| `0x08..0x14` | `MULTIPAN[0]` | `SHORT_ADDR` (`0x08`), `PAN_ID` (`0x0C`), `EXT_ADDR0/1` (`0x10..0x14` EUI-64) |
| `0x48` | `CHANNEL` | Frequency index `freq = (channel - 11) * 5 + 3` (`Ch 11 = 3` / 2405 MHz .. `Ch 26 = 78` / 2480 MHz) |
| `0x4C` | `TX_POWER` | TX power index (`0..15`) |
| `0x50` | `ED_DURATION` | Energy Detection scan duration in symbols (`16 us` per symbol) |
| `0x54` | `ED_CFG` | Bits `0..7` CCA threshold, Bit 13 `ED_SAMPLE_MODE`, Bits `16..23` signed `int8_t ed_rss` (dBm) |
| `0x60 / 0x64` | `EVENT_EN` / `EVENT_STATUS` | Bit 0 `TX_DONE`, Bit 1 `RX_DONE`, Bit 4 `RX_ABORT`, Bit 5 `TX_ABORT`, Bit 6 `ED_DONE` (W1C) |
| `0xD0 / 0xE0` | `DMA_TX_ADDR` / `DMA_RX_ADDR` | HP SRAM DMA buffer addresses (`[PHR_len(1), MPDU(N), FCS(2)]`) |
| `0x184` | `I154_VERSION` | Hardware IEEE 802.15.4 silicon revision |

---

## 3. Energy Detection Scan & Promiscuous Sniffer Sequence

```mermaid
sequenceDiagram
    participant User as zensh> CLI
    participant MAC as Zen154 (ieee802154/zen_154.zc)
    participant HAL as zb_hal.c (0x600A3000)
    participant RF as ESP32-C6 2.4 GHz O-QPSK PHY

    User->>MAC: zbee edscan
    loop Channels 11 .. 26 (2405 .. 2480 MHz)
        MAC->>HAL: zb_hal_ed_scan(ch, 200 symbols)
        HAL->>RF: Set CHANNEL = (ch-11)*5+3, ED_DURATION = 200
        HAL->>RF: CMD = 0x44 (ED_START)
        RF-->>HAL: EVENT_STATUS bit 6 (ED_DONE)
        HAL->>RF: Read signed ED_CFG.ed_rss (dBm)
        HAL-->>MAC: RSSI dBm
    end
    MAC-->>User: 16-channel 2.4 GHz spectrum bar chart (dBm)

    User->>MAC: zbee sniff 5
    MAC->>HAL: zb_hal_set_promiscuous(true) + CMD = 0x42 (RX_START)
    loop While within 5s window
        RF-->>HAL: DMA RX frame -> EVENT_STATUS bit 1 (RX_DONE)
        HAL-->>MAC: PSDU bytes + RSSI + LQI
        MAC->>MAC: Decode 802.15.4 FCF, Seq, PAN ID, Src/Dst Addr
        MAC-->>User: Print live Zigbee / Thread / 802.15.4 frame summary
    end
```

---

## 4. IEEE 802.15.4-2015 MAC & RFC 6282 6LoWPAN Frame Layout

### 4.1 802.15.4 Data Frame (Short Addressing, Intra-PAN)
```text
+0..1  FCF       : u16 = 0x8841 (Data, PAN ID Compression, 16-bit Dst & Src)
+2     SeqNum    : u8  = monotonic sequence number
+3..4  DstPAN    : u16 = little-endian PAN ID (e.g. 0xCAFE)
+5..6  DstShort  : u16 = little-endian destination (0xFFFF = broadcast)
+7..8  SrcShort  : u16 = little-endian source short address
+9..N  Payload   : up to 116 bytes (6LoWPAN packet or raw sensor telemetry)
+N..+2 FCS       : u16 = ITU-T CRC-16 (poly 0x1021, reflected 0x8408)
```

### 4.2 RFC 6282 `LOWPAN_IPHC` + `LOWPAN_NHC` Compression
IEEE 802.15.4 MTU is **127 bytes**, while an uncompressed IPv6 (40 B) + UDP (8 B) header consumes 48 bytes. `zen_6lowpan.zc` compresses link-local IPv6 (`fe80::ff:fe00:XXXX`) + UDP headers down to **9 bytes** (**81% header reduction!**):

```text
Uncompressed: [40 B IPv6 Header] [8 B UDP Header] [Payload]          (48 B overhead)
Compressed:   [2 B IPHC: 0x7E 0x33] [1 B HopLimit] [2 B Src16]
              [2 B Dst16] [1 B NHC: 0xF0] [2 B Sport] [2 B Dport]    (12 B overhead)
```

---

## 5. Verification Plan (`TEST 31`)

1. **ITU-T CRC-16 FCS Vector**: Verify `zen_154_crc16()` against standard `"123456789"` / 802.15.4 frame vectors.
2. **802.15.4 MAC Frame Round-Trip**: Build a Data frame (`PAN=0xCAFE`, `Src=0x1234`, `Dst=0x5678`, `"Zen154-Sensor"`), verify FCS + decode every field.
3. **RFC 6282 6LoWPAN IPHC + UDP NHC Round-Trip**: Compress a full 48-byte IPv6 link-local + UDP header + payload into 12 bytes + payload, decompress back into a 48-byte IPv6/UDP packet, and verify bit-exact equality!
