# Engineering Plan: ESP32-C6 Wi-Fi AP Association, WPA2-PSK & Networking in ZenRTOS

This document answers how a ZenRTOS application connects to a Wi-Fi Access Point (AP) and exchanges data on the **ESP32-C6**, clarifies **when an IP stack is (and is not) required**, and defines a concrete, phased implementation plan.

---

## 1. How Wi-Fi Connection & Data Communication Work on ESP32-C6

In our bare-metal ESP32-C6 architecture (`libnet80211.a` + `libpp.a` + `libphy.a` + `libcoexist.a`), `libnet80211.a` does **not** speak IP — once connected to an AP, it bridges **standard IEEE 802.3 Ethernet II frames** (`[Dst MAC 6B][Src MAC 6B][EtherType 2B][Payload]`) to and from encrypted 802.11ax Wi-Fi frames in hardware:

```mermaid
flowchart LR
    subgraph ZenApp["ZenRTOS App & Protocols (Pure Zen-C)"]
        APP["User Tasks & zensh>"]
        UTILS["Wi-Fi/Net Utils (ifconfig, netstat, arp, ndp,\nping/ping6, nslookup/nslookup6, ntp, udp, syslog)"]
        APPPROTO["L7 Protocols: HTTP/1.1, MQTT v3.1.1,\nRFC 6455 WebSocket (zen_mqtt.zc, zen_ws.zc)"]
    end

    subgraph NetLayer["Dual-Stack ZenNet L3/L4 (Pure Zen-C)"]
        ARP["ARP (0x0806) & IPv6 NDP/SLAAC (0x86DD)"]
        IP["IPv4 (0x0800) + IPv6 + ICMPv4/v6"]
        L4["DHCPv4 + 4-Slot UDP + Native ZenTCP (zen_tcp.zc)"]
    end

    subgraph WpaLayer["L2 Security: WPA2-PSK Supplicant (Zen-C)"]
        EAPOL["4-Way EAPOL Handshake (0x888E)\nwpa2_crypto.zc + wifi_wpa2.zc"]
    end

    subgraph BlobL2["Espressif L2 Ethernet Bridge (libnet80211.a / libpp.a)"]
        TX["esp_wifi_internal_tx(WIFI_IF_STA, eth_frame, len)"]
        RX["esp_wifi_internal_reg_rxcb(WIFI_IF_STA, l2_rx_cb)\n+ esp_wifi_internal_free_rx_buffer(eb)"]
        CCMP["ESP32-C6 Hardware 802.11ax MAC & AES-CCMP/TKIP Engine"]
    end

    APP --> UTILS
    APP --> APPPROTO
    APPPROTO --> L4
    UTILS --> NetLayer
    APP --> NetLayer
    NetLayer --> TX
    RX --> NetLayer
    RX -- "EtherType == 0x888E" --> EAPOL
    EAPOL -- "Msg 2 & Msg 4" --> TX
    EAPOL -- "esp_wifi_set_sta_key_internal()\nesp_wifi_auth_done_internal()" --> CCMP
    TX <--> CCMP
    RX <--> CCMP
```

### The Two Halves of End-to-End Wi-Fi Communication

1. **Link Establishment (L2 Association + WPA2-PSK Authentication)**:
   - **Open AP (`WIFI_AUTH_OPEN`)**: `esp_wifi_connect_internal()` -> `wpa_sta_connect()` -> `esp_wifi_sta_connect_internal(bssid)` performs 802.11 Probe, Authentication, and Association, then immediately opens the L2 data port.
   - **WPA2-PSK AP (`WIFI_AUTH_WPA2_PSK`)**: After 802.11 Association, the router blocks normal traffic until the **IEEE 802.11i 4-Way EAPOL-Key Handshake** (`EtherType = 0x888E`) completes:
     1. Derive the 32-byte Pairwise Master Key: `PMK = PBKDF2-HMAC-SHA1(passphrase, ssid, 4096, 32)`.
     2. Receive **EAPOL Message 1** (`ANonce` from AP), generate a random 32-byte `SNonce` from hardware TRNG, compute the 48-byte `PTK` (`KCK[16] | KEK[16] | TK[16]`) via `PRF-384`, and transmit MIC-signed **EAPOL Message 2**.
     3. Receive **EAPOL Message 3**, verify the `HMAC-SHA1` (or `AES-128-CMAC` for PMF/SHA256 AKM) MIC using `KCK`, decrypt/unwrap the broadcast Group Temporal Key (`GTK`) using `KEK` (`RFC 3394 AES Key Unwrap`), transmit **EAPOL Message 4**, program `TK` + `GTK` into the ESP32-C6 hardware AES-CCMP engine via `esp_wifi_set_sta_key_internal()`, and call `esp_wifi_auth_done_internal()`.

2. **Packet TX / RX Data Plane (L2 Ethernet Bridge)**:
   - **Receiving packets**: Register a callback with `esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifi_l2_rx_cb)`. Every decrypted frame arrives as a contiguous `uint8_t *buffer` starting with `[dst_mac(6)][src_mac(6)][ethertype_be16(2)][payload...]`, accompanied by an opaque `void *eb` handle that must be returned via `esp_wifi_internal_free_rx_buffer(eb)`.
   - **Transmitting packets**: Build an Ethernet II frame in RAM and pass it to `esp_wifi_internal_tx(WIFI_IF_STA, frame, len)`.

---

## 2. Does an Application Need an IP Stack?

**Short answer:** **No** for raw L2 / ESP-NOW device-to-device links, **Yes** to talk to home routers, phones, cloud servers, or standard PC sockets (`ping`, UDP, TCP, HTTP, MQTT).

| Use Case | IP Stack Needed? | How It Communicates |
| :--- | :--- | :--- |
| **ESP-NOW** (ESP32 <-> ESP32 direct telemetry/control) | **No** (doesn't even need an AP) | Vendor-specific 802.11 Action frames at L2. |
| **Raw L2 Ethernet over Wi-Fi** (ESP32-C6 <-> Linux PC on same LAN via `AF_PACKET`) | **No** | Send/receive Ethernet II frames with custom `EtherType` (e.g., `0x88B5`) directly via `esp_wifi_internal_tx` / `rxcb`. |
| **LAN Telemetry, `ping`/`ping6`, NTP, DNS, Syslog** | **Yes — ZenNet IPv4/IPv6 + UDP (~11 KB RAM)** | Native Zen-C `zen_net.zc` + `zen_net6.zc` + `net_utils.zc` (**ARP, NDP/SLAAC, DHCPv4, ICMPv4/v6, DNS A/AAAA, SNTP, UDP**). |
| **HTTP/REST, MQTT, WebSockets** | **Yes — Native ZenTCP (`zen_tcp.zc`, ~5 KB RAM)** | Native Zen-C RFC 793 TCP client (`zen_tcp.zc`) powering HTTP/1.1, MQTT v3.1.1 (`zen_mqtt.zc`), and RFC 6455 WebSockets (`zen_ws.zc`) with zero external dependencies (optional `lwIP`/TLS if needed later). |

### Recommended Strategy for ZenRTOS: Native Micro-IP First, Optional `lwIP` Second
- **Memory Headroom**: `zen_rtos_esp32c6_wifi.elf` currently uses `~292 KB` of `496 KB` usable HP SRAM (with **`~165 KB` free** inside the 192 KB Wi-Fi heap and `>200 KB` total SRAM headroom), so **either** option fits comfortably.
- **Architectural Fit**: Building a clean, zero-dependency **ZenNet Micro-IPv4 stack** (`ARP` + `IPv4` + `ICMPv4 ping` + `DHCPv4` + `UDP` Zen-C API) first keeps ZenRTOS 100% self-contained, fast to compile, and easy to audit — while designing the L2 driver boundary (`wifi_drv_eth_tx` / `wifi_drv_eth_rx`) so **`lwIP`** can also be attached later if TCP is needed.

---

## 3. Phased Implementation Plan

### Phase 1: Open AP & WPA2-PSK Association (`wifi connect <ssid> [pass]`) — Completed (Zen-C)

#### 1.1 Freestanding Crypto Primitives (`bsp/esp32c6/wifi_wpa2.c`, ~250 LOC)
Implement compact, table-free freestanding C routines (only used during connect, placed in Flash XIP `.text` so **zero `.iram1` cost**):
- `sha1_vector()` & `hmac_sha1()` / `hmac_sha1_vector()`
- `pbkdf2_sha1()` (4096 iterations -> 32-byte `PMK`; takes ~35 ms at 160 MHz on ESP32-C6)
- `wpa_prf()` (IEEE 802.11i `PRF-384` for `PTK` derivation)
- `aes128_encrypt_block()` & `aes_unwrap()` (RFC 3394 128-bit KEK unwrap for `GTK` in EAPOL Msg 3)

#### 1.2 Minimal WPA2-PSK STA State Machine (`bsp/esp32c6/wifi_wpa2.c` + `wifi_osi.c`, ~250 LOC)
Wire the remaining callbacks in `g_wpa_funcs_compat`:
1. **`wpa_sta_connect(uint8_t *bssid)`**:
   - Reads configured SSID/passphrase; if passphrase is non-empty, pre-computes `PMK` (caching `(ssid, pass) -> PMK` so reconnects are instant), formats our RSN IE (`WPA2-PSK CCMP`), and calls `esp_wifi_sta_connect_internal(bssid)`.
2. **`wpa_sta_rx_eapol(uint8_t *src_addr, uint8_t *buf, uint32_t len)`**:
   - **On Message 1 (`Key Info: Pairwise=1, Ack=1, Mic=0`)**:
     - Captures `ANonce[32]`, generates `SNonce[32]` via hardware TRNG (`LP_WDEV_RNG_DATA_REG`), derives `PTK` (`KCK`, `KEK`, `TK`), builds **Message 2** carrying our RSN IE + `SNonce`, signs MIC (`HMAC-SHA1(KCK, msg2)`), and sends via `esp_wifi_internal_tx(WIFI_IF_STA, eth_frame, frame_len)`.
   - **On Message 3 (`Key Info: Pairwise=1, Install=1, Ack=1, Mic=1, Secure=1`)**:
     - Verifies `HMAC-SHA1` MIC and replay counter, decrypts Key Data via `aes_unwrap(KEK, ...)` (and/or AES-128-CBC for WPA1/mixed), extracts `GTK` + Key Index, sends MIC-signed **Message 4**, installs pairwise `TK` and group `GTK` via `esp_wifi_set_sta_key_internal()`, and calls `esp_wifi_auth_done_internal()`.
3. **Event & State Tracking (`osi_event_post`)**:
   - Track `WIFI_EVENT_STA_CONNECTED` (`id = 4`) and `WIFI_EVENT_STA_DISCONNECTED` (`id = 5`, recording disconnect reason code) and register the L2 RX callback `esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifi_l2_rx_cb)` upon association.

---

### Phase 2: ZenNet Micro-IPv4 Stack (`ARP + IPv4 + DHCPv4 + ICMPv4 + UDP`) — Completed (Zen-C)

Create a clean, portable network module (`net/net.c` + `net/include/net.h` + Zen-C bindings in `bsp/esp32c6/wifi.zc`) sitting atop `wifi_drv_eth_tx(frame, len)` and `wifi_l2_rx_cb(frame, len)`:

```text
net/
├── include/
│   ├── zen_net.h        # Core L3/L4 API (DHCP, ARP, ICMPv4, UDP sockets, counters)
│   └── zen_net_utils.h  # Utilities API (IPv4 parse/format, DNS, SNTP, UDP syslog)
├── zen_net.c            # ~750 LOC: Ethernet II demux, ARP cache, IPv4, ICMPv4, DHCPv4, UDP
└── net_utils.zc         # ~400 LOC (Zen-C): DNS client, SNTP time sync, ifconfig/netstat/arp/nc CLI
```

#### 2.1 Protocol Modules in `net/zen_net.c`
1. **Ethernet II Demux & ARP Cache (8-entry table)**:
   - Responds to incoming `ARP Request` for our IPv4 address (`ARP Reply`).
   - Resolves destination IPv4 (or default gateway IPv4 when `(dst_ip & netmask) != (our_ip & netmask)`) via `ARP Request` with a 1-packet pending TX buffer so the first `ping` or `udp send` never drops while ARP resolves.
2. **DHCPv4 Client State Machine (`SELECTING -> REQUESTING -> BOUND`) & Static IP Fallback**:
   - Automatically triggers as soon as `WIFI_EVENT_STA_CONNECTED` fires (unless static IP mode is configured).
   - Broadcasts `DHCPDISCOVER` (`UDP 68 -> 67`, `255.255.255.255`), parses `DHCPOFFER`, sends `DHCPREQUEST`, and commits `our_ip`, `netmask`, `gateway_ip`, `dns_ip`, and `lease_time` on `DHCPACK` (with periodic timer retransmit and `T1` lease renewal).
3. **IPv4 + ICMPv4 Echo Engine (Bidirectional `ping`)**:
   - **Inbound Echo Request (`type = 8`)**: Immediately replies with `ICMP Echo Reply (type = 0)` — meaning **you can `ping <esp32c6_ip>` from your Linux laptop**!
   - **Outbound `ping`**: Sends `N` `ICMP Echo Request` packets, measures microsecond/millisecond RTT via `bsp_timer_get_us()`, and tracks `min/avg/max` latency and packet loss.
4. **Zen-C Application UDP Socket API & Traffic Counters**:
   - Lightweight 4-slot UDP endpoint table (`zen_udp_bind(port)`, `zen_udp_sendto(dst_ip, dst_port, buf, len)`, `zen_udp_recvfrom(slot, buf, cap, &src_ip, &src_port, timeout_ticks)`) backed by `rtos_sem_t`.
   - Tracks L2/L3/L4 counters (`rx_frames`, `tx_frames`, `rx_bytes`, `tx_bytes`, `arp_hits`, `icmp_rx/tx`, `udp_rx/tx`, `checksum_drops`) for `netstat`.

---

### Phase 3: Wi-Fi & Network Utilities Suite (`net/net_utils.zc`) — Completed (Zen-C)

To make debugging, provisioning, and application development turnkey without external dependencies, implement a built-in **Wi-Fi & Network Utilities layer** in Zen-C (`net/net_utils.zc`) exposing both programmatic APIs and `zensh>` CLI tools:

#### 3.1 Connection & Radio Management Utilities
- **Auto-Reconnect Supervisor (`wifi autoreconnect [on|off]`)**: Background timer/state hook that monitors `WIFI_EVENT_STA_DISCONNECTED`, logs the IEEE 802.11 disconnect reason code (e.g., `AUTH_EXPIRE`, `NO_AP_FOUND`, `4WAY_HANDSHAKE_TIMEOUT`), and retries association with bounded exponential backoff (`1s -> 2s -> 4s -> 10s`) plus automatic DHCP re-bind.
- **Link Quality Monitor (`wifi rssi`)**: Reads live AP RSSI (dBm), primary channel, PHY mode (`802.11b/g/n/ax`), and BSSID via `esp_wifi_sta_get_ap_info()`.

#### 3.2 Core IP Configuration & Diagnostic Utilities
| Utility / Command | Function & Programmatic API |
| :--- | :--- |
| **`ifconfig`** | Displays STA MAC, link state, IPv4 address, netmask, gateway, DNS server, and DHCP lease time remaining; supports `ifconfig dhcp` (renew lease) and `ifconfig <ip> <mask> <gw> [dns]` (static IP override). |
| **`netstat`** | Prints active bound UDP sockets (local port, queued packets) and cumulative L2/ARP/IPv4/ICMP/UDP TX, RX, and error/drop counters (`zen_net_get_stats()`). |
| **`arp`** | `arp` prints the 8-entry ARP cache (`IPv4 -> MAC`, state, age in seconds); `arp flush` clears stale entries; `arp probe <ip>` triggers an explicit ARP who-has request. |
| **`ping <host\|ip> [n]`** | Resolves `<host>` via DNS if non-numeric, sends `n` (default `4`) ICMPv4 Echo Requests, prints per-packet sequence/TTL/RTT, and summarizes `transmitted / received / loss%` and `min/avg/max ms`. |
| **`nslookup <domain>`** | ~120 LOC RFC 1035 DNS A-record resolver over UDP port `53` (`zen_dns_resolve(host, &ip, timeout_ms)`) querying the DHCP-provided `dns_ip` (with `8.8.8.8` fallback). |
| **`ntp [server]`** | ~80 LOC RFC 4330 SNTPv4 client over UDP port `123` (`zen_sntp_sync()`) querying `pool.ntp.org` (or router NTP) to synchronize a real UTC Unix epoch clock (`date` command prints current UTC timestamp). |
| **`udp` (`nc` tool)** | Built-in netcat-style UDP Swiss-army knife: `udp send <host\|ip> <port> <text>`, `udp listen <port> [timeout_s]` (prints incoming datagrams), and `udp echo <port>` (background UDP echo service for throughput/latency testing). |
| **`syslog <ip> [port]`** | Optional remote UDP logger (`zen_syslog_send()`, default port `514` or custom) that mirrors ZenRTOS telemetry/faults over Wi-Fi to a host collector when running untethered from USB. |

#### 3.3 Common Formatting & Parsing Helpers (`zen_net_utils.h`)
- `zen_ip4_parse(const char *str, uint32_t *out_ip)` & `zen_ip4_format(uint32_t ip, char *buf, size_t cap)`
- `zen_mac_parse()` & `zen_mac_format()`
- Endian & checksum helpers: `zen_htons()`, `zen_ntohs()`, `zen_htonl()`, `zen_ntohl()`, and RFC 1071 ones'-complement `zen_inet_checksum()`

---

### Phase 4: Native ZenTCP & HTTP/1.1 Client (`net/zen_tcp.zc`) — Completed
Implemented a zero-dependency RFC 793 TCP client + HTTP/1.1 GET client in pure **Zen-C** (`net/zen_tcp.zc` + `net/include/zen_tcp.h`, ~5 KB RAM):
- 2 concurrent TCP sockets, 3-way `SYN -> SYN+ACK -> ACK` handshake with MSS=1360, RFC 793 pseudo-header checksum, 600 ms retransmit timer, 2 KB circular RX ring buffer, `rtos_sem_t` blocking `zen_tcp_connect/send/recv/close`, and `http get <host> [path] [port]`.
*(An optional `lwIP` port remains possible later if full server-side TLS/multi-socket TCP is ever needed.)*

---

### Phase 5: Native ZenNet IPv6 Stack (`net/zen_net6.zc` — SLAAC, NDP, `ping6`, DNS `AAAA`) — Completed (Zen-C)
Add full dual-stack IPv6 support in pure **Zen-C** (`net/zen_net6.zc` + `net/include/zen_net6.h`, ~3 KB RAM) hooked into `EtherType == 0x86DD` in `net/zen_net.zc`:
- **RFC 4862 SLAAC & EUI-64 Link-Local**: Auto-derives `fe80::` from the STA MAC on `L2 link UP`, sends **Router Solicitation (`ICMPv6 133`)** to `ff02::2`, and parses **Router Advertisement (`ICMPv6 134`)** Prefix Info (`Opt 3`) to auto-configure a Global IPv6 address (`/64`) and default IPv6 router.
- **RFC 4861 Neighbor Discovery (NDP)**: 8-entry IPv6 neighbor cache + 1-packet pending TX queue; responds to **Neighbor Solicitation (`135`)** with **Neighbor Advertisement (`136`)** and resolves on-link neighbors via solicited-node multicast (`ff02::1:ffXX:XXXX`).
- **RFC 4443 Bidirectional `ping6` (`ICMPv6 128/129`)**: Answers inbound `ping -6 <esp32c6_ipv6>` and sends outbound `ping6 <host|ipv6> [n]` with RTT and Hop Limit reporting.
- **RFC 5952 Formatting & RFC 3596 DNS `AAAA`**: `zen_ip6_parse()`, `zen_ip6_format()` (`::` zero compression), and `zen_dns_resolve6()` (`TYPE=28`, exposed as `nslookup6 <domain>` and integrated into `ping6`).
- **New `zensh>` Commands**: `ifconfig` displays `inet6` (Link-Local + Global + GW6), plus `ping6 <host|ipv6> [n]`, `ndp [flush]`, and `nslookup6 <domain>`.

---

### Phase 6: Native MQTT v3.1.1 & RFC 6455 WebSocket Clients (`net/zen_mqtt.zc` & `net/zen_ws.zc`) — Completed (Zen-C)

Build lightweight, zero-dependency **MQTT v3.1.1** and **WebSocket (RFC 6455)** client stacks in pure **Zen-C** directly atop `net/zen_tcp.zc`, `net/net_utils.zc` (DNS), and `bsp/esp32c6/wpa2_crypto.zc` (`SHA-1`):

```text
net/
├── include/
│   ├── zen_mqtt.h       # MQTT v3.1.1 C/Zen-C API (connect, publish, subscribe, poll, disconnect)
│   └── zen_ws.h         # RFC 6455 WebSocket C/Zen-C API (connect, send_text/bin, recv, ping, close)
├── zen_mqtt.zc          # ~320 LOC (Zen-C): MQTT packet codec, QoS 0/1, Keep-Alive PINGREQ/PINGRESP
└── zen_ws.zc            # ~300 LOC (Zen-C): HTTP 101 Upgrade + SHA-1/Base64 verify + masked framing
```

#### 6.1 MQTT v3.1.1 Client (`net/zen_mqtt.zc`, Default TCP Port `1883`)
1. **Packet Framing & Variable-Length Encoding**:
   - Implements OASIS MQTT v3.1.1 fixed header + 1–4 byte Remaining Length encoder/decoder (`zen_mqtt_encode_len` / `zen_mqtt_decode_len`) using static TX/RX scratch buffers (~1.5 KB RAM, zero heap allocation).
2. **Session Lifecycle & Keep-Alive**:
   - `zen_mqtt_connect(host, port, client_id, user, pass, keepalive_sec, timeout_ms)`: Resolves `<host>` via `zen_dns_resolve()`, opens a `zen_tcp` socket, sends `CONNECT` (Protocol `"MQTT"`, Level `4`, Clean Session, optional Username/Password flags), and validates `CONNACK` (`return_code == 0`).
   - `zen_mqtt_poll(timeout_ms)` & background Keep-Alive: Automatically transmits `PINGREQ` (`0xC0 0x00`) before the Keep-Alive window expires and tracks `PINGRESP` (`0xD0 0x00`), while demuxing inbound `PUBLISH` frames.
   - `zen_mqtt_disconnect()`: Sends clean `DISCONNECT` (`0xE0 0x00`) and closes the underlying ZenTCP socket.
3. **Publish & Subscribe (`QoS 0` & `QoS 1`)**:
   - `zen_mqtt_publish(topic, payload, len, qos, retain)`: Sends `QoS 0` (`fire-and-forget`) or `QoS 1` (assigns monotonic 16-bit Packet ID and awaits `PUBACK` `0x40`).
   - `zen_mqtt_subscribe(topic, qos)` / `zen_mqtt_unsubscribe(topic)`: Sends `SUBSCRIBE` (`0x82`) and verifies `SUBACK` (`0x90`); supports MQTT topic filter matching (`+` single-level and `#` multi-level wildcards) and dispatches incoming `(topic, payload)` messages to user callbacks or `zensh>`.
4. **`zensh>` MQTT CLI**:
   - `mqtt connect <broker> [port] [client_id] [user] [pass]`
   - `mqtt pub <topic> <message> [qos]`
   - `mqtt sub <topic> [listen_sec]` (subscribes and prints live incoming messages for `listen_sec` seconds)
   - `mqtt status` | `mqtt disconnect`

#### 6.2 RFC 6455 WebSocket Client (`net/zen_ws.zc`, `ws://host[:port]/path`)
1. **HTTP/1.1 Upgrade Handshake & Cryptographic Verification**:
   - Reuses `wpa2_sha1_vec()` from `bsp/esp32c6/wpa2_crypto.zc` plus a compact ~45-line freestanding Base64 encoder (`zen_base64_encode`).
   - Generates a random 16-byte nonce -> 24-char Base64 `Sec-WebSocket-Key`, sends `GET <path> HTTP/1.1` with `Upgrade: websocket`, `Connection: Upgrade`, and `Sec-WebSocket-Version: 13`.
   - Parses `HTTP/1.1 101 Switching Protocols` and verifies `Sec-WebSocket-Accept == Base64(SHA1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))` per RFC 6455 §4.1.
2. **Masked Client TX & Frame Demux**:
   - **Outbound (`zen_ws_send_text` / `zen_ws_send_bin` / `zen_ws_ping` / `zen_ws_close`)**: Sets `FIN=1`, `MASK=1` (mandatory for client-to-server frames per RFC 6455 §5.3), encodes 7-bit (`<= 125`) or 16-bit (`126..65535`) payload length, generates a 4-byte masking key, and XOR-masks payload bytes into a static TX buffer.
   - **Inbound (`zen_ws_recv`)**: Parses server frames (`Text 0x1`, `Binary 0x2`, `Close 0x8`, `Ping 0x9`, `Pong 0xA`), unmasks if masked, **automatically answers server `Ping (0x9)` with a masked `Pong (0xA)`**, and returns clean `0` on `Close (0x8)`.
3. **`zensh>` WebSocket CLI**:
   - `ws connect <host> [port] [path]`
   - `ws send <message>`
   - `ws recv [timeout_s]`
   - `ws close` | `ws status`

---

### Phase 7: Native mDNS Responder & `.local` Resolver (`net/zen_mdns.zc`) — Completed (Zen-C)
- **RFC 6762 / DNS-SD Responder**: Answers `A`/`AAAA` queries for `<hostname>.local` (default `zenrtos.local`) and DNS-SD `PTR` queries for `_http._tcp.local` / `_services._dns-sd._udp.local` over `224.0.0.251:5353` (`TTL=255`, RFC 1112 multicast MAC `01:00:5E:00:00:FB`), with gratuitous announcement + RFC 2236 IGMPv2 membership report on DHCP bind.
- **Transparent `.local` Resolution**: Hooked into `zen_dns_resolve()` and `zen_dns_resolve6()` with RFC 6762 §5.4 `QU` unicast-response support so `ping`, `http`, `mqtt`, and `ws` resolve LAN `.local` peers automatically.
- **`zensh>` CLI**: `mdns [status | hostname <name> | resolve <name.local> | announce]`.

### Phase 8: TCP Passive `LISTEN` & Embedded HTTP/1.1 + WebSocket Server (`net/zen_httpd.zc`) — Completed (Zen-C)
- **ZenTCP Server Mode**: Expand [zen_tcp.zc](file:///home/mark/projects/zen-rtos/net/zen_tcp.zc) to 4 sockets with `LISTEN`/`SYN_RCVD` states, `zen_tcp_listen()`, and `zen_tcp_accept()`.
- **HTTP/1.1 + WebSocket Dashboard**: Serve a zero-RAM-cost (`.rodata` Flash) live dashboard at `http://zenrtos.local/`, JSON telemetry at `GET /api/status`, LED control at `POST /api/led`, and server-side RFC 6455 WebSocket live telemetry at `GET /ws`.
- **`zensh>` CLI**: `httpd [start [port] | stop | status]`.

### Phase 9: Native TLS 1.3 Client (`net/zen_tls.zc` -> `https://`, `wss://`, `mqtts://`) — Completed (Zen-C)
- **Freestanding Crypto (`net/zen_tls_crypto.zc`)**: `SHA-256`, `HMAC-SHA256`, `HKDF-SHA256`, `X25519`, `ChaCha20-Poly1305` (`0x1303`), and `AES-128-GCM` (`0x1301`).
- **RFC 8446 Client Handshake & Record Layer**: 1-RTT TLS 1.3 with SNI, SPKI pinning / optional X.509 verification, layered seamlessly beneath HTTP, MQTT, and WebSocket clients.

---

## 4. Target `zensh>` & Zen-C Application Experience

### 4.1 Interactive `zensh>` Commands
```text
zensh> wifi connect BigOntario MySecretPass
Associating with 'BigOntario' (WPA2-PSK)...
[wifi] Associated on Ch 11 (BSSID D4:6C:6D:A5:D0:CD, RSSI -26 dBm, 802.11ax)
[wifi] WPA2 4-way handshake complete (CCMP)
[net]  DHCP bound: IP 192.168.1.142 | Mask 255.255.255.0 | GW 192.168.1.1 | DNS 192.168.1.1

zensh> ifconfig
wlan0     Link: UP (SSID: BigOntario, Ch 11, -26 dBm, AutoReconnect: ON)
          HWaddr: 40:4C:CA:53:A2:A4
          inet:   192.168.1.142  netmask: 255.255.255.0  gw: 192.168.1.1
          dns:    192.168.1.1    dhcp lease: 86392s remaining

zensh> nslookup pool.ntp.org
Server:  192.168.1.1
Address: pool.ntp.org -> 162.159.200.1

zensh> ntp pool.ntp.org
[ntp] Synced UTC clock via 162.159.200.1: 2026-11-28 03:02:14 UTC (offset +4 ms)

zensh> ping 192.168.1.1
PING 192.168.1.1: 32 data bytes
  Reply from 192.168.1.1: seq=1 ttl=64 time=2 ms
  Reply from 192.168.1.1: seq=2 ttl=64 time=2 ms
  Reply from 192.168.1.1: seq=3 ttl=64 time=3 ms
  Reply from 192.168.1.1: seq=4 ttl=64 time=2 ms
--- 192.168.1.1 ping statistics: 4 tx, 4 rx, 0% loss, rtt min/avg/max = 2/2/3 ms ---

zensh> arp
  IPv4 Address     HW Address         Age
  192.168.1.1      D4:6C:6D:A5:D0:CD  4s

zensh> netstat
  L2 Frames : 18 rx (1842 B) | 14 tx (1196 B) | 0 drops
  Protocols : ARP=2  ICMP=8  UDP=8  DHCP=BOUND
  UDP Ports : :68 (dhcpc), :9000 (app)

zensh> udp send 192.168.1.100 9000 Hello-from-ZenRTOS!
Sent 19-byte UDP datagram to 192.168.1.100:9000

zensh> mqtt connect broker.emqx.io 1883 zenrtos-c6
[mqtt] Connected to broker.emqx.io:1883 (CONNACK ok, keepalive=60s)
zensh> mqtt pub zenrtos/telemetry {"temp":26,"uptime":42}
[mqtt] Published 23 B to 'zenrtos/telemetry' (QoS 0)
zensh> mqtt sub zenrtos/cmd/# 10
[mqtt] Subscribed to 'zenrtos/cmd/#' (listening 10s)...
  [zenrtos/cmd/led] green

zensh> ws connect echo.websocket.events 80 /
[ws] Connected to ws://echo.websocket.events:80/ (HTTP 101 verified)
zensh> ws send Hello-from-ZenRTOS-WebSocket!
[ws] Sent 29-byte text frame
zensh> ws recv 5
[ws] Text (29 B): Hello-from-ZenRTOS-WebSocket!
```

### 4.2 Zen-C Application API Example (`app/main.zc`)
```zc
import "zen_net.h" as net;
import "zen_mqtt.h" as mqtt;
import "zen_ws.h" as ws;

// Publish telemetry over MQTT and send an event frame over WebSockets
if net::zen_net_is_up() {
    if mqtt::zen_mqtt_connect("broker.emqx.io", 1883, "zenrtos-c6", NULL, NULL, 60, 3000) == 0 {
        mqtt::zen_mqtt_publish("zenrtos/telemetry", "{\"temp\":26,\"rtos\":\"ZenRTOS\"}", 28, 0, 0);
        mqtt::zen_mqtt_disconnect();
    }

    if ws::zen_ws_connect("echo.websocket.events", 80, "/", 3000) == 0 {
        ws::zen_ws_send_text("Hello from ZenRTOS!");
        ws::zen_ws_close();
    }
}
```

---

## 5. Verification & Test Plan

1. **Host Unit Tests (`make test`)**:
   - Deterministic host unit tests on Linux across all networking phases:
     - **WPA2 Crypto**: `PBKDF2-HMAC-SHA1` (IEEE 802.11i Annex H vectors) and `RFC 3394 AES-128 Key Unwrap` (NIST SP 800-38F vectors).
     - **IPv4 / UDP / DNS / SNTP / TCP**: RFC 1071 checksum, `zen_ip4_parse`/`format`, ARP reply generation, DHCPv4 parsing, DNS `A` query/response encoding, SNTP timestamp conversion, and TCP handshake/data state machine (`TEST 17`).
     - **IPv6 (`TEST 18`)**: RFC 5952 `zen_ip6_parse`/`format` (`::` compression), EUI-64 link-local derivation, SLAAC Router Advertisement prefix auto-configuration, and NDP Neighbor Solicitation -> Neighbor Advertisement reply.
     - **MQTT v3.1.1 (`TEST 19`)**: Variable-length Remaining Length codec (`1..4` bytes), `CONNECT`/`CONNACK`, `PUBLISH` (`QoS 0` & `QoS 1` + `PUBACK`), `SUBSCRIBE`/`SUBACK`, and topic wildcard filter matching (`+` and `#`).
     - **RFC 6455 WebSocket (`TEST 20`)**: Official RFC 6455 §4.2.2 `Sec-WebSocket-Accept` vector (`"dGhlIHNhbXBsZSBub25jZQ=="` -> `"s3pPLMBiTxaQ9kYGzzhZRbK+xOo="`), client XOR frame masking/unmasking (`7-bit` & `16-bit` lengths), and automatic `Ping (0x9) -> Pong (0xA)` reply.
2. **Hardware Verification on Waveshare ESP32-C6-Pico (`/dev/ttyACM0`)**:
   - `wifi connect <ssid> <pass>` associates with a WPA2-PSK router and acquires dual-stack IPv4 DHCP (`ifconfig`) + IPv6 SLAAC global address (`ping6 google.com`, `nslookup6`, `ndp`).
   - `ping <gateway_ip>`, `ping google.com`, `ntp`, and `http get example.com /` succeed with 0% packet loss.
   - `mqtt connect broker.emqx.io 1883 zenrtos-c6` + `mqtt sub` / `mqtt pub` (or local `mosquitto` on the Linux host) exchanges live `QoS 0`/`QoS 1` messages and maintains `PINGREQ`/`PINGRESP` keep-alive.
   - `ws connect` + `ws send` + `ws recv` against a local Python/Node WebSocket server or public echo server verifies `HTTP/1.1 101` `Sec-WebSocket-Accept` validation, masked TX frames, inbound text/binary frames, and Ping/Pong handling.
   - `mem` confirms `Stack Canary Check (0xDEADBEEF): PASS` across all tasks.
