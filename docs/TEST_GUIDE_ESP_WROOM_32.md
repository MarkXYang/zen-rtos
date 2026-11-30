# ESP-WROOM-32 (ESP32 Xtensa LX6) Build, Flash & Test Guide

This guide covers step-by-step verification for **ZenRTOS** on **ESP-WROOM-32** (`ESP32-D0WDQ6` / `ESP32-D0WD-V3`) across both build targets:
- **`make esp32`** — Core bare-metal Xtensa LX6 RTOS (`IRAM`/`DRAM`) + `UART0` `zensh>` shell + `GPIO2` LED + `ZenKV` NVS + `ZenFS` + `ZenOTA`.
- **`make esp32-wifi`** — Full Flash Cache MMU XIP build (`IROM`/`DROM`) adding 160 MHz BBPLL, Wi-Fi 4 (`802.11b/g/n`), `ZenNet` (IPv4/DHCP/ARP/ICMP/DNS/UDP), `ZenNet6` (IPv6), `ZenTCP`, `ZenTLS 1.3` (HTTPS/MQTTS/WSS), `ZenMQTT`, `ZenWS`, `ZenHTTPD`, `ZenMDNS`, and streaming `ota fetch`.

---

## 1. Host Unit Tests & Build Sanity (Linux)

Run the 31-test Linux host verification suite and build both ESP-WROOM-32 firmware images:

```bash
make test
make esp32
make esp32-wifi
```

- `make esp32` automatically provisions `third_party/xtensa-esp-elf/` (`xtensa-esp32-elf-gcc`) if not already in `PATH`.
- `make esp32-wifi` automatically downloads the pinned ESP-IDF v5.3.2 ESP32 Wi-Fi/PHY/Coex/RTC static libraries into `third_party/esp32_wifi/`.

---

## 2. Flashing & Opening the Serial Console

Connect the ESP-WROOM-32 DevKit over USB (`/dev/ttyUSB0`). Close any open serial monitor (`Ctrl+]` in `miniterm`) before flashing.

### Core + Storage Build (`make esp32`)
```bash
make flash-esp32
make shell-esp32
```

### Full Wi-Fi + IoT + TLS 1.3 + Storage/OTA Build (`make esp32-wifi`)
```bash
make flash-esp32-wifi
make shell-esp32
```

*(Note: `make shell-esp32` launches `miniterm --dtr 0 --rts 0 --eol CR /dev/ttyUSB0 115200` so modem control lines do not hold `EN` or `GPIO0` low. Exit anytime with `Ctrl+]`.)*

---

## 3. Core RTOS, Scheduler & LED Tests

Inside `zensh>`:

```text
log off
help
ps
mem
uptime
sensor
trace
fault
```

Expected checks:
- **`mem`**: `Stack Canary Check (0xDEADBEEF): PASS (All task stacks intact)`.
- **`ps`**: Shows active `Idle`, `SysTimer`, `Sensor`, `Shell`, `Telemetry`, and `BlinkLED` tasks (plus `wifi` once Wi-Fi is initialized).
- **`fault`**: `Fault Status: NONE (Healthy)`.
- **Onboard LED (`GPIO2`)**:
  ```text
  led off
  led on
  led toggle
  led blink
  ```
  *(Disable auto-blink with `led off` before manually verifying single toggles on `GPIO2`. Note: official Espressif ESP32-DevKitC V4 boards have only a power LED, whereas DOIT DevKit V1 / NodeMCU-32S boards wire a blue user LED to `GPIO2`.)*

---

## 4. Non-Volatile SPI Flash Storage (`ZenKV` & `ZenFS`)

### 4.1 `ZenKV` Dual-Bank Wear-Leveled NVS (`0x3E0000..0x3FFFFF`)
```text
kv format
kv set board esp-wroom-32
kv set author zen-rtos
kv list
kv get board
kv stats
kv del author
```

### 4.2 `ZenFS` Micro Flash Filesystem (`0x300000..0x31FFFF`)
```text
fs format
fs write hello.txt ZenRTOS on ESP-WROOM-32 SPI Flash!
fs ls
fs cat hello.txt
fs df
```

### 4.3 Verify Persistence Across Hardware Reboot
```text
reboot
```
After the board reboots (~1 s), re-check:
```text
log off
kv get board
fs cat hello.txt
```
Both `esp-wroom-32` and `ZenRTOS on ESP-WROOM-32 SPI Flash!` should read back intact from SPI NOR flash.

---

## 5. Wi-Fi 4 (`802.11b/g/n`), DHCPv4, DNS, Ping, HTTP & TLS 1.3 HTTPS

Requires `make flash-esp32-wifi`. Inside `zensh>`:

```text
log off
wifi mac
wifi scan
wifi connect <your_ssid> <your_password>
```

Wait 2–4 seconds for `[wifi] Connected to AP (L2 link UP)` and DHCPv4 lease bind, then verify:

```text
wifi status
net
dns example.com
ping 1.1.1.1
http example.com 80 /
https example.com 443 /
mem
```

Expected checks:
- **`net`**: `DHCP : BOUND` with valid IPv4 address, netmask, gateway, and DNS.
- **`https example.com 443 /`**: Completes a pure Zen-C **RFC 8446 TLS 1.3** (`X25519` + `ChaCha20-Poly1305` + `SHA-256`) handshake and prints the HTTP/1.1 response.
- **`mem`**: `Stack Canary Check (0xDEADBEEF): PASS`.

---

## 6. Embedded HTTP/WS Server (`ZenHTTPD`) & mDNS (`.local`)

In `zensh>`:

```text
led off
mdns name zen-esp32
mdns announce
httpd start 80
httpd
```

From a terminal on your Linux PC (on the same Wi-Fi LAN):

```bash
# JSON telemetry endpoint
curl http://zen-esp32.local/api/status

# Toggle onboard GPIO2 LED (returns {"ok":true,"action":"led_toggled"})
curl -X POST http://zen-esp32.local/api/led
```

You can also open **`http://zen-esp32.local/`** in a web browser to access the live interactive HTML + WebSocket (`/ws`) dashboard. Stop the server anytime in `zensh>` with `httpd stop`.

---

## 7. MQTT v3.1.1 / MQTTS Client (`ZenMQTT`)

In `zensh>` (using a public broker or local Mosquitto instance):

```text
mqtt connect test.mosquitto.org 1883
mqtt sub zenrtos/esp32/test
mqtt pub zenrtos/esp32/test hello_from_esp32
mqtt poll
mqtt status
mqtt disconnect
```

For TLS 1.3 MQTTS:
```text
mqtt tls <broker_host> 8883
```

---

## 8. RFC 6455 WebSocket Client (`ZenWS`)

Start the local WebSocket echo server on your Linux PC:

```bash
python3 scripts/ws_echo_server.py
```

Then in `zensh>` (replace `<pc_ip>` with your Linux host's LAN IP):

```text
ws connect <pc_ip> 8765 /
ws send hello_websocket
ws recv
ws close
```

---

## 9. Streaming OTA (`ZenOTA`)

1. Start an HTTP server on your Linux PC serving `build/`:
   ```bash
   python3 -m http.server 8000 --bind 0.0.0.0 --directory build
   ```
   *(If your Linux firewall blocks port `8000`, allow it temporarily with `sudo ufw allow 8000/tcp`.)*

2. Stream and verify a `0xE9` firmware image into Slot B (`0x180000..0x2FFFFF`) from `zensh>`:
   ```text
   ota fetch http <pc_ip> 8000 /zen_rtos_esp32.bin
   ota verify
   ```
   *(Optional SHA-256 verification: `ota fetch http <pc_ip> 8000 /zen_rtos_esp32.bin <64-char-sha256>`.)*

3. Commit Slot B -> Slot A (`0x001000`) and reboot (optional — overwrites the active Slot A firmware):
   ```text
   ota apply
   ```

---

## 10. Bare-Metal BLE 4.2 (`ZenBLE` + `ZenSMP`) & Wi-Fi Coexistence

```text
ble init
ble scan
ble status
ble adv ZenESP32
```

- `ble init` powers on the ESP32 BTDM 4.2 controller, verifies live VHCI HCI Reset + `Read_BD_ADDR`, and reports free SRAM1 heap.
- `ble scan` runs a 3-second active GAP scan and lists nearby BLE advertisers (MAC, address type, RSSI, and parsed GAP name).
- `ble adv ZenESP32` starts connectable BLE advertising with the built-in GATT Server + Nordic UART Service (NUS); connect with **nRF Connect** on a phone to test `ble nus <text>`, `ble bond`, and `ble sec on|off`.
- **Wi-Fi + BLE Coexistence**: While BLE is advertising, run `wifi init`, `wifi scan`, and `mem` to confirm simultaneous 2.4 GHz operation across all 8 RTOS tasks (`Idle`, `SysTimer`, `Sensor`, `Shell`, `Telemetry`, `BlinkLED`, `btController`, `wifi`) with `Stack Canary Check: PASS`.

---

## 11. Quick Troubleshooting

| Symptom | Cause / Fix |
| :--- | :--- |
| `SerialException: multiple access on port?` | Another terminal still has `miniterm` open on `/dev/ttyUSB0`; exit it with `Ctrl+]`. |
| `ota fetch` returns `err=-22` | `zen_tcp_connect` failed — verify `python3 -m http.server 8000 --bind 0.0.0.0 --directory build` is running and port `8000` is open in firewall. |
| `ota fetch` returns `err=-10` | Image header magic failed validation — ensure the target file is a valid ESP32 `0xE9` binary (e.g. `build/zen_rtos_esp32.bin`). |
| `POST /api/led` doesn't visibly change LED | Run `led off` in `zensh>` first to stop the 1 Hz `BlinkLED` task, or verify your DevKit variant has a user LED wired to `GPIO2`. |
