# ESP32-C6 Bluetooth Low Energy (BLE 5.3) Plan for ZenRTOS

> [!NOTE]
> **Status: COMPLETED & HARDWARE-VERIFIED (Phases B1–B4)**
> - **Phase B1**: `libble_app.a` VHCI + NPL OSI bridge (`bsp/esp32c6/ble_osi.c`) — verified live (`HCI Reset`, `BD_ADDR`).
> - **Phase B2**: Pure Zen-C HCI + GAP Scanner & Connectable Peripheral Advertiser (`ble/zen_ble.zc`, `TEST 25`) — verified live (`ble scan 5`, `ble adv on`).
> - **Phase B3**: Pure Zen-C L2CAP + ATT + GATT Server + Nordic UART Service + BLE Wi-Fi Provisioning (`ble/zen_ble_gatt.zc`, `TEST 26`) — verified live with Linux BlueZ (`MTU=247`, full GATT discovery, NUS RX/TX notifications).
> - **Phase B4**: Pure Zen-C GAP Central + ATT/GATT Client + Concurrent Wi-Fi/TLS 1.3 MQTTS BLE-to-Cloud Gateway (`TEST 27`) — verified live against Linux BlueZ & `broker.emqx.io:8883` (`135 KB` radio heap free, `687 KB` flash image).

This document defines the architecture, hardware constraints, memory budget, and phased implementation plan for adding native **Bluetooth Low Energy (BLE 5.0 / 5.3)** support to **ZenRTOS** on the **Waveshare ESP32-C6-Pico** — running concurrently alongside our existing Wi-Fi 6, Dual-Stack IPv4/IPv6, HTTP/WS Dashboard, MQTT, and TLS 1.3 stacks.

---

## 1. Silicon Capabilities: Classic BT vs. BLE 5.3 on ESP32-C6

> [!IMPORTANT]
> **Hardware Reality (ESP32-C6 Radio Silicon):**
> Like the ESP32-C3, ESP32-S3, and ESP32-H2, the **ESP32-C6 integrates a Bluetooth Low Energy (BLE 5.0 / 5.3) radio ONLY** (`1M PHY`, `2M High-Speed PHY`, and `Coded PHY` Long-Range). It **does not contain Classic Bluetooth (`BR/EDR`, `SPP`, `A2DP`) silicon** (only the original 2016 Xtensa ESP32 had BR/EDR).
>
> On ESP32-C6, wireless serial streaming, device provisioning, sensor telemetry, and phone/browser connectivity are all implemented over **BLE GATT** (such as the **Nordic UART Service `NUS`**, custom GATT services, and **Web Bluetooth**).

---

## 2. Architecture: Blob Controller + 100% Pure Zen-C BLE Host (`ZenBLE`)

Following the exact architectural pattern that succeeded for ZenRTOS Wi-Fi + `ZenNet`, we split Bluetooth cleanly at the standard **Bluetooth HCI (Host Controller Interface)** boundary:

1. **Lower Layer — ESP32-C6 BLE Link-Layer Controller (`libble_app.a` + `bsp/esp32c6/ble_osi.c`)**:
   - Uses Espressif's prebuilt RISC-V BLE 5.3 Link-Layer archive (`espressif/esp32c6-bt-lib` @ `b86a06d3`, matching our `esp-idf v5.3.2` pin) plus `libbtbb.a`, `libphy.a`, and `libcoexist.a` (**already fetched and linked** in `third_party/esp32c6_wifi/lib/`).
   - Exposes a clean in-memory **Virtual HCI (VHCI)** byte pipe (`H4` packets: `0x01` HCI Command, `0x02` ACL Data, `0x04` HCI Event).
2. **Upper Layer — `ZenBLE` Host Stack in Pure Zen-C (`ble/*.zc`)**:
   - **Zero Bluedroid (~200K LOC) and zero NimBLE Host C middleware.**
   - Built from scratch in freestanding **Zen-C** with **100% static buffers**: HCI Command/Event state machine, L2CAP fixed-channel mux (`ATT 0x0004`, `LE Signaling 0x0005`, `SMP 0x0006`), GAP Scanner & Advertiser, ATT protocol engine, GATT Server & Client, Nordic UART Service (`NUS`), and BLE Wi-Fi Provisioning.

```mermaid
flowchart TD
    subgraph APP["ZenRTOS Applications & CLI (Zen-C)"]
        SH["zensh> ble scan | adv | nus | gatt | prov"]
        PROV["BLE Wi-Fi Provisioning + Live Telemetry"]
        WB["Phone (nRF Connect) / Chrome Web Bluetooth"]
    end

    subgraph HOST["ZenBLE Host Stack (Pure Zen-C, Zero Heap)"]
        GATT["ble/zen_ble_gatt.zc\nATT Server/Client, MTU 247, Notify/Write, NUS"]
        GAP["ble/zen_ble_gap.zc\nAdvertising, Scan Response, Passive/Active Scan"]
        SM["ble/zen_ble_sm.zc\nLE Pairing & AES-128-CMAC / Encrypt"]
        HCI["ble/zen_ble_hci.zc\nHCI Cmd/Evt Sync, ACL Reassembly & Flow Control"]
    end

    subgraph CTRL["ESP32-C6 BLE Controller & Coex Shim"]
        OSI["bsp/esp32c6/ble_osi.c\next_funcs_t + npl_funcs_t + osi_coex_funcs_t + VHCI"]
        BLOB["libble_app.a + libbtbb.a + libcoexist.a + libphy.a\n2.4 GHz Shared RF Time-Division Coexistence w/ Wi-Fi 6"]
    end

    WB <-->|"2.4 GHz BLE 5.3"| BLOB
    SH --> GAP
    SH --> GATT
    PROV --> GATT
    GATT --> HCI
    GAP --> HCI
    SM --> HCI
    HCI <-->|"VHCI H4 Packets\n0x01 Cmd | 0x02 ACL | 0x04 Evt"| OSI
    OSI <--> BLOB
```

---

## 3. Flash & SRAM Memory Budget (Wi-Fi 6 + TLS 1.3 + BLE Simultaneous)

Measured from our current Phase 9 `zen_rtos_esp32c6_wifi.elf` build and live hardware telemetry (`165,140 B` free inside the 192 KB `wifi_heap` while Wi-Fi + HTTPD + WebSocket are active):

| Resource | Current Usage | Est. BLE Controller + `ZenBLE` | Remaining Free |
| :--- | :--- | :--- | :--- |
| **Flash XIP (`4,096 KB`)** | `466 KB` | `+220 KB` (`libble_app.a` GC'd + `ZenBLE` `.zc`) | **`~3.4 MB` free** |
| **Static `.bss`/`.data` (`496 KB` SRAM)** | `329 KB` (includes 192 KB `wifi_heap`) | `+18 KB` (`_bt_bss` + static `ZenBLE` buffers) | **`~149 KB` free** |
| **Shared Radio Heap (`192 KB` pool)** | `~27 KB` used by Wi-Fi | `+42 KB` (`libble_app` NPL/msys pools) | **`~123 KB` free** |

> [!TIP]
> Because `wifi_heap.zc` already has `~165 KB` free at runtime, `libble_app.a` can share `wifi_heap_malloc()` / `wifi_heap_free()` without increasing the 192 KB heap reservation at all.

---

## 4. Phased Implementation Plan & Priority

### Phase B1: Blob Fetch, BLE OSI/NPL Adapter & VHCI Bring-Up (`bsp/esp32c6/ble_osi.c`) — Completed
**Goal:** Boot the ESP32-C6 BLE 5.3 Controller alongside Wi-Fi 6 and exchange raw HCI `Reset` & `Read_BD_ADDR` commands.

1. **Blob Script Update (`scripts/fetch_esp32c6_wifi_blobs.sh` & `bsp/esp32c6/link_wifi.ld`)**:
   - Fetch pinned `libble_app.a` (`espressif/esp32c6-bt-lib` @ `b86a06d3`) and BT headers (`esp_bt.h`, `esp_bt_cfg.h`) into `third_party/esp32c6_wifi/`.
   - Add `_bt_bss_start`/`_bt_bss_end` and `_bt_data_start`/`_bt_data_end` linker symbols in [link_wifi.ld](file:///home/mark/projects/zen-rtos/bsp/esp32c6/link_wifi.ld).
2. **BLE Controller Porting Shim (`bsp/esp32c6/ble_osi.c`)**:
   - Enable `PERIPH_BT_MODULE` clocks & MAC reset in `MODEM_SYSCON` / `MODEM_LPCON`, configure main-XTAL divided LP clock (`100 kHz`), and call `esp_phy_enable(PHY_MODEM_BT)`.
   - Register `ext_funcs_t` (PLIC interrupt alloc, `wifi_heap_malloc/free`, `rtos_task_create`, hardware TRNG `0x600B2800`, P-256 ECDH helper).
   - Implement compact `npl_funcs_t` (NimBLE Porting Layer: event queues, callouts backed by `rtos_timer_t`, mutexes, semaphores, IRQ critical sections, and static `os_mbuf`/`os_mempool` pools).
   - Register `osi_coex_funcs_t` into `libcoexist.a` so Wi-Fi 6 and BLE 5.3 share the single 2.4 GHz antenna cleanly without dropping DHCP/TCP/MQTT connections.
3. **Verification**:
   - `zensh> ble init` + `zensh> ble mac` -> Sends HCI `Reset (0x0C03)` and `Read_BD_ADDR (0x1009)` over VHCI and prints the factory BLE MAC (`40:4C:CA:53:A2:A6`).

---

### Phase B2: `ZenBLE` HCI Core + GAP Scanner & Advertiser (`ble/zen_ble_hci.zc` & `ble/zen_ble_gap.zc`)
**Goal:** Discover nearby BLE devices/beacons and broadcast ZenRTOS as a connectable BLE 5.3 peripheral in pure **Zen-C**.

1. **HCI Transport & Command Engine (`ble/zen_ble_hci.zc`)**:
   - Synchronous `zen_ble_hci_cmd(ogf, ocf, params, plen, rsp, rcap, timeout_ms)` backed by `rtos_sem_t`.
   - Asynchronous LE Meta Event (`0x3E`) demuxer for Advertising Reports, Connection Complete, Disconnection Complete, and Data Length Change, plus ACL packet TX/RX framing.
2. **GAP Observer / Scanner (`ble/zen_ble_gap.zc`)**:
   - `LE Set Scan Parameters` + `LE Set Scan Enable` with deduplication table (16 entries).
   - AD structure parser decoding Complete/Shortened Local Name (`0x09`/`0x08`), 16/128-bit UUIDs, TX Power, and Manufacturer Data.
   - `zensh> ble scan [sec]` -> Live table of nearby phones, sensors, and beacons with MAC, address type, RSSI (`dBm`), and decoded device name.
3. **GAP Broadcaster / Connectable Peripheral**:
   - Configures 31-byte Advertising Data (Flags `0x06` LE General Discoverable + Complete Name `"ZenRTOS-C6"` + 16-bit Service UUIDs) and Scan Response Data.
   - Tracks active connection handle, peer address, connection interval, and **automatic re-advertising on disconnect**.
   - `zensh> ble adv [on [name] | off | status]`.
4. **Host Unit Test (`TEST 25`)**:
   - Verifies HCI command packing, LE Advertising Report AD-type parsing, and GAP connection state transitions on Linux.

---

### Phase B3: L2CAP + ATT + GATT Server, Nordic UART (`NUS`) & BLE Wi-Fi Provisioning (`ble/zen_ble_gatt.zc`)
**Goal:** Connect from any smartphone (`nRF Connect` / `LightBlue`) or laptop browser (**Web Bluetooth**!) to read live RTOS telemetry, stream wireless CLI commands, and provision Wi-Fi credentials.

1. **L2CAP Fixed-Channel & ATT Protocol Engine (`ble/zen_ble_gatt.zc`)**:
   - Handles L2CAP CID `0x0004` (ATT) and negotiates `Exchange MTU Request/Response` up to **`247` bytes**.
   - Implements core ATT opcodes in pure Zen-C (~400 LOC):
     - `Read By Group Type` (`0x10` — Primary Service discovery)
     - `Read By Type` (`0x08` — Characteristic declaration & UUID read)
     - `Find Information` (`0x04` — CCCD `0x2902` descriptor discovery for Notifications)
     - `Read Request` (`0x0A`), `Write Request` (`0x12`), `Write Command` (`0x52`), and server-initiated **`Handle Value Notification` (`0x1B`)**.
2. **Built-In ZenRTOS GATT Attribute Table**:
   - **Generic Access (`0x1800`) & Device Info (`0x180A`)**: Device Name `"ZenRTOS-C6"`, Firmware Revision, Manufacturer `"ZenRTOS"`.
   - **ZenRTOS Telemetry Service (`0x181A` / custom)**: Live readable + `Notify`-enabled JSON/binary characteristic (`uptime`, `temp`, `heap_free`, `wifi_rssi`, `ip`) + **LED Control Characteristic** (write `0`/`1`/`2` from phone to control the board LED!).
   - **Nordic UART Service (`NUS`, `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`)**:
     - `RX` Characteristic (Write): Phone/Web-Bluetooth sends text commands (`ble nus` or bridged to `zensh>`).
     - `TX` Characteristic (Notify): ESP32-C6 pushes live notifications (`zensh> ble notify <msg>`).
   - **BLE Wi-Fi Provisioning Service**:
     - Write `<SSID>` + `<Password>` from a phone over BLE -> triggers `wifi_drv_connect()` -> notifies assigned DHCP IPv4 & `zenrtos.local` URL back to the phone!
3. **Host Unit Test (`TEST 26`)**:
   - Full simulated phone GATT discovery walk (`Exchange MTU` -> `Read By Group Type` -> `Read By Type` -> `Find Info` -> enable CCCD `0x0001` -> `Write` NUS RX -> verify `Handle Value Notification`).

---

### Phase B4: GATT Central / Client & BLE-to-Cloud Gateway (`ble/zen_ble_client.zc`)
**Goal:** Allow ESP32-C6 to initiate outbound BLE connections to external BLE sensors (thermometers, soil sensors, smart tags) and bridge their data straight to `MQTTS` / `HTTPS` / `WSS`.

1. **Outbound LE Connection & GATT Client**:
   - `LE Create Connection` (`0x200D`) to a scanned sensor MAC address.
   - Client-side ATT service/characteristic discovery, `zen_ble_gatt_read()`, `zen_ble_gatt_write()`, and inbound sensor `Notification` callback.
2. **BLE <-> Wi-Fi 6 TLS 1.3 Bridge & `zensh>` CLI**:
   - `zensh> ble connect <mac> [public|random]`
   - `zensh> ble gatt services` | `ble gatt read <handle>` | `ble gatt write <handle> <hex|str>`
   - `zensh> ble disconnect`
   - Live BLE metrics added to the `http://zenrtos.local/` Web Dashboard (`ble_state`, `ble_peers`, `ble_rx_pkts`).
3. **Optional Sub-Phase (`ble/zen_ble_sm.zc`)**:
   - BLE Security Manager (`SMP`, CID `0x0006`) Just-Works / Passkey pairing using our existing AES-128 core (`AES-CMAC` + `s1`/`c1` key generation).

---

## 5. Summary of Target `zensh>` BLE Commands

```text
zensh> ble init
[ble] ESP32-C6 BLE 5.3 Controller + ZenBLE Host ready (Wi-Fi/BLE Coex: ON)
[ble] Public BD_ADDR: 40:4C:CA:53:A2:A6

zensh> ble scan 5
Scanning BLE 2.4 GHz channels (5s)...
  MAC Address         Type    RSSI     Name / Payload
  7A:19:44:C1:08:E2   random  -48 dBm  Pixel 9 Pro
  A4:C1:38:91:22:0B   public  -61 dBm  ATC_91220B (Env Sensor)
Scan complete: 2 devices found.

zensh> ble adv on ZenRTOS-C6
[ble] Advertising 'ZenRTOS-C6' (100 ms interval, connectable, NUS + Telemetry UUIDs)

zensh> ble status
  State       : CONNECTED (handle=0x0000, peer=7A:19:44:C1:08:E2, MTU=247)
  GATT Notify : NUS=ON, Telemetry=ON | ACL: 14 rx / 18 tx

zensh> ble notify Hello-Phone-from-ZenRTOS!
[ble] Sent 25-byte GATT notification on NUS TX
```
