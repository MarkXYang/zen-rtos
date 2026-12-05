# ESP8266 / ESP-01S (Xtensa LX106) Build, Flash & Test Guide

This guide covers end-to-end verification for **ZenRTOS** on **ESP-01S** (`ESP8266EX`, 1 MB SPI NOR Flash `DOUT`, Call0 ABI) across both targets:
- **`make esp8266`** — Core bare-metal Xtensa LX106 RTOS (`IRAM`/`DRAM`) + `UART0` `zensh>` shell + `GPIO2` LED + `ZenKV` NVS + `ZenFS` + `ZenOTA`.
- **`make esp8266-wifi`** — Full Flash Cache XIP (`0x40210000`) + 80/160 MHz BBPLL + Wi-Fi 4 (`802.11b/g/n`) + WPA2-PSK (`CCMP`/`TKIP`) + `ZenNet` (`ARP`/`DHCP`/`ICMP`/`DNS`/`SNTP`/`UDP`) + `ZenTCP` (`HTTP`) + `ZenMQTT` + `ZenWS` + `ZenMDNS` + `ZenHTTPD` (`POST /api/ota`, `/api/status`, `/api/led`, `/ws`).

---

## 1. Host Unit Tests & Firmware Builds (Linux)

Run the 31-test host suite and build all ESP8266 targets:

```bash
make test
make esp8266
make esp8266-wifi
```

- `make esp8266` automatically provisions `third_party/xtensa-lx106-elf/` (`xtensa-lx106-elf-gcc` 8.4.0) if not in `PATH`.
- `make esp8266-wifi` automatically fetches pinned `ESP8266_RTOS_SDK` v3.4 Call0 libraries into `third_party/esp8266_wifi/` and builds both the `.elf` and a single combined `0xE9` + `.irom0.text` flash/OTA image (`build/zen_rtos_esp8266_wifi.bin`).

---

## 2. Flashing & Serial Console

Connect the ESP-01S programmer to `/dev/ttyUSB0` (override with `ESP8266_PORT=/dev/ttyUSB1`). Close any active serial monitor before flashing.

```bash
make flash-esp8266-wifi
make shell-esp8266
```

*(Note: `make shell-esp8266` opens `miniterm --dtr 0 --rts 0 --eol CR /dev/ttyUSB0 115200` so RTS/DTR do not hold `RST` or `GPIO0` low. Exit anytime with `Ctrl+]`.)*

---

## 3. Core RTOS, CPU Frequency & GPIO2 LED Tests

Inside `zensh>`:

```text
log off
help
ps
mem
cpu
cpu 160
cpu 80
led off
led on
led toggle
led blink
```

Expected checks:
- **`mem`**: `Stack Canary Check (0xDEADBEEF): PASS (All task stacks intact)` with healthy stack high-watermarks.
- **`ps`**: Displays active `Idle`, `SysTimer`, `Sensor`, `Shell`, `Telemetry`, and `BlinkLED` tasks (plus Wi-Fi tasks after `wifi init`/`wifi connect`).

---

## 4. Power-Cycle Persistent Storage (`ZenKV` & `ZenFS`)

The universal 1 MB flash layout places `ZenFS` at `0x0C0000..0x0DFFFF` (128 KB) and `ZenKV` at `0x0E0000..0x0FFFFF` (128 KB):

```text
kv format
kv set board esp-01s
kv set author zen-rtos
kv list
kv stats

fs format
fs write hello.txt ZenRTOS ESP-01S Flash OK
fs ls
fs cat hello.txt
fs df
```

Reboot and verify persistence across reset / power-cycle:

```text
reboot
```

After reboot (`~1 s`):

```text
log off
kv get board
fs cat hello.txt
```

Both `esp-01s` and `ZenRTOS ESP-01S Flash OK` should read back intact.

---

## 5. Wi-Fi 4, WPA2-PSK, DHCPv4, Ping, DNS & SNTP

Requires `make flash-esp8266-wifi`. Inside `zensh>`:

```text
log off
wifi scan
wifi connect <your_ssid> <your_password>
```

Wait 2–5 seconds for `[wpa2] 4-way complete`, `[wifi] Connected to AP!`, and `[net] DHCP bound: ...`:

```text
wifi status
net
ping 10.0.0.1
ping 1.1.1.1
dns example.com
sntp
```

Optional credentials persistence in `ZenKV`:

```text
wifi save <your_ssid> <your_password>
reboot
```

After reboot:

```text
log off
wifi join
```

*(If your USB-UART adapter uses a small onboard 3.3 V LDO and brownouts occur at high TX power, adjust `wifi txpwr 20`..`40`.)*

---

## 6. HTTP Client (`ZenTCP`), Embedded Dashboard (`ZenHTTPD`) & mDNS

Once connected via `wifi connect` or `wifi join`:

```text
http example.com 80 /
mdns name zen-esp8266
mdns announce
httpd start 80
httpd
```

From a Linux host on the same Wi-Fi LAN (using either `zen-esp8266.local` or the DHCP IP shown by `net`):

```bash
curl http://zen-esp8266.local/api/status
curl -X POST http://zen-esp8266.local/api/led
```

Open `http://zen-esp8266.local/` in a browser to view the live WebSocket (`/ws`) dashboard and toggle GPIO2.

---

## 7. MQTT v3.1.1 (`ZenMQTT`) & WebSocket Client (`ZenWS`)

### MQTT Client
In `zensh>`:

```text
mqtt connect test.mosquitto.org 1883
mqtt sub zenrtos/esp8266/test
mqtt pub zenrtos/esp8266/test hello_from_esp01s
mqtt poll
mqtt status
mqtt disconnect
```

### RFC 6455 WebSocket Client
Most public WebSocket echo domains redirect plain port `80` to `wss://` (`443`) or have retired (`echo.websocket.events` fails DNS). Start the repo's local port-8765 WebSocket echo server on your Linux host instead:

```bash
python3 scripts/ws_echo_server.py
```

Then in `zensh>` (replace `<pc_ip>` with your Linux LAN IP):

```text
ws connect <pc_ip> 8765 /
ws send hello_ws
ws recv
ws close
```

---

## 8. LAN HTTP Streaming OTA (`POST /api/ota` & `ota fetch`)

`make esp8266-wifi` produces `build/zen_rtos_esp8266_wifi.bin` (`< 256 KB`), containing both the `0xE9` boot segments (`0x00000`) and `.irom0.text` XIP segment (`0x10000`), ready for Slot B staging (`0x080000..0x0BFFFF`).

### Method A: Push from Linux LAN via `POST /api/ota`
With `httpd start 80` running on the ESP-01S:

```bash
curl -X POST --data-binary @build/zen_rtos_esp8266_wifi.bin \
  http://<esp_ip>/api/ota
```

Expected HTTP response: `{"ok":true,"staged":true,"size":...,"rebooting":false}` *(or use `/api/ota?apply=1` to commit immediately)*.

### Method B: Pull from Linux HTTP Server via `ota fetch`
Serve the repo `build/` directory from your Linux host:

```bash
python3 -m http.server 8000 --bind 0.0.0.0 --directory build
```

Then in `zensh>`:

```text
ota fetch http <host_ip> 8000 /zen_rtos_esp8266_wifi.bin
```

### Verify & Commit Atomically
Inspect SHA-256 verification and flash Slot B -> Slot A from IRAM:

```text
ota status
ota apply
```

The ESP-01S erases/writes Slot A from IRAM, releases `GPIO2` HIGH for clean SPI Flash strap reset, and boots into the new firmware. Run `mem` and `fault` after reboot to confirm `Stack Canary Check (0xDEADBEEF): PASS` and `Fault Status: NONE`.
