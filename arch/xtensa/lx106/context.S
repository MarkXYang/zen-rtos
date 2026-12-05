/*
 * ZenRTOS Xtensa LX106 Context Switcher & Level-1 Exception/IRQ Dispatcher
 * Target: ESP8266EX / ESP-01S (Xtensa LX106, Call0 ABI, no Windowed/Loop options)
 *
 * 24-word (96-byte, 16-byte aligned) Task Context Frame Layout (at current_tcb->sp):
 *   +0x00: PC (EPC1)
 *   +0x04: PS
 *   +0x08: a0 (Call0 return address)
 *   +0x0C: a1 (original pre-frame SP)
 *   +0x10..0x44: a2..a15
 *   +0x48: SAR
 *   +0x4C: EXCCAUSE
 *   +0x50: EXCVADDR
 *   +0x54..0x5C: reserved / 16-byte alignment padding
 */

    .section .dram0.bss, "aw", @nobits
    .align 16
    .global g_isr_stack
g_isr_stack:
    .space 2048
    .global _isr_stack_top
_isr_stack_top:

    .align 16
    .global g_nmi_stack
g_nmi_stack:
    .space 1024
    .global _nmi_stack_top
_nmi_stack_top:

    .align 4
    .global g_isr_nest_depth
g_isr_nest_depth:
    .word 0

    .section .iram0.text, "ax"
    .literal_position

/*
 * void rtos_start_first_task(uint32_t *sp)
 * Call0 ABI: a2 = current_tcb->sp
 */
    .align 4
    .global rtos_start_first_task
    .type rtos_start_first_task, @function
rtos_start_first_task:
    j       xtensa_switch_to_frame

/*
 * Unified Level-1 Exception & Interrupt Entry (called from vectors.S)
 * Entry state: PS.EXCM = 1 (Level-1 IRQs masked), original a0 saved in EXCSAVE1.
 */
    .align 4
    .global xtensa_user_exception
    .type xtensa_user_exception, @function
xtensa_user_exception:
    /* Allocate 96-byte context frame on current stack */
    addi    a1, a1, -96

    /* Save a2..a15 */
    s32i    a2,  a1, 16
    s32i    a3,  a1, 20
    s32i    a4,  a1, 24
    s32i    a5,  a1, 28
    s32i    a6,  a1, 32
    s32i    a7,  a1, 36
    s32i    a8,  a1, 40
    s32i    a9,  a1, 44
    s32i    a10, a1, 48
    s32i    a11, a1, 52
    s32i    a12, a1, 56
    s32i    a13, a1, 60
    s32i    a14, a1, 64
    s32i    a15, a1, 68

    /* Save original a0 (from EXCSAVE1) and original a1 (a1 + 96) */
    rsr     a0, excsave1
    s32i    a0, a1, 8
    addi    a0, a1, 96
    s32i    a0, a1, 12

    /* Save Special Registers (LX106 has no LBEG/LEND/LCOUNT) */
    rsr     a0, epc1
    s32i    a0, a1, 0
    rsr     a0, ps
    s32i    a0, a1, 4
    rsr     a0, sar
    s32i    a0, a1, 72
    rsr     a0, exccause
    s32i    a0, a1, 76
    rsr     a0, excvaddr
    s32i    a0, a1, 80

    /* Check EXCCAUSE == 4 (Level1InterruptCause); otherwise synchronous fault */
    l32i    a0, a1, 76
    movi    a2, 4
    bne     a0, a2, xtensa_sync_fault

    /* Clear EXCM=0 with UM=1, INTLEVEL=15 so C ISRs run normally with IRQs masked */
    movi    a0, 0x0000002F
    wsr     a0, ps
    rsync

    /* --- Outermost ISR stack switch & save outgoing current_tcb->sp --- */
    movi    a2, g_isr_nest_depth
    l32i    a3, a2, 0
    addi    a4, a3, 1
    s32i    a4, a2, 0
    bnez    a3, 1f

    movi    a2, current_tcb
    l32i    a3, a2, 0
    beqz    a3, 2f
    s32i    a1, a3, 0           /* current_tcb->sp = frame_sp */
2:
    movi    a1, _isr_stack_top
1:
    /* Read pending enabled Level-1 interrupts into callee-saved a12 */
    rsr     a12, interrupt
    rsr     a3, intenable
    and     a12, a12, a3

    /* 1. Check Software Interrupt SW1 (bit 7): clear pending flag & run optional Wi-Fi MAC deferred post */
    bbci    a12, 7, 3f
    movi    a3, (1 << 7)
    wsr     a3, intclear
    rsync
    call0   bsp_wifi_soft_irq
3:
    /* 2. Check Core Timer0 (CCOMPARE0, bit 6): 1000 Hz RTOS Tick */
    bbci    a12, 6, 4f
    call0   bsp_ack_ccount_timer
    call0   SysTick_Handler
4:
    /* 3. Check remaining peripheral Level-1 IRQs (e.g. UART0 = IRQ 5) */
    movi    a3, ~((1 << 6) | (1 << 7))
    and     a2, a12, a3
    beqz    a2, 5f
    call0   bsp_xtensa_irq_dispatch
5:
    /* --- Unwind ISR nesting & apply any pending task context switch --- */
    movi    a2, g_isr_nest_depth
    l32i    a3, a2, 0
    addi    a3, a3, -1
    s32i    a3, a2, 0
    bnez    a3, 7f

    movi    a2, current_tcb
    l32i    a3, a2, 0           /* a3 = current_tcb */
    movi    a4, next_tcb
    l32i    a5, a4, 0           /* a5 = next_tcb */
    beqz    a5, 6f
    movi    a6, 0
    s32i    a6, a4, 0           /* next_tcb = NULL */
    s32i    a5, a2, 0           /* current_tcb = next_tcb */
    mov     a3, a5
6:
    beqz    a3, 7f
    l32i    a2, a3, 0           /* a2 = incoming current_tcb->sp */
    j       xtensa_switch_to_frame
7:
    mov     a2, a1

xtensa_switch_to_frame:
    /* Enter EXCM=1, INTLEVEL=15 so restore is atomic and rfe clears EXCM */
    movi    a3, 0x0000003F
    wsr     a3, ps
    rsync
    mov     a1, a2

    l32i    a0, a1, 0           /* EPC1 */
    wsr     a0, epc1
    l32i    a0, a1, 72          /* SAR */
    wsr     a0, sar
    l32i    a0, a1, 4           /* PS (keep EXCM=1 so rfe atomically clears it) */
    movi    a2, 0x10
    or      a0, a0, a2
    wsr     a0, ps
    rsync

    l32i    a2,  a1, 16
    l32i    a3,  a1, 20
    l32i    a4,  a1, 24
    l32i    a5,  a1, 28
    l32i    a6,  a1, 32
    l32i    a7,  a1, 36
    l32i    a8,  a1, 40
    l32i    a9,  a1, 44
    l32i    a10, a1, 48
    l32i    a11, a1, 52
    l32i    a12, a1, 56
    l32i    a13, a1, 60
    l32i    a14, a1, 64
    l32i    a15, a1, 68
    l32i    a0,  a1, 8
    l32i    a1,  a1, 12         /* Restore original task SP */
    rfe

/* Synchronous Fault Handler (EXCCAUSE != 4) */
xtensa_sync_fault:
    mov     a12, a1             /* Preserve fault_sp in callee-saved a12 */
    movi    a0, 0x0000002F      /* Clear EXCM=0, UM=1, INTLEVEL=15 */
    wsr     a0, ps
    rsync
    movi    a1, _isr_stack_top
    mov     a2, a12
    call0   bsp_xtensa_fault_print
    mov     a2, a12
    call0   rtos_fault_capture
8:
    j       8b

/* Weak default fault printer (overridden by bsp/esp8266/esp8266.zc) */
    .align 4
    .weak bsp_xtensa_fault_print
    .type bsp_xtensa_fault_print, @function
bsp_xtensa_fault_print:
    ret

/* Weak default external IRQ dispatcher (overridden by bsp/esp8266/esp8266.zc) */
    .align 4
    .weak bsp_xtensa_irq_dispatch
    .type bsp_xtensa_irq_dispatch, @function
bsp_xtensa_irq_dispatch:
    ret

/*
 * Level-3 NMI Handler (ESP8266 WDEV Wi-Fi MAC FIQ -> wDev_ProcessFiq)
 * Uses excsave3 (saved a0), excsave2 (saved a1), and dedicated g_nmi_stack
 * so it can safely preempt both tasks and Level-1 ISRs without touching excsave1.
 */
    .align 4
    .global xtensa_nmi_handler
    .type xtensa_nmi_handler, @function
xtensa_nmi_handler:
    wsr     a1, excsave2
    movi    a0, g_nmi_stack
    bltu    a1, a0, 1f
    movi    a0, _nmi_stack_top
    bgeu    a1, a0, 1f
    j       2f
1:
    movi    a1, _nmi_stack_top
2:
    addi    a1, a1, -96
    s32i    a2,  a1, 16
    s32i    a3,  a1, 20
    s32i    a4,  a1, 24
    s32i    a5,  a1, 28
    s32i    a6,  a1, 32
    s32i    a7,  a1, 36
    s32i    a8,  a1, 40
    s32i    a9,  a1, 44
    s32i    a10, a1, 48
    s32i    a11, a1, 52
    s32i    a12, a1, 56
    s32i    a13, a1, 60
    s32i    a14, a1, 64
    s32i    a15, a1, 68
    rsr     a0, excsave3
    s32i    a0, a1, 8
    rsr     a0, excsave2
    s32i    a0, a1, 12
    rsr     a0, epc3
    s32i    a0, a1, 0
    rsr     a0, eps3
    s32i    a0, a1, 4
    rsr     a0, sar
    s32i    a0, a1, 72
    rsr     a0, epc1
    s32i    a0, a1, 76
    rsr     a0, exccause
    s32i    a0, a1, 80
    rsr     a0, excvaddr
    s32i    a0, a1, 84
    rsr     a0, excsave1
    s32i    a0, a1, 88

    movi    a0, 0x00000023      /* UM=1, INTLEVEL=3, EXCM=0 */
    wsr     a0, ps
    rsync

    call0   bsp_wifi_nmi_handler

    movi    a0, 0x00000033      /* UM=1, INTLEVEL=3, EXCM=1 */
    wsr     a0, ps
    rsync

    l32i    a0, a1, 88
    wsr     a0, excsave1
    l32i    a0, a1, 84
    wsr     a0, excvaddr
    l32i    a0, a1, 80
    wsr     a0, exccause
    l32i    a0, a1, 76
    wsr     a0, epc1
    l32i    a0, a1, 72
    wsr     a0, sar
    l32i    a0, a1, 0
    wsr     a0, epc3
    l32i    a0, a1, 4
    wsr     a0, eps3

    /* Re-open ESP8266 WDEV NMI latch (0x3FF00000 = 1) after wDev_ProcessFiq clears it */
    movi    a2, 0x3FF00000
    movi    a3, 1
    s32i    a3, a2, 0
    memw

    l32i    a2,  a1, 16
    l32i    a3,  a1, 20
    l32i    a4,  a1, 24
    l32i    a5,  a1, 28
    l32i    a6,  a1, 32
    l32i    a7,  a1, 36
    l32i    a8,  a1, 40
    l32i    a9,  a1, 44
    l32i    a10, a1, 48
    l32i    a11, a1, 52
    l32i    a12, a1, 56
    l32i    a13, a1, 60
    l32i    a14, a1, 64
    l32i    a15, a1, 68
    l32i    a0,  a1, 8
    l32i    a1,  a1, 12
    rfi     3

/* Weak default NMI handler (overridden in esp8266-wifi builds) */
    .align 4
    .weak bsp_wifi_nmi_handler
    .type bsp_wifi_nmi_handler, @function
bsp_wifi_nmi_handler:
    ret

/* Weak default Wi-Fi SW1 deferred handler (overridden in esp8266-wifi builds) */
    .align 4
    .weak bsp_wifi_soft_irq
    .type bsp_wifi_soft_irq, @function
bsp_wifi_soft_irq:
    ret

/* Weak default Wi-Fi IRQ & shell hooks (overridden in esp8266-wifi builds) */
    .align 4
    .weak bsp_wifi_irq_dispatch
    .type bsp_wifi_irq_dispatch, @function
bsp_wifi_irq_dispatch:
    ret

    .align 4
    .weak bsp_wifi_shell_cmd
    .type bsp_wifi_shell_cmd, @function
bsp_wifi_shell_cmd:
    movi    a2, 0
    ret
