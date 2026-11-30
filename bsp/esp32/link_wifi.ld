/*
 * ZenRTOS Flash Cache MMU XIP Linker Script for ESP-WROOM-32 (ESP32 Xtensa LX6 Wi-Fi)
 *
 * Memory Map:
 *   - IRAM (0x40080000, 128 KB SRAM0): Vectors, startup, context.S, flash_hal, Wi-Fi/PHY IRAM hot paths
 *   - DRAM (0x3FFB0000, 192 KB SRAM2): Initialized .data, .bss, TCBs, stacks (boot-safe < 0x3FFE0000)
 *     (0x3FFE0000..0x3FFFFFFF 128 KB SRAM1 is reclaimed post-boot for Wi-Fi dynamic heap!)
 *   - IROM (0x400D0000, 512 KB XIP @ Flash 0x020000): Cold code (ZenRTOS, ZenNet, libnet80211/pp/phy)
 *   - DROM (0x3F400000, 256 KB XIP @ Flash 0x0A0000): Read-only data (.rodata*, strings, PHY tables)
 */

ENTRY(zen_esp32_start)

MEMORY
{
    IRAM (rx)  : ORIGIN = 0x40080000, LENGTH = 128K
    /* 0x3FFB0000..0x3FFBFFFF (64 KB) reserved for ESP32 BTDM hardware EM + ROM .bss */
    DRAM (rw)  : ORIGIN = 0x3FFC0000, LENGTH = 160K
    IROM (rx)  : ORIGIN = 0x400D0000, LENGTH = 768K
    DROM (r)   : ORIGIN = 0x3F400000, LENGTH = 256K
}

_estack = ORIGIN(DRAM) + LENGTH(DRAM);
_wifi_heap_start = 0x3FFE8000;
_wifi_heap_end   = 0x40000000;

SECTIONS
{
    /* 1024-byte aligned Xtensa VECBASE vector table in IRAM */
    .iram0.vectors : ALIGN(1024)
    {
        _iram_start = .;
        KEEP(*(.iram0.vectors))
        KEEP(*(.iram0.vectors*))
    } > IRAM

    /* Latency-critical & pre-XIP code in IRAM (vectors, startup, context, flash_hal, Wi-Fi/PHY ISRs) */
    .iram0.text : ALIGN(4)
    {
        *(.iram0.literal .iram0.literal.*)
        *(.iram0.text .iram0.text.*)
        *(.iram1.literal .iram1.literal.*)
        *(.iram1 .iram1.*)
        *(.wifi0iram .wifi0iram.*)
        *(.wifirxiram .wifirxiram.*)
        *(.wifiextrairam .wifiextrairam.*)
        *(.wifislpiram .wifislpiram.*)
        *(.wifislprxiram .wifislprxiram.*)
        *(.phyiram .phyiram.*)
        *(.coexiram .coexiram.*)
        *(.rtc.text .rtc.text.*)
        . = ALIGN(4);
        _iram_end = .;
    } > IRAM

    /* Cache-mapped Flash XIP code (mapped from SPI Flash 0x020000..0x09FFFF) */
    .flash.text : ALIGN(4)
    {
        _irom_start = .;
        *(.literal .literal.*)
        *(.text .text.*)
        *(.stub .gnu.warning .gnu.linkonce.literal.* .gnu.linkonce.t.*.literal .gnu.linkonce.t.*)
        . = ALIGN(4);
        _irom_end = .;
    } > IROM

    /* Cache-mapped Flash XIP read-only data (mapped from SPI Flash 0x0A0000..0x0DFFFF) */
    .flash.rodata : ALIGN(4)
    {
        _drom_start = .;
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        *(.rodata.wdev* .rodata.wdev*.*)
        *(.irom1.text)
        . = ALIGN(4);
        _drom_end = .;
    } > DROM

    /* Initialized read-write data in boot-safe DRAM */
    .dram0.data : ALIGN(4)
    {
        _dram_start = .;
        _sdata = .;
        *(.dram0.data .dram0.data.*)
        *(.dram1 .dram1.*)
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _edata = .;
    } > DRAM

    /* Zero-initialized data, TCBs, and task stacks in boot-safe DRAM */
    .dram0.bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
        _bss_start = .;
        *(.dram0.bss .dram0.bss.*)
        *(.bss .bss.*)
        *(.sbss .sbss.*)
        *(COMMON)
        . = ALIGN(16);
        _ebss = .;
    } > DRAM

    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.comment*)
        *(.xtensa.info*)
        *(.xt.prop*)
        *(.xt.lit*)
    }
}
