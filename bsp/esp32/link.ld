/*
 * ZenRTOS Linker Script for ESP-WROOM-32 (ESP32-D0WDQ6 / D0WD-V3, Xtensa LX6)
 *
 * Strict Split-Bus Harvard Memory Map:
 *   - IRAM (0x40080000, 128 KB SRAM0): Executable code + 32-bit literal pools ONLY.
 *   - DRAM (0x3FFB0000, 192 KB SRAM2): Byte-addressable .rodata, .data, .bss, stacks.
 *     (0x3FFE0000..0x3FFFFFFF SRAM1 is used by the ESP32 Mask ROM bootloader during
 *      boot/download, so keeping static DRAM below 0x3FFE0000 enables direct 1st-stage
 *      ROM boot from Flash @ 0x1000 or direct --ram upload with zero 2nd-stage loader.)
 */

ENTRY(zen_esp32_start)

MEMORY
{
    IRAM (rx)  : ORIGIN = 0x40080000, LENGTH = 128K
    DRAM (rw)  : ORIGIN = 0x3FFB0000, LENGTH = 192K
}

_estack = ORIGIN(DRAM) + LENGTH(DRAM);

SECTIONS
{
    /* 1024-byte aligned Xtensa VECBASE vector table at 0x40080000 */
    .iram0.vectors : ALIGN(1024)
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
        *(.iram1.literal .iram1.literal.*)
        *(.iram1 .iram1.*)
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
