/*
 * ZenRTOS Linker Script for ESP8266EX / ESP-01S (Xtensa LX106, Call0 ABI)
 *
 * Strict Split-Bus Harvard Memory Map:
 *   - IRAM (0x40100000, 32 KB): Executable code + 32-bit literal pools ONLY.
 *     (IRAM only supports 32-bit aligned word reads/writes; byte-addressable
 *      .rodata MUST reside in DRAM!)
 *   - DRAM (0x3FFE8000, 80 KB): Byte-addressable .rodata, .data, .bss, stacks.
 *     (0x3FFFC000..0x3FFFFFFF is reserved for the ESP8266 ETS Mask ROM bootloader
 *      during boot/download, so keeping static DRAM below 0x3FFFC000 enables
 *      direct 1st-stage ROM boot from Flash @ 0x00000 or direct --ram upload.)
 */

ENTRY(zen_esp8266_start)

MEMORY
{
    IRAM (rx)  : ORIGIN = 0x40100000, LENGTH = 32K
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

    /* Executable code & 32-bit aligned literal pools in IRAM */
    .iram0.text : ALIGN(4)
    {
        *(.iram0.literal .iram0.literal.*)
        *(.iram0.text .iram0.text.*)
        *(.literal .literal.*)
        *(.text .text.*)
        . = ALIGN(4);
        _iram_end = .;
    } > IRAM

    /* Byte-addressable read-only data MUST reside in DRAM (never IRAM!) */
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
