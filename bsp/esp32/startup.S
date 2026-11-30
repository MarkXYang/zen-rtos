/*
 * ZenRTOS Startup Assembly for ESP-WROOM-32 (ESP32 Xtensa LX6, PRO_CPU)
 * Entered directly from ESP32 1st-stage Mask ROM bootloader (Flash @ 0x1000 or --ram).
 */

    .section .iram0.text, "ax"
    .literal_position
    .align 4
    .global _start
    .type _start, @function

_start:
    /* 1. Mask all Level 1..3 interrupts & establish clean Windowed ABI state */
    movi    a0, 0
    wsr     a0, intenable
    rsync

    movi    a0, 0x00040023      /* WOE=1, UM=1, EXCM=0, INTLEVEL=3 */
    wsr     a0, ps
    rsync

    movi    a0, 0
    wsr     a0, windowbase
    rsync
    movi    a0, 1
    wsr     a0, windowstart
    rsync

    /* 2. Install our 1024-byte aligned IRAM exception/window vector table */
    movi    a0, _xtensa_vecbase
    wsr     a0, vecbase
    rsync

    /* 3. Initialize PRO_CPU boot stack pointer (16-byte aligned with base save area) */
    movi    a1, _estack
    addi    a1, a1, -16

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
    /* 5. Park APP_CPU, unlock & disable boot watchdogs (TIMG0, TIMG1, RTC WDT) */
    call4   bsp_early_init

    /* 6. Enter Zen-C application main() */
    call4   main

3:
    waiti   0
    j       3b
