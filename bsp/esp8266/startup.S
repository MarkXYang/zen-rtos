/*
 * ZenRTOS Startup Assembly for ESP8266EX / ESP-01S (Xtensa LX106, Call0 ABI)
 * Entered directly from ESP8266 1st-stage Mask ROM bootloader (Flash @ 0x00000 or --ram).
 */

    .section .iram0.text, "ax"
    .literal_position
    .align 4
    .global zen_esp8266_start
    .type zen_esp8266_start, @function
    .global _start
    .type _start, @function

zen_esp8266_start:
_start:
    /* 1. Mask all interrupts & establish clean Call0 ABI processor state */
    movi    a0, 0
    wsr     a0, intenable
    rsync

    movi    a0, 0x0000002F      /* UM=1, EXCM=0, INTLEVEL=15 */
    wsr     a0, ps
    rsync

    /* 2. Install our 256-byte aligned IRAM exception vector table */
    movi    a0, _xtensa_vecbase
    wsr     a0, vecbase
    rsync

    /* 3. Initialize boot stack pointer (16-byte aligned top of DRAM) */
    movi    a1, _estack

    /* 4. Zero-initialize .dram0.bss (_sbss .. _ebss) */
    movi    a2, _sbss
    movi    a3, _ebss
    movi    a4, 0
1:
    bgeu    a2, a3, 2f
    s32i    a4, a2, 0
    addi    a2, a2, 4
    j       1b
2:
    /* 5. Optional SPI Flash Cache XIP init (runs from IRAM before any IROM access) */
    call0   bsp_init_xip_cache

    /* 6. Disable ESP8266 hardware watchdog & init PLL before entering main() */
    call0   bsp_early_init

    /* 7. Enter Zen-C application main() */
    call0   main

3:
    waiti   0
    j       3b

    .align 4
    .weak bsp_init_xip_cache
    .type bsp_init_xip_cache, @function
bsp_init_xip_cache:
    ret
