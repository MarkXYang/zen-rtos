/*
 * ZenRTOS Wi-Fi + ZenNet XIP Linker Script for ESP8266EX / ESP-01S (Xtensa LX106)
 *
 *   - IRAM (0x40100000, 48 KB with 16 KB I-Cache via Cache_Read_Enable(0,0,0)):
 *     Vectors, context switch, startup, XIP init, Flash HAL, libpp.a & libphy.a
 *     noflash text, and Wi-Fi ISR handlers.
 *   - IROM (0x40210000, 448 KB -> Flash 0x010000..0x07FFFF):
 *     libnet80211.a, libcore.a, librtc.a, libclk.a, ZenNet/ZenTCP/ZenMQTT/ZenHTTPD,
 *     ZenKV, ZenFS, ZenOTA, and BSP shell executed in place via SPI Flash Cache.
 *   - DRAM (0x3FFE8000, 80 KB boot-safe):
 *     Byte-addressable .rodata, .data, .bss, and task stacks.
 *     Post-boot, wifi_heap reclaims _ebss .. 0x3FFFFF00 (~45-55 KB contiguous RAM!).
 */

PROVIDE ( GPIO = 0x60000300 );
PROVIDE ( uart0 = 0x60000000 );
PROVIDE ( uart1 = 0x60000f00 );
PROVIDE ( frc1 = 0x60000600 );
PROVIDE ( rtc_sys_info = 0x60001100 );
PROVIDE ( SLC0 = 0x60000B00 );
PROVIDE ( I2S0 = 0x60000e00 );
PROVIDE ( SPI1 = 0x60000100 );
PROVIDE ( SPI0 = 0x60000200 );

ENTRY(zen_esp8266_start)

MEMORY
{
    IRAM (rx)  : ORIGIN = 0x40100000, LENGTH = 48K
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

    /* Time-critical, ISR, Flash HAL & ESP8266 libpp/libphy code in 48 KB IRAM */
    .iram0.text : ALIGN(4)
    {
        *(.iram0.literal .iram0.literal.*)
        *(.iram0.text .iram0.text.*)
        *(.iram1.literal .iram1.literal.*)
        *(.iram1 .iram1.*)
        *libpp.a:(.literal .literal.* .text .text.*)
        *libphy.a:(.literal .literal.* .text .text.*)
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
        *(.text2 .text2.*)
        . = ALIGN(4);
        _irom_end = .;
    } > IROM

    /* Byte-addressable read-only data MUST reside in DRAM */
    .dram0.rodata : ALIGN(4)
    {
        _dram_start = .;
        *(.rodata .rodata.*)
        *(.rodata2 .rodata2.*)
        *(.srodata .srodata.*)
        *(.irom0.rodata .irom0.rodata.*)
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
