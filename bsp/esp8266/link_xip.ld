/*
 * ZenRTOS XIP Linker Script for ESP8266EX / ESP-01S (Xtensa LX106, Call0 ABI)
 *
 * Splits executable code across:
 *   - IRAM (0x40100000, 32 KB): Vectors, context switch, startup, XIP init,
 *     SPI Flash HAL, and RTOS kernel hot paths (always resident in RAM).
 *   - IROM (0x40210000, 448 KB -> Flash 0x010000..0x07FFFF): Application, BSP
 *     shell, ZenKV, ZenFS, ZenOTA, crypto, and future Wi-Fi/ZenNet stacks
 *     executed in place via the 32 KB SPI Flash Instruction Cache.
 *   - DRAM (0x3FFE8000, 80 KB): Byte-addressable .rodata, .data, .bss, stacks.
 */

ENTRY(zen_esp8266_start)

MEMORY
{
    IRAM (rx)  : ORIGIN = 0x40100000, LENGTH = 32K
    IROM (rx)  : ORIGIN = 0x40210000, LENGTH = 448K
    DRAM (rw)  : ORIGIN = 0x3FFE8000, LENGTH = 80K
}

_estack = ORIGIN(DRAM) + LENGTH(DRAM);

SECTIONS
{
    /* 256-byte aligned Xtensa LX106 VECBASE vector table at 0x40100000 */
    .iram0.vectors : ALIGN(256)
    {
        _iram_start = .;
        KEEP(*(.iram0.vectors))
        KEEP(*(.iram0.vectors*))
    } > IRAM

    /* Time-critical & cache-off-safe code kept in 32 KB IRAM */
    .iram0.text : ALIGN(4)
    {
        *(.iram0.literal .iram0.literal.*)
        *(.iram0.text .iram0.text.*)
        *rtos.o(.literal .literal.* .text .text.*)
        *flash_hal.o(.literal .literal.* .text .text.*)
        *xip_boot.o(.literal .literal.* .text .text.*)
        . = ALIGN(4);
        _iram_end = .;
    } > IRAM

    /* All remaining executable code & literal pools execute in place from Flash Cache */
    .irom0.text : ALIGN(4)
    {
        _irom_start = .;
        *(.irom0.literal .irom0.literal.*)
        *(.irom0.text .irom0.text.*)
        *(.literal .literal.*)
        *(.text .text.*)
        . = ALIGN(4);
        _irom_end = .;
    } > IROM

    /* Byte-addressable read-only data MUST reside in DRAM (IROM only allows 32-bit loads!) */
    .dram0.rodata : ALIGN(4)
    {
        _dram_start = .;
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        . = ALIGN(4);
    } > DRAM

    /* Initialized read-write data in DRAM */
    .dram0.data : ALIGN(4)
    {
        _sdata = .;
        *(.dram0.data .dram0.data.*)
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _edata = .;
    } > DRAM

    /* Zero-initialized data, TCBs, and task stacks in DRAM */
    .dram0.bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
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
