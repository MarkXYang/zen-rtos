/*
 * ZenRTOS Xtensa LX106 Exception & Interrupt Vector Table (ESP8266 / ESP-01S)
 * Must be 256-byte aligned in IRAM (0x40100000) and loaded into VECBASE.
 *
 * Xtensa LX106 uses the Call0 ABI (XCHAL_HAVE_WINDOWED = 0, no register
 * window overflow/underflow vectors). Vector offsets from core-isa.h:
 *   +0x10: DebugExceptionVector (Level 2)
 *   +0x20: NMIExceptionVector   (Level 3)
 *   +0x30: KernelExceptionVector
 *   +0x50: UserExceptionVector  (Level-1 IRQs + Synchronous Exceptions)
 *   +0x70: DoubleExceptionVector
 */

    .section .iram0.vectors, "ax"
    .align 256
    .global _xtensa_vecbase
_xtensa_vecbase:

/* +0x10: DebugExceptionVector (Level 2) */
    .org    _xtensa_vecbase + 0x10
    .global _DebugExceptionVector
_DebugExceptionVector:
    rfi     2

/* +0x20: NMIExceptionVector (Level 3: ESP8266 WDEV Wi-Fi MAC FIQ) */
    .org    _xtensa_vecbase + 0x20
    .global _NMIExceptionVector
_NMIExceptionVector:
    wsr     a0, excsave3
    j       xtensa_nmi_handler

/* +0x30: KernelExceptionVector (PS.UM == 0) */
    .org    _xtensa_vecbase + 0x30
    .global _KernelExceptionVector
_KernelExceptionVector:
    wsr     a0, excsave1
    j       xtensa_user_exception

/* +0x50: UserExceptionVector (PS.UM == 1: Level-1 IRQs + Synchronous Exceptions) */
    .org    _xtensa_vecbase + 0x50
    .global _UserExceptionVector
_UserExceptionVector:
    wsr     a0, excsave1
    j       xtensa_user_exception

/* +0x70: DoubleExceptionVector */
    .org    _xtensa_vecbase + 0x70
    .global _DoubleExceptionVector
_DoubleExceptionVector:
    j       _DoubleExceptionVector

    .org    _xtensa_vecbase + 0x100
