/*
 * ZenRTOS Xtensa LX6 Exception & Interrupt Vector Table (ESP-WROOM-32 / ESP32)
 * Must be 1024-byte aligned in IRAM (0x40080000) and loaded into VECBASE.
 *
 * Implements hardware Register Window Overflow / Underflow handlers (4/8/12)
 * for native Xtensa Windowed ABI (-mabi=windowed) and routes Level-1 interrupts
 * and synchronous exceptions to xtensa_user_exception in context.S.
 */

    .section .iram0.vectors, "ax"
    .align 1024
    .global _xtensa_vecbase
_xtensa_vecbase:

/* +0x000: WindowOverflow4 */
    .org    _xtensa_vecbase + 0x000
    .global _WindowOverflow4
_WindowOverflow4:
    s32e    a0, a5, -16
    s32e    a1, a5, -12
    s32e    a2, a5, -8
    s32e    a3, a5, -4
    rfwo

/* +0x040: WindowUnderflow4 */
    .org    _xtensa_vecbase + 0x040
    .global _WindowUnderflow4
_WindowUnderflow4:
    l32e    a0, a5, -16
    l32e    a1, a5, -12
    l32e    a2, a5, -8
    l32e    a3, a5, -4
    rfwu

/* +0x080: WindowOverflow8 */
    .org    _xtensa_vecbase + 0x080
    .global _WindowOverflow8
_WindowOverflow8:
    s32e    a0, a9, -16
    l32e    a0, a1, -12         /* a0 <- caller's sp */
    s32e    a1, a9, -12
    s32e    a2, a9, -8
    s32e    a3, a9, -4
    s32e    a4, a0, -32
    s32e    a5, a0, -28
    s32e    a6, a0, -24
    s32e    a7, a0, -20
    rfwo

/* +0x0C0: WindowUnderflow8 */
    .org    _xtensa_vecbase + 0x0C0
    .global _WindowUnderflow8
_WindowUnderflow8:
    l32e    a0, a9, -16
    l32e    a1, a9, -12
    l32e    a2, a9, -8
    l32e    a7, a1, -12         /* a7 <- caller's sp */
    l32e    a3, a9, -4
    l32e    a4, a7, -32
    l32e    a5, a7, -28
    l32e    a6, a7, -24
    l32e    a7, a7, -20
    rfwu

/* +0x100: WindowOverflow12 */
    .org    _xtensa_vecbase + 0x100
    .global _WindowOverflow12
_WindowOverflow12:
    s32e    a0, a13, -16
    l32e    a0, a1, -12         /* a0 <- caller's sp */
    s32e    a1, a13, -12
    s32e    a2, a13, -8
    s32e    a3, a13, -4
    s32e    a4, a0, -48
    s32e    a5, a0, -44
    s32e    a6, a0, -40
    s32e    a7, a0, -36
    s32e    a8, a0, -32
    s32e    a9, a0, -28
    s32e    a10, a0, -24
    s32e    a11, a0, -20
    rfwo

/* +0x140: WindowUnderflow12 */
    .org    _xtensa_vecbase + 0x140
    .global _WindowUnderflow12
_WindowUnderflow12:
    l32e    a0, a13, -16
    l32e    a1, a13, -12
    l32e    a2, a13, -8
    l32e    a11, a1, -12        /* a11 <- caller's sp */
    l32e    a3, a13, -4
    l32e    a4, a11, -48
    l32e    a5, a11, -44
    l32e    a6, a11, -40
    l32e    a7, a11, -36
    l32e    a8, a11, -32
    l32e    a9, a11, -28
    l32e    a10, a11, -24
    l32e    a11, a11, -20
    rfwu

/* +0x180: Level2InterruptVector */
    .org    _xtensa_vecbase + 0x180
_Level2InterruptVector:
    rfi     2

/* +0x1C0: Level3InterruptVector */
    .org    _xtensa_vecbase + 0x1C0
_Level3InterruptVector:
    rfi     3

/* +0x200: Level4InterruptVector */
    .org    _xtensa_vecbase + 0x200
_Level4InterruptVector:
    rfi     4

/* +0x240: Level5InterruptVector */
    .org    _xtensa_vecbase + 0x240
_Level5InterruptVector:
    rfi     5

/* +0x280: DebugExceptionVector (Level 6) */
    .org    _xtensa_vecbase + 0x280
_DebugExceptionVector:
    rfi     6

/* +0x2C0: NMIExceptionVector (Level 7) */
    .org    _xtensa_vecbase + 0x2C0
_NMIExceptionVector:
    rfi     7

/* +0x300: KernelExceptionVector (PS.UM == 0) */
    .org    _xtensa_vecbase + 0x300
_KernelExceptionVector:
    wsr     a0, excsave1
    j       xtensa_user_exception

/* +0x340: UserExceptionVector (PS.UM == 1: Level-1 IRQs + Synchronous Exceptions) */
    .org    _xtensa_vecbase + 0x340
_UserExceptionVector:
    wsr     a0, excsave1
    j       xtensa_user_exception

/* +0x3C0: DoubleExceptionVector */
    .org    _xtensa_vecbase + 0x3C0
_DoubleExceptionVector:
    j       _DoubleExceptionVector

    .org    _xtensa_vecbase + 0x400
