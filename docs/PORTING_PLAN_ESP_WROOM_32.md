# Integration Plan & Architecture: ZenRTOS on ESP-WROOM-32 (Xtensa LX6)

**Target Module / Board:** Espressif **ESP-WROOM-32** (`ESP32-D0WDQ6` / `ESP32-D0WD-V3`, e.g., ESP32-DevKitC / NodeMCU-32S / DOIT DevKit V1)  
**CPU Architecture:** Dual-Core 32-bit **Tensilica Xtensa LX6** (`PRO_CPU` + `APP_CPU`) @ up to 240 MHz  
**Languages:** Zen-C (`.zc`), Freestanding C11 (`.c`), Xtensa Assembly (`.S`)  
**Toolchain:** Zen-C Transpiler (`zc`) + Espressif Bare-Metal `xtensa-esp-elf-gcc` (`-ffreestanding -nostdlib`)  
**OS Dependencies:** **Zero** (No ESP-IDF runtime, no FreeRTOS, no Newlib)

---

## 1. Executive Summary & Architectural Comparison

Adding **ESP-WROOM-32** introduces a **third CPU instruction set architecture (`Xtensa LX6`)** to ZenRTOS alongside `ARMv7E-M` (`STM32L476`, `NXP RT1021`) and `RISC-V RV32IMAC` (`ESP32-C6-Pico`). Although both `ESP32-C6` and `ESP-WROOM-32` are Espressif wireless SoCs, they differ fundamentally across CPU ISA, bus topology, boot protocol, interrupt controller, and serial console hardware:

| Subsystem | STM32L476RG (Existing) | NXP RT1021 (Existing) | ESP32-C6-Pico (Existing) | **ESP-WROOM-32 (New Port)** |
| :--- | :--- | :--- | :--- | :--- |
| **CPU Core & ISA** | ARM Cortex-M4 (`Thumb-2`) @ 4 MHz | ARM Cortex-M7 (`Thumb-2`) @ 24/500 MHz | RISC-V (`RV32IMAC`) @ 160 MHz | **Xtensa LX6 (`PRO_CPU` active, `APP_CPU` parked) @ 160 / 240 MHz** |
| **Register File & ABI** | 16 GPRs (`R0–R15`), AAPCS | 16 GPRs (`R0–R15`), AAPCS | 32 GPRs (`x0–x31`), `ilp32` | **64 physical ARs (`16-reg rotating window`), Windowed ABI (`call4`/`call8`)** |
| **Compiler Backend** | `clang --target=arm-none-eabi` | `clang --target=arm-none-eabi` | `clang --target=riscv32-unknown-elf` | **`xtensa-esp-elf-gcc -mlongcalls`** *(upstream Clang 19 lacks Xtensa frontend)* |
| **Bus Architecture** | Harvard XIP + Unified SRAM | ITCM + DTCM + OCRAM + FlexSPI | Unified RWX HP SRAM (`0x40800000`) | **Strict Split Bus: `IRAM` (`0x40080000` X-only, 32b-aligned) + `DRAM` (`0x3FFB0000` RW-only)** |
| **SPI Flash & Boot** | Internal `1 MB` @ `0x08000000` | External `8 MB` @ `0x60000000` (`FCB`+`IVT`) | `4 MB` Direct-Boot magic `0xAEDB041D` @ `0x0000` | **`4 MB` SPI NOR; `0xE9` multi-segment image @ Flash `0x1000` (`chip_id=0x0000`)** |
| **Boot Watchdogs** | Disabled at reset | `RTWDOG` + `WDOG1` enabled | `TIMG0`, `LP_WDT`, `SWD` enabled | **`TIMG0 WDT`, `TIMG1 WDT`, and `RTC_CNTL WDT` enabled by ROM at reset** |
| **Context Switcher** | `PendSV_Handler` (`SCB_ICSR`) | `PendSV_Handler` (`SCB_ICSR`) | `CLINT_MSIP` (`0x20001800`, Slot 3) | **Xtensa Internal Software IRQ #7 (`INTSET` / `INTCLEAR` bit 7, Level 1)** |
| **1000 Hz Tick Timer** | `SysTick` (`0xE000E010`) | `SysTick` (`0xE000E010`) | `CLINT_MTIME` / `MTIMECMP` (Slot 7) | **Xtensa Core Cycle Timer (`CCOUNT` SR 234 + `CCOMPARE0` SR 240, IRQ #6, Level 1)** |
| **Idle Instruction** | `wfi` | `wfi` | `wfi` | **`waiti 0`** *(Xtensa equivalent of `wfi`)* |
| **Serial Console** | `USART2` (`PA2`/`PA3`) | `LPUART1` (`AD_B0_06`/`07`) | Internal USB-Serial/JTAG (`/dev/ttyACM0`) | **`UART0` (`0x3FF40000`, `GPIO1` TX / `GPIO3` RX -> USB-UART bridge `/dev/ttyUSB0`)** |
| **Onboard User LED** | `PA5` | `GPIO1_IO05` | `GPIO8` (`WS2812B`) | **`GPIO2`** *(standard blue LED on ESP-WROOM-32 DevKits)* |
| **Radios Available** | None | None | Wi-Fi 6 + BLE 5.3 + 802.15.4 | **Wi-Fi 4 (`802.11b/g/n`) + Classic BT / BLE 4.2** *(No 802.15.4)* |

---

## 2. System Architecture Overview

```mermaid
flowchart TD
    subgraph AppLayer["1. Portable Zen-C Application & Middleware (Unchanged)"]
        APP["app/main.zc (Sensor, Telemetry, BlinkLED, Shell Tasks)"]
        STACKS["Optional Tiers: storage/zen_kv.zc, zen_fs.zc, ota/zen_ota.zc, net/zen_*.zc, ble/zen_ble*.zc"]
    end

    subgraph BSPLayer["2. ESP-WROOM-32 Board Support Package (bsp/esp32/)"]
        ESPZC["esp32.zc: Watchdogs, 160/240 MHz PLL, UART0 Console, GPIO2 LED, zensh> Shell"]
        FLASH["Phase 2+: flash_hal.c (ROM SPI Flash XIP Cache-Safe Wrapper)"]
        WIRELESS["Phase 3+: wifi_osi.c & ble_osi.c (ESP32 Xtensa Radio Blob Adapters)"]
    end

    subgraph KernelLayer["3. ZenRTOS Microkernel (kernel/rtos.c)"]
        SCHED["O(1) 32-Priority Scheduler, Mutex PI, Semaphores, Queues, Software Timers"]
        KHOOKS["#elif defined(RTOS_ARCH_XTENSA): rsil/wsr.ps IRQ Lock, INTSET SW1, CCOMPARE0 Tick, waiti 0"]
    end

    subgraph ArchLayer["4. Xtensa LX6 Architecture Port (arch/xtensa/lx6/)"]
        VEC["vectors.S: VECBASE @ 0x40080000 (WindowOverflow/Underflow 4/8/12 + Level 1..7 + Exception Vectors)"]
        CTX["context.S: Window Spill, Solicited/Interrupt Context Frame, 4 KB Nested ISR Stack, DPORT IRQ Dispatch"]
    end

    subgraph SiliconLayer["5. ESP-WROOM-32 Silicon (ESP32-D0WDQ6 / D0WD-V3)"]
        PRO["PRO_CPU (Core 0 Running ZenRTOS) | APP_CPU (Core 1 Clock-Gated & Reset)"]
        MEM["IRAM 128 KB (0x40080000) | DRAM 192..320 KB (0x3FFB0000) | 4 MB SPI Flash (IROM/DROM Cache MMU)"]
        PERIPH["UART0 (0x3FF40000) | GPIO/IO_MUX (0x3FF44000) | TIMG0/1 & RTC_CNTL | DPORT (0x3FF00000)"]
    end

    APP --> ESPZC
    APP --> SCHED
    STACKS --> FLASH
    STACKS --> WIRELESS
    ESPZC --> PERIPH
    SCHED --> KHOOKS
    KHOOKS --> CTX
    VEC --> CTX
    CTX --> PRO
    PRO --> MEM
    PRO --> PERIPH
```

---

## 3. Core Technical Design Decisions

### 3.1 Toolchain Selection & ABI (`Windowed` vs. `Call0`)

1. **Why `xtensa-esp-elf-gcc` Instead of System `clang`**:
   - Empirical check on the host system (`Ubuntu clang 19.1.7`): while `llc` lists an experimental `xtensa` backend, Clang's frontend driver rejects `--target=xtensa` / `--target=xtensa-unknown-elf` (`error: unknown target triple`), and `ld.lld` lacks Xtensa literal-pool/branch relaxation.
   - ZenRTOS's two-stage build (`zc transpile --freestanding` -> `.c` -> target C compiler) makes compiler swapping completely seamless: `zc` continues transpiling `.zc` files to freestanding C11, and Espressif's standalone **`xtensa-esp-elf-gcc`** toolchain compiles the C11 + `.S` sources into `zen_rtos_esp32.elf`.
   - A helper script `scripts/fetch_esp32_toolchain.sh` will auto-download the pinned standalone Espressif `xtensa-esp-elf` Linux tarball into gitignored `third_party/xtensa-esp-elf/` if `xtensa-esp-elf-gcc` is not already on `PATH`.

2. **Why Native `Windowed ABI` (`-mabi=windowed -mlongcalls`)**:
   - Xtensa LX6 implements a **64-register physical file (`AR0..AR63`)** accessed via a rotating 16-register window (`a0..a15`) using `entry sp, N` and `retw` instructions.
   - Although `-mabi=call0` avoids window spill handlers, **all ESP32 Mask ROM routines (`0x40000000`, e.g., SPI Flash and Cache MMU APIs) and Espressif's prebuilt `esp32` Wi-Fi/BLE static archives are compiled exclusively with Windowed ABI**.
   - Designing `arch/xtensa/lx6/` directly for **Windowed ABI** from Day 1 avoids rewriting the entire port later and guarantees 100% binary compatibility with ESP32 Mask ROM functions and future Wi-Fi/BLE blobs.

---

### 3.2 Split Instruction/Data Bus & Memory Map (`IRAM` vs. `DRAM`)

Unlike `ESP32-C6` where `0x40800000` is unified RWX memory, the original **ESP32 strictly separates Instruction RAM and Data RAM**:
- **Instruction Bus (`IRAM`, `0x40080000 .. 0x4009FFFF`, 128 KB `SRAM0`)**:
  - Supports instruction fetch and **32-bit word-aligned loads/stores only**. Any 8-bit or 16-bit access (`l8ui`, `l16ui`, `s8i`, `s16i`) triggers `LoadStoreErrorCause` (`EXCCAUSE = 3`)!
  - Compiler flag `-mtext-section-literals` places 32-bit constant pools inline in `.iram1`/`.text` (fetched via 32-bit `l32r`), while all C strings and byte arrays (`.rodata`) MUST be placed in `DRAM` (or `DROM`).
- **Data Bus (`DRAM`, `0x3FFB0000 .. 0x3FFDFFFF`, 192 KB safe boot `SRAM2`, expandable to `0x3FFFFFFF` = 320 KB)**:
  - Supports 8/16/32-bit data reads and writes, **non-executable**.
  - Note: During cold boot / serial download, the ESP32 Mask ROM bootloader uses `0x3FFE0000 .. 0x3FFFFFFF` (`SRAM1`) for its own stack and buffers. Linking `.rodata`, `.data`, `.bss`, task stacks, and `_estack` (`0x3FFE0000`) inside **`0x3FFB0000 .. 0x3FFDFFFF` (192 KB)** allows the 1st-stage Mask ROM bootloader to load and boot ZenRTOS directly from SPI Flash `@ 0x1000` **without needing a 2nd-stage bootloader**! Once `main()` is running, `0x3FFE0000 .. 0x3FFFFFFF` (128 KB) becomes available as general-purpose heap (e.g., for Phase 3 Wi-Fi/BLE).

#### Tier 1 Memory Layout (`bsp/esp32/link.ld` — Direct 1st-Stage ROM Boot, Zero 2nd-Stage Bootloader)

```text
Instruction Bus: Internal SRAM0 (IRAM: 0x40080000 .. 0x4009FFFF, 128 KB)
┌──────────────────────────────────────────────────────────────────────────┐
│ 0x40080000  .iram0.vectors (1 KB, 1024-byte VECBASE aligned)             │
│             - +0x000..0x17F: WindowOverflow4/8/12 & WindowUnderflow4/8/12│
│             - +0x180..0x2FF: Level 2..6 & NMI Vectors                    │
│             - +0x300: KernelExceptionVector                              │
│             - +0x340: UserExceptionVector (Level-1 IRQs + Faults)        │
│             - +0x3C0: DoubleExceptionVector                              │
│ 0x40080400  .iram0.text (.literal*, .text*,startup.S, context.S, rtos.c) │
└──────────────────────────────────────────────────────────────────────────┘

Data Bus: Internal SRAM2 (DRAM: 0x3FFB0000 .. 0x3FFDFFFF, 192 KB Boot-Safe)
┌──────────────────────────────────────────────────────────────────────────┐
│ 0x3FFB0000  .dram0.rodata (.rodata*, format strings, lookup tables)      │
│             .dram0.data   (Initialized globals)                          │
│             .dram0.bss    (TCBs, task stacks, 4 KB g_isr_stack)          │
│     ...     Free DRAM                                                    │
│ 0x3FFE0000  _estack (Initial boot stack top before scheduler starts)     │
├──────────────────────────────────────────────────────────────────────────┤
│ 0x3FFE0000..0x3FFFFFFF (128 KB SRAM1: Reclaimed post-boot for Wi-Fi heap)│
└──────────────────────────────────────────────────────────────────────────┘
```

*(In **Tier 2 / XIP mode (`link_xip.ld`)**, `bsp_init_flash_cache()` invokes ESP32 Mask ROM `Cache_Read_Enable()` to map SPI Flash `0x10000+` into `IROM` `@ 0x400D0000` (3.2 MB) and `DROM` `@ 0x3F400000` (4 MB), keeping only vectors, `context.S`, `flash_hal.c`, and Wi-Fi ISR hot paths in `IRAM`.)*

---

### 3.3 Xtensa LX6 Context Frame, Window Spill, & Interrupt Flow (`arch/xtensa/lx6/`)

#### 3.3.1 Solicited & Preemptive Context Frame (128 Bytes, 16-Byte Aligned)
Every suspended ZenRTOS task on Xtensa LX6 stores its `sp` (`a1`) at **offset `0` of `tcb_t`** (`current_tcb->sp`), pointing to a deterministic **32-word (128-byte)** context frame allocated below the task's mandatory 16-byte Xtensa ABI base save area:

| Word Offset | Byte Offset | Register | Purpose |
| :--- | :--- | :--- | :--- |
| `sp[0]` | `0` | `PC` (`EPC1`) | Task instruction pointer to resume via `rfe` |
| `sp[1]` | `4` | `PS` | Processor State (`0x00040020`: `WOE=1`, `UM=1`, `EXCM=0`, `INTLEVEL=0`, `CALLINC` preserved) |
| `sp[2..17]` | `8..68` | `a0 .. a15` | Full 16-register current window (`a0`=RA, `a1`=original pre-frame `sp`, `a6`=`arg` on `call4` entry) |
| `sp[18]` | `72` | `SAR` | 6-bit Shift Amount Register (SR 3) |
| `sp[19]` | `76` | `LBEG` | Zero-Overhead Loop Begin Address (SR 0) |
| `sp[20]` | `80` | `LEND` | Zero-Overhead Loop End Address (SR 1) |
| `sp[21]` | `84` | `LCOUNT` | Zero-Overhead Loop Iteration Count (SR 2) |
| `sp[22]` | `88` | `EXCCAUSE` | Saved exception cause (SR 232, used by `rtos_fault_capture`) |
| `sp[23]` | `92` | `EXCVADDR` | Saved fault virtual address (SR 238, used by `rtos_fault_capture`) |
| `sp[24..27]` | `96..108` | Reserved | Alignment / future coprocessor state |
| `sp[28..31]` | `112..124` | Base Save Area | **Mandatory 16-byte Xtensa Windowed ABI spill area** (`a0..a3` of callee frame) |

> **Critical Xtensa Windowed ABI Detail on Task Startup (`rtos_task_create`)**:
> Functions compiled with `-mabi=windowed` begin with `entry a1, <framesize>`, which rotates `WindowBase` by `PS.CALLINC`!
> By initializing a new task's `PS = 0x00050020` (`WOE=1` bit 18, **`CALLINC=1` bit 16** simulating a `call4`, `UM=1` bit 5), setting **`a6 = (uint32_t)arg`** (which becomes **`a2`**, the first parameter register, after `entry` rotates the window by 4 registers!), and **`a4 = (0x1 << 30) | ((uintptr_t)rtos_task_exit_hook & 0x3FFFFFFF)`** (which becomes `a0` after rotation), the C task function's `entry sp, N` instruction executes natively with zero wrapper thunks!

#### 3.3.2 Window Spill on Context Switch
Before switching `current_tcb -> next_tcb`, any live caller register windows belonging to the outgoing task that are still resident in the physical 64-register file (`WindowStart` bits other than `1 << WindowBase`) **must be spilled to the outgoing task's stack** so the incoming task starts with a clean `WindowStart = (1 << WindowBase)`:
1. Inside the Level-1 exception handler (with `PS.INTLEVEL = 3` and `PS.EXCM = 0`, `PS.WOE = 1`), invoke the compact inline register-window spill routine (`xtensa_spill_windows`) to flush all older windows onto the outgoing task's stack frames via their ABI base save areas.
2. Save `current_tcb->sp = sp`, switch `current_tcb = next_tcb`, load `sp = current_tcb->sp`, set `WindowBase = 0` and `WindowStart = 1`, restore `SAR`, `LBEG`, `LEND`, `LCOUNT`, `EPC1`, `PS` (with `PS.EXCM = 1`), and `a0..a15`, then execute `rfe`!

#### 3.3.3 Interrupt Routing & Nested ISR Stack
- **Critical Sections (`rtos_irq_save` / `rtos_irq_restore`)**:
  - `rsil flags, 3` atomically reads current `PS` and raises `PS.INTLEVEL` to `3` (`XCHAL_EXCM_LEVEL`), masking all OS-aware Level 1–3 interrupts.
  - `wsr flags, ps; rsync` restores the exact prior interrupt mask state.
- **Level-1 Interrupt Dispatch (`UserExceptionVector` `@ VECBASE + 0x340`)**:
  - When `EXCCAUSE == 4` (`Level1InterruptCause`), read `INTERRUPT & INTENABLE`:
    1. **Bit 7 (`SW1` Software Interrupt)**: Clear `INTCLEAR = (1 << 7)` and perform deferred context switch (`current_tcb -> next_tcb`).
    2. **Bit 6 (`CCOMPARE0` Cycle Timer)**: Switch to dedicated 4 KB `g_isr_stack` (if `g_isr_nest_depth == 0`), call `bsp_ack_ccount_timer()` + `SysTick_Handler()`, unwind `g_isr_stack` (performing any pending `next_tcb` switch on outermost exit), and `rfe`.
    3. **Other Bits (e.g., Bit 13 `UART0`)**: Switch to `g_isr_stack`, call `bsp_xtensa_irq_dispatch(pending_mask)`, unwind `g_isr_stack`, and `rfe`.
- **Synchronous Fault Capture (`EXCCAUSE != 4`)**:
  - Captures `EPC1`, `EXCCAUSE`, `EXCVADDR`, `PS`, and `a2..a7` into `g_fault_info` via `rtos_fault_capture()` for post-mortem debugging.

---

### 3.4 ESP-WROOM-32 Hardware Peripherals & Dual-Core Strategy

1. **Dual-Core Handling (`PRO_CPU` + `APP_CPU`)**:
   - At power-on reset, ESP32's ROM bootloader runs `PRO_CPU` (Core 0) and holds `APP_CPU` (Core 1) stalled/clock-gated.
   - `bsp_early_init()` explicitly clears `DPORT_APPCPU_CTRL_B_REG` (`0x3FF00030` bit 0 = `0`, clock gate off) and asserts `DPORT_APPCPU_CTRL_A_REG` (`0x3FF0002C` bit 0 = `1`, reset held) so Core 1 consumes zero dynamic power and never contends on buses.
2. **Watchdog Unlock & Disable (`bsp_early_init`)**:
   - Unlock & disable **Timer Group 0 MWDT**: `0x3FF5F064 = 0x50D83AA1`, `0x3FF5F048 = 0`.
   - Unlock & disable **Timer Group 1 MWDT**: `0x3FF60064 = 0x50D83AA1`, `0x3FF60048 = 0`.
   - Unlock & disable **RTC Watchdog (`RWDT`)**: `0x3FF480A4 = 0x50D83AA1`, `0x3FF4808C = 0`.
3. **Clock Configuration (Deterministic 40 MHz XTAL -> Optional 160 / 240 MHz PLL)**:
   - ESP-WROOM-32 integrates a **40 MHz crystal oscillator** (`XTAL`), which is the native ESP32 Mask ROM boot clock (`CPU_CLK = 40 MHz`, `APB_CLK = 40 MHz`).
   - Milestone 1 runs deterministically on the **40 MHz XTAL** (`ESP32_CPU_FREQ_HZ = 40000000` -> `CCOMPARE0` step = `40,000` cycles = exact `1.000 ms`, `UART0` fractional divider = `347.22` = exact `115200 bps`) with zero RF/BBPLL calibration risk across all ESP32 silicon revisions. Phase 2+ (Wi-Fi/BLE) switches to 160/240 MHz BBPLL once `libphy.a` / ROM `rom_i2c_writeReg` PLL calibration is initialized.
4. **Serial Console (`UART0` `@ 0x3FF40000`, 115200 8N1)**:
   - `ESP-WROOM-32` DevKits wire `GPIO1` (`U0TXD`) and `GPIO3` (`U0RXD`) to an onboard USB-UART bridge (`/dev/ttyUSB0`).
   - Program `UART0_CLKDIV_REG` (`0x3FF40014`) = `((apb_freq_hz << 4) + (baud / 2)) / baud`, configure 8N1 in `UART0_CONF0_REG` (`0x3FF40020` = `0x1C`), and route `DPORT_PRO_UART_INTR_MAP_REG` (`0x3FF0018C`) -> CPU Interrupt #13 (Level 1) to feed the 128-byte `g_uart_rx_buf` ring buffer for `zensh>`.
5. **User LED (`GPIO2` `@ 0x3FF44000`)**:
   - Configure `IO_MUX_GPIO2_REG` (`0x3FF49040`) to GPIO function (`MCU_SEL = 2`, pull-down disabled), enable output via `GPIO_ENABLE_W1TS_REG` (`0x3FF44024` = `1 << 2`), and toggle via `GPIO_OUT_W1TS_REG` / `GPIO_OUT_W1TC_REG` (`0x3FF44008` / `0x3FF4400C`).

---

## 4. Layer-by-Layer Impact Matrix & Target File Layout

| Layer | Files Affected | Planned Changes |
| :--- | :--- | :--- |
| **Kernel (`kernel/`)** | `kernel/rtos.c` | Add `#elif defined(RTOS_ARCH_XTENSA)` in 4 places: (1) `rtos_irq_save`/`restore` (`rsil`/`wsr.ps`) + `rtos_trigger_pendsv` (`wsr.intset` bit 7) + fault CSR macros, (2) `waiti 0` in `rtos_idle_task()`, (3) 32-word Windowed-ABI initial stack frame in `rtos_task_create_ex()`, (4) `bsp_start_ccount_timer()` + `INTENABLE` bit 6 & 7 in `rtos_start()`. **`kernel/include/rtos.h` requires zero changes.** |
| **Arch (`arch/`)** | `arch/xtensa/lx6/vectors.S`, `arch/xtensa/lx6/context.S` | **[NEW]** 1 KB `VECBASE` vector table (including Xtensa hardware register-window overflow/underflow handlers `4/8/12`) + context switcher, window spill routine, 4 KB nested ISR stack, and fault capture trampoline. |
| **BSP (`bsp/esp32/`)** | `link.ld`, `startup.S`, `esp32.zc`, `openocd.cfg` | **[NEW]** Split `IRAM`/`DRAM` linker script, `_start` entry (`VECBASE`, `.bss` zeroing, `PS` setup), and full Zen-C BSP (`watchdogs`, clocks, `UART0` ISR, `GPIO2` LED, and `zensh>` shell commands including `reboot` via `RTC_CNTL_OPTIONS0_REG` SW_SYS_RST). |
| **Tooling (`scripts/`)** | `scripts/fetch_esp32_toolchain.sh`, `scripts/esp32_load.py` | **[NEW]** Auto-fetcher for standalone `xtensa-esp-elf-gcc` + zero-dependency Python SLIP programmer building valid ESP32 (`chip_id=0x0000`) `0xE9` multi-segment images for Flash `@ 0x1000` or direct `--ram` boot over `/dev/ttyUSB0`. |
| **App & Middleware** | `app/main.zc`, `net/*.zc`, `ble/*.zc`, `storage/*.zc`, `ota/*.zc` | **Zero changes required.** `app/main.zc` already queries `bsp_get_cpu_freq_hz()` dynamically. |
| **Build (`Makefile`)** | `Makefile` | Add `esp32` transpilation & build target (`build/zen_rtos_esp32.elf` / `.bin`), `flash-esp32`, and `shell-esp32` (`/dev/ttyUSB0`), preserving all existing STM32, ESP32-C6, RT1021, and Linux host targets. |

```text
zen-rtos/
├── arch/
│   ├── arm/cortex-m4/context.s          # Unchanged (STM32L476)
│   ├── arm/cortex-m7/context.s          # Unchanged (NXP RT1021)
│   ├── riscv/rv32/context.s             # Unchanged (ESP32-C6)
│   └── xtensa/lx6/                      # [NEW] Xtensa LX6 Architecture Port
│       ├── vectors.S                    # [NEW] VECBASE window spill/fill + exception/IRQ vectors
│       └── context.S                    # [NEW] rtos_start_first_task, window spill, SW1 & CCOMPARE0 ISR
├── bsp/
│   ├── stm32l476/                       # Unchanged
│   ├── esp32c6/                         # Unchanged
│   ├── rt1021/                          # Unchanged
│   └── esp32/                           # [NEW] ESP-WROOM-32 Board Support Package
│       ├── link.ld                      # [NEW] IRAM (0x40080000) + DRAM (0x3FFB0000) linker script
│       ├── startup.S                    # [NEW] _start, VECBASE install, APP_CPU park, .bss init
│       ├── esp32.zc                     # [NEW] WDTs, PLL/XTAL clock, UART0 ISR, GPIO2 LED, zensh>
│       └── openocd.cfg                  # [NEW] ESP32 JTAG OpenOCD config (FT2232 / ESP-Prog)
├── scripts/
│   ├── fetch_esp32_toolchain.sh         # [NEW] Standalone xtensa-esp-elf-gcc downloader
│   └── esp32_load.py                    # [NEW] Multi-segment ELF -> ESP32 0xE9 Flash (@ 0x1000) / RAM loader
├── docs/
│   └── PORTING_PLAN_ESP_WROOM_32.md     # [THIS DOCUMENT]
├── kernel/rtos.c                        # [UPDATE] Add #elif defined(RTOS_ARCH_XTENSA) hooks
└── Makefile                             # [UPDATE] Add esp32, flash-esp32, shell-esp32 rules
```

---

## 5. Phased Implementation & Verification Roadmap

### Milestone 1: Core Bare-Metal ZenRTOS Port (`make esp32`) — *Immediate Scope*

1. **Phase 1 — Toolchain & Build Plumbing**:
   - Create `scripts/fetch_esp32_toolchain.sh` to provision `xtensa-esp-elf-gcc` (if absent from `PATH`).
   - Verify `zc transpile --freestanding` output compiles cleanly under `xtensa-esp-elf-gcc -mlongcalls -mtext-section-literals -ffreestanding -nostdlib`.
2. **Phase 2 — Linker Script, Boot Loader Script, & Watchdog Survival**:
   - Implement `bsp/esp32/link.ld` (`IRAM` `@ 0x40080000`, `DRAM` `@ 0x3FFB0000`), `bsp/esp32/startup.S`, and `scripts/esp32_load.py` (parsing ELF `PT_LOAD` segments into a valid `0xE9` ESP32 image at Flash `0x1000` or RAM).
   - Bring up `bsp_early_init()` (park `APP_CPU`, disable `TIMG0`/`TIMG1`/`RTC` WDTs) and `UART0` (`115200 8N1`), verifying stable continuous output beyond 5 seconds without watchdog resets.
3. **Phase 3 — Xtensa LX6 Vectors, Window Spill, & Kernel Hooks**:
   - Implement `arch/xtensa/lx6/vectors.S` (`WindowOverflow4/8/12`, `WindowUnderflow4/8/12`, `UserExceptionVector`), `arch/xtensa/lx6/context.S`, and `#elif defined(RTOS_ARCH_XTENSA)` in `kernel/rtos.c`.
   - Verify `rtos_start_first_task()` transitions cleanly into `PS.UM = 1`, `PS.WOE = 1`, `PS.INTLEVEL = 0`, and passes `void *arg` accurately across `entry sp, N`.
4. **Phase 4 — `CCOMPARE0` 1000 Hz Preemptive Tick, `SW1` Yield, & `zensh>` Shell**:
   - Implement `bsp/esp32/esp32.zc` (`CCOUNT`/`CCOMPARE0` 1 ms tick, `UART0` RX interrupt ring buffer, `GPIO2` LED control, and full `zensh>` shell: `help`, `ps`, `trace`, `sensor`, `mem`, `led`, `log`, `fault`, `uptime`, `clear`, `reboot`).
5. **Phase 5 — Host Regression & Target Bring-Up Verification**:
   - Confirm `make test`, `make build` (`STM32L476`), `make esp32c6`, and `make rt1021` pass with **zero regressions**.
   - Confirm `make esp32` builds cleanly, `llvm-readelf -l build/zen_rtos_esp32.elf` shows strict `IRAM`/`DRAM` separation (zero `.rodata` in `IRAM`!), and `Stack Canary Check (0xDEADBEEF): PASS` holds under full preemptive load + deep call chains (>16 nested calls exercising Xtensa window overflow/underflow traps).

---

### Milestone 2 (Follow-On Optional Phases): Storage, OTA, Wi-Fi 4, & BLE 4.2

Once Milestone 1 (`make esp32`) is verified, ESP-WROOM-32 can unlock the rest of ZenRTOS's Zen-C middleware stack in two modular follow-on phases:

- **Phase 6 — Flash Cache MMU XIP + `ZenKV` / `ZenFS` / `ZenOTA` (`bsp/esp32/flash_hal.c`)**:
  - Enable `PRO_CPU` Flash Cache MMU (`IROM @ 0x400D0000`, `DROM @ 0x3F400000`) via ESP32 Mask ROM APIs (`esp32.rom.ld`).
  - Wrap ROM `esp_rom_spiflash_erase_sector` / `write` / `read` inside an `.iram0.text` critical section (`Cache_Read_Disable(0)` -> SPI op -> `Cache_Read_Enable(0)`), immediately enabling `storage/zen_kv.zc`, `storage/zen_fs.zc`, and `ota/zen_ota.zc`.
- **Phase 7 — Bare-Metal Wi-Fi (`802.11b/g/n`) & BLE 4.2 (`make esp32-wifi`)**:
  - Fetch `esp32` Xtensa static archives (`libnet80211.a`, `libpp.a`, `libcore.a`, `libcoexist.a`, `libphy.a`, `librtc.a`, `libbtdm_app.a`) + `esp32.rom.*.ld`.
  - Adapt `wifi_osi.c` (`DPORT_WIFI_CLK_EN_REG`, `DPORT_PRO_WIFI_MAC_INTR_MAP_REG`, 128 KB reclaimed `SRAM1` Wi-Fi heap `@ 0x3FFE0000`) and `ble_osi.c` (`VHCI`), connecting directly to `net/zen_net.zc`, `zen_tcp.zc`, `zen_tls.zc`, `zen_mqtt.zc`, `zen_httpd.zc`, and `ble/zen_ble*.zc`.
  - *(Note: `ieee802154/zen_154.zc` remains excluded on `esp32` since ESP-WROOM-32 hardware has no 802.15.4 radio.)*

---

## 6. Open Decisions & Hardware Parameters to Confirm Before Coding

Before proceeding to implementation, please confirm your preferences on the following four items:

1. **Initial Scope**:
   - Start with **Milestone 1 (`make esp32`: Core Xtensa LX6 RTOS kernel port + `UART0` + `GPIO2` LED + `zensh>` shell + `esp32_load.py`)** first, or also include **Milestone 2 (Flash Storage / OTA / Wi-Fi / BLE)** in this pass?
2. **Board Carrier Pinout & Serial Port Defaults**:
   - Confirm standard **ESP-WROOM-32 DevKit** defaults:
     - Serial Console: **`UART0`** (`TX = GPIO1`, `RX = GPIO3`, `115200 8N1`) on default Linux port **`/dev/ttyUSB0`**.
     - Onboard LED: **`GPIO2`** (active-high, standard on DOIT DevKit V1 / NodeMCU-32S; harmless if unpopulated on official DevKitC V4).
3. **Target Naming Convention**:
   - Use `bsp/esp32/` + `make esp32` / `make flash-esp32` / `make shell-esp32` (matching `bsp/esp32c6/` + `make esp32c6`), or would you prefer `bsp/esp_wroom_32/` + `make esp-wroom-32`?
4. **CPU Clock Frequency**:
   - Default `PRO_CPU` clock to **160 MHz PLL** (matching ESP32-C6's 160 MHz and ESP-IDF's default power/performance sweet spot), **240 MHz PLL** (max speed), or **40 MHz XTAL**?
