# RTOS Architectural Comparison: ZenRTOS vs. FreeRTOS vs. Zephyr

This document compares **ZenRTOS** (with its native **Zen-C** networking and TLS 1.3 stack) against **FreeRTOS** (paired with its standard `lwIP` / `FreeRTOS+TCP` + `mbedTLS` / vendor SDK ecosystem) and **Zephyr RTOS**.

---

## 1. Architectural Stack Topology

```mermaid
flowchart LR
    subgraph ZEN["ZenRTOS (~13.2K LOC Total)"]
        ZA["App & Shell (Zen-C)"] --> Z7["ZenApp L7: HTTP/S, MQTT/S, WS/S, HTTPD, mDNS"]
        Z7 --> ZT["ZenTLS 1.3: X25519 + ChaCha20-Poly1305 + HKDF"]
        ZT --> ZN["ZenNet Dual-Stack: IPv4/IPv6, TCP, UDP, DHCP, SLAAC"]
        ZN --> ZW["Zen-C WPA2-PSK + Direct Hardware / RF Blob"]
        ZW --> ZK["ZenRTOS Kernel (962 LOC C11 + ~70-220 LOC Asm)"]
    end

    subgraph FREE["FreeRTOS + Vendor SDK (~260K+ LOC)"]
        FA["Application (C/C++)"] --> F7["coreMQTT / esp-mqtt / coreHTTP"]
        F7 --> FT["mbedTLS / WolfSSL (~120K LOC)"]
        FT --> FN["lwIP / FreeRTOS+TCP (~60K LOC)"]
        FN --> FW["wpa_supplicant + Vendor HAL (~80K+ LOC)"]
        FW --> FK["FreeRTOS Kernel (~11K LOC)"]
    end

    subgraph ZEPH["Zephyr RTOS (~3.5M+ LOC Repo)"]
        PA["Application (C + Devicetree + Kconfig)"] --> P7["Zephyr Net App: HTTP, MQTT, CoAP, LwM2M, Matter"]
        P7 --> PT["PSA Crypto / mbedTLS"]
        PT --> PN["Zephyr Native net_pkt / net_buf Dual-Stack"]
        PN --> PW["Unified Driver Model + wpa_supplicant + BLE/802.15.4"]
        PW --> PK["Zephyr Kernel (~50K+ LOC, MPU/Userspace/SMP)"]
    end
```

---

## 2. Side-by-Side Comparison Matrix

| Dimension | ZenRTOS (`zen-rtos`) | FreeRTOS (+ `lwIP` / `mbedTLS` / ESP-IDF) | Zephyr RTOS |
| :--- | :--- | :--- | :--- |
| **Design Philosophy** | Minimalist, vertically integrated, zero-dependency, **Zen-C** first | Micro-kernel library; bring-your-own HAL, TCP/IP, and TLS | Linux-inspired full OS with Kconfig, Devicetree & unified driver model |
| **Primary Language** | **Zen-C (`.zc`)** + C11 kernel (`kernel/rtos.c`) + minimal assembly | C90 / C99 | C11 (with Kconfig + Devicetree DSLs) |
| **Kernel Codebase** | **962 LOC** (`kernel/rtos.c`) + 3 arch ports (`CM4`, `CM7`, `RV32`) | ~10,000–12,000 LOC (`tasks.c`, `queue.c`, `timers.c`, ports) | ~50,000+ LOC core kernel (millions LOC including HALs/drivers) |
| **Net + TLS + L7 Codebase** | **7,899 LOC** pure Zen-C (`net/*.zc`, zero external libs) | ~250,000+ LOC (`lwIP` + `mbedTLS` + `wpa_supplicant` + `esp-mqtt`) | ~300,000+ LOC (native `subsys/net` + `mbedTLS` + `wpa_supplicant`) |
| **Memory Model** | **100% static** across kernel, TCP/IP, L7, and TLS (zero `malloc` fragmentation) | Static or dynamic (`heap_1`..`heap_5`); `lwIP`/`mbedTLS` typically heap-heavy | Static pools (`k_mem_slab`, `net_buf`), `mbedTLS` uses heap/arena |
| **Base RTOS Flash Size** | **21 KB – 32 KB** (`ESP32-C6`, `STM32L476`, `i.MX RT1021`) | ~15 KB – 40 KB (kernel + minimal vendor HAL) | ~35 KB – 80 KB (minimal `hello_world`) |
| **Full Wi-Fi + TLS + MQTT/HTTP/WS Flash** | **466 KB** total on ESP32-C6 (~350 KB RF blobs + **~115 KB** ZenRTOS/Net/TLS) | **~1.1 MB – 1.6 MB** (ESP-IDF Wi-Fi + lwIP + mbedTLS + MQTT/HTTP) | **~950 KB – 1.5 MB** (Zephyr Wi-Fi + net + mbedTLS) |
| **Clean Build Time** | **~2–3 seconds** (flat `Makefile` + `zc` + `clang`/`lld`) | ~30 – 90 seconds (CMake + Ninja + SDK components) | ~25 – 75 seconds (`west` + CMake + Devicetree + Kconfig) |
| **Host Unit Testing** | Native Linux binary (`make test`, **24/24 tests in < 0.2s**) | FreeRTOS POSIX port + CMock/Unity | `native_sim` + Twister test runner |
| **Supported Targets** | 3 hand-crafted ports (`STM32L476`, `NXP RT1021`, `ESP32-C6`) | 40+ CPU architectures via vendor SDKs | **700+ boards** out of the box via Devicetree |
| **Licensing** | Project-owned (100% auditable first-party code except RF blobs) | MIT | Apache 2.0 (Linux Foundation) |

---

## 3. Measured ZenRTOS Codebase Breakdown

| Subsystem | Files | Lines of Code | Notes |
| :--- | :--- | ---: | :--- |
| **Preemptive RTOS Kernel** | `kernel/rtos.c` | 962 | Priority + RR scheduler, PI mutex, semaphores, queues, timers, trace, stack canary |
| **Arch Context Switchers** | `arch/{arm,riscv}/*/context.s` | 369 | ARM Cortex-M4 (`70`), Cortex-M7 (`73`), RISC-V RV32IMAC (`226`) |
| **Dual-Stack L3/L4 Core** | `net/zen_net.zc`, `zen_net6.zc`, `zen_tcp.zc`, `net_utils.zc` | 3,457 | ARP, IPv4, DHCPv4, SLAAC/NDP IPv6, ICMPv4/v6, DNS A/AAAA, SNTP, Syslog, 4-slot TCP client/server |
| **Discovery & L7 Protocols** | `net/zen_mdns.zc`, `zen_mqtt.zc`, `zen_ws.zc`, `zen_httpd.zc` | 2,803 | RFC 6762 mDNS/DNS-SD, MQTT v3.1.1, RFC 6455 WebSocket, HTTP/1.1 + WS live dashboard |
| **TLS 1.3 Stack & Crypto** | `net/zen_tls.zc`, `zen_tls_crypto.zc` | 1,639 | RFC 8446 TLS 1.3 (`X25519`, `ChaCha20-Poly1305`, `SHA-256`, `HMAC`, `HKDF`) -> `HTTPS`/`MQTTS`/`WSS` |
| **ESP32-C6 BSP & WPA2** | `bsp/esp32c6/*.zc` | 3,945 | Bare-metal RV32 peripherals, Wi-Fi heap, WPA2-PSK (`CCMP`/`TKIP`), `zensh>` CLI |

---

## 4. Layer-by-Layer Deep Dive

### 4.1 Kernel & Real-Time Determinism
- **ZenRTOS**:
  - Designed for clarity and static predictability: O(1)/bounded task selection, priority-inheritance mutexes, counting/binary semaphores, bounded message queues, software timers, a circular event trace buffer, and `0xDEADBEEF` stack-canary watermarks in under 1,000 lines of C.
  - Every TCB, stack, queue, TCP ring buffer, and TLS record buffer is statically allocated at compile time — worst-case SRAM consumption is 100% visible via `llvm-size` before flashing.
- **FreeRTOS**:
  - Industry workhorse with **SMP** support (symmetric multiprocessing across dual-core MCUs like ESP32-S3 or RP2040/RP2350), **tickless idle** (`configUSE_TICKLESS_IDLE`) for microamp battery sleep, event groups, stream buffers, and **FreeRTOS-MPU** memory protection.
- **Zephyr**:
  - Full OS kernel offering **MPU/MMU hardware userspace isolation** (`CONFIG_USERSPACE`), thread resource pools, hierarchical device power management (`PM`), system workqueues, compile-time Devicetree initialization ordering, and SMP.

### 4.2 Networking & Security (`TCP/IP` + `TLS`)
- **ZenRTOS**:
  - Vertically integrated in pure **Zen-C**: WPA2-PSK -> Ethernet II -> IPv4/IPv6 -> TCP Client & Passive `LISTEN` -> TLS 1.3 -> `HTTP`/`HTTPS`, `MQTT`/`MQTTS`, `WS`/`WSS`, `mDNS`, and an XIP-Flash web dashboard.
  - **Intentional Trade-offs**: To keep the entire network + TLS stack under 8,000 LOC and ~115 KB of code with zero heap, ZenRTOS omits TCP out-of-order segment reassembly, Cubic/Reno congestion window scaling, IPv4/IPv6 fragmentation, TLS 1.2 legacy ciphers, and full ASN.1 X.509 CA chain verification.
- **FreeRTOS (`lwIP` + `mbedTLS`)**:
  - Full POSIX/BSD sockets compatibility, TCP SACK/window scaling/out-of-order reassembly, TLS 1.2 & 1.3 with full X.509 certificate chain validation, `AES-GCM` hardware acceleration, and WPA3-SAE — at ~8–10x the Flash footprint and dynamic heap complexity.
- **Zephyr**:
  - Native zero-copy `net_pkt`/`net_buf` architecture with first-class **BLE**, **IEEE 802.15.4 / Thread / OpenThread**, **Matter**, **CoAP / LwM2M**, **CAN / CANopen**, and **PSA Crypto** integration.

### 4.3 Developer Experience, Build Speed & Debuggability
- **ZenRTOS**:
  - Zero build-system magic: one readable `Makefile` transpiles `.zc` -> C via `zc --freestanding` and links bare-metal ELF binaries with `clang`/`lld` in **~2–3 seconds**.
  - When a hardware quirk occurs (such as ESP32-C6 APB crypto key-RAM requiring 32-bit word writes), there are no opaque middleware layers between your code and the silicon.
  - Deterministic single-process Linux host test suite (`make test`) runs **24 end-to-end kernel, crypto, IPv4/IPv6, TCP, MQTT, WebSocket, mDNS, HTTP server, and TLS 1.3 tests in < 200 ms**.
- **FreeRTOS**:
  - Lowest friction when working inside an MCU vendor's official IDE/SDK (ESP-IDF, STM32CubeIDE, MCUXpresso), backed by decades of tutorials and commercial trace tools (Percepio Tracealyzer, SEGGER SystemView).
- **Zephyr**:
  - Steepest learning curve (mastering Devicetree `.dts`/`.overlay` bindings, Kconfig symbol dependencies, and `west`), but highest portability payback when maintaining one firmware codebase across many hardware revisions and silicon vendors.

---

## 5. When to Choose Each

1. **Choose ZenRTOS when:**
   - You want **100% stack ownership, zero heap fragmentation, instant 2-second builds, and modern Zen-C safety/ergonomics** on targeted microcontrollers where auditing every line of kernel, TCP/IP, and TLS 1.3 code is valuable.
   - You are building deterministic IoT sensors, controllers, gateways, or educational/research systems without megabytes of third-party SDK bloat.

2. **Choose FreeRTOS when:**
   - You want a battle-tested micro-kernel inside a chip vendor's official SDK (such as ESP-IDF on dual-core ESP32-S3 or STM32Cube), need full X.509 PKI / WPA3 / AWS IoT qualification out of the box, or have a path toward commercial functional-safety certification (`SafeRTOS` IEC 61508 / ISO 26262).

3. **Choose Zephyr RTOS when:**
   - You are building a multi-board commercial product requiring **rich non-IPv4/Wi-Fi subsystems out of the box** — such as **BLE, Thread/Matter, USB host/device, CAN bus, LittleFS/FAT filesystems, and MCUboot signed OTA updates** — and want hardware abstraction across hundreds of boards via Devicetree.
