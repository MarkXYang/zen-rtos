/*
 * ZenRTOS Xtensa LX6 Context Switcher & Level-1 Exception/IRQ Dispatcher
 * Target: ESP-WROOM-32 (ESP32-D0WDQ6 / D0WD-V3, Windowed ABI)
 *
 * 32-word (128-byte) Task Context Frame Layout (at current_tcb->sp):
 *   +0x00: PC (EPC1)
 *   +0x04: PS
 *   +0x08: a0
 *   +0x0C: a1 (original pre-frame SP)
 *   +0x10..0x44: a2..a15
 *   +0x48: SAR
 *   +0x4C: LBEG
 *   +0x50: LEND
 *   +0x54: LCOUNT
 *   +0x58: EXCCAUSE
 *   +0x5C: EXCVADDR
 *   +0x60..0x7C: reserved / alignment
 */

    .section .dram0.bss, "aw", @nobits
    .align 16
    .global g_isr_stack
g_isr_stack:
    .space 4096
    .global _isr_stack_top
_isr_stack_top:

    .align 4
    .global g_isr_nest_depth
g_isr_nest_depth:
    .word 0

    .section .iram0.text, "ax"
    .literal_position

/*
 * Helper chain to spill all 15 other register-window panes of the 64-register
 * physical file onto their respective caller stacks via hardware WindowOverflow
 * traps, without touching the caller's own pane (pane B).
 */
    .align 4
_xt_spill_step5:
    entry   a1, 16
    movi    a15, 0              /* Touch a15 to force WindowCheck on panes B+13, B+14, B+15! */
    retw

    .align 4
_xt_spill_step4:
    entry   a1, 16
    call8   _xt_spill_step5
    retw

    .align 4
_xt_spill_step3:
    entry   a1, 16
    call12  _xt_spill_step4
    retw

    .align 4
_xt_spill_step2:
    entry   a1, 16
    call12  _xt_spill_step3
    retw

    .align 4
_xt_spill_step1:
    entry   a1, 144             /* Skip past 128-byte context frame + 16-byte scratch */
    call12  _xt_spill_step2
    retw

/*
 * Trampoline entered if a ZenRTOS task function returns via retw.
 * Invokes rtos_task_exit_hook() using standard Windowed ABI call4.
 */
    .align 4
    .global xtensa_task_exit_trampoline
    .type xtensa_task_exit_trampoline, @function
xtensa_task_exit_trampoline:
    call4   rtos_task_exit_hook
1:
    j       1b

/*
 * void rtos_start_first_task(uint32_t *sp)
 * a2 = current_tcb->sp
 */
    .align 4
    .global rtos_start_first_task
    .type rtos_start_first_task, @function
rtos_start_first_task:
    entry   a1, 16
    movi    a3, 0x00040033      /* WOE=1, UM=1, EXCM=1, INTLEVEL=3 */
    wsr     a3, ps
    rsync
    wsr     a2, excsave1
    j       xtensa_restore_and_rfe

/*
 * Unified Level-1 Exception & Interrupt Entry (called from vectors.S)
 * Entry state: PS.EXCM = 1, original a0 saved in EXCSAVE1.
 * a2..a15 MUST NOT be modified before window spill so any live caller window
 * occupying panes B+1..B+3 spills intact.
 */
    .align 4
    .global xtensa_user_exception
    .type xtensa_user_exception, @function
xtensa_user_exception:
    /* Allocate 128-byte context frame on current stack */
    addi    a1, a1, -128

    /* Save a2..a15 first without clobbering any of them */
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

    /* Save original a0 (from EXCSAVE1) and original a1 (a1 + 128) */
    rsr     a0, excsave1
    s32i    a0, a1, 8
    addi    a0, a1, 128
    s32i    a0, a1, 12

    /* Save Special Registers using a0 as scratch (a2..a15 stay pristine!) */
    rsr     a0, epc1
    s32i    a0, a1, 0
    rsr     a0, ps
    s32i    a0, a1, 4
    rsr     a0, sar
    s32i    a0, a1, 72
    rsr     a0, lbeg
    s32i    a0, a1, 76
    rsr     a0, lend
    s32i    a0, a1, 80
    rsr     a0, lcount
    s32i    a0, a1, 84
    rsr     a0, exccause
    s32i    a0, a1, 88
    rsr     a0, excvaddr
    s32i    a0, a1, 92

    /* Save frame_sp in EXCSAVE1 and restore a1 = orig_sp before spilling windows.
     * That way, if pane B-1 overflows during spill, it stores its a0..a3 at
     * [orig_sp - 16 .. orig_sp - 4] (the reserved base save area at frame_sp[+112..+127])
     * instead of corrupting the caller frame! */
    wsr     a1, excsave1
    addi    a1, a1, 128

    /* Clear EXCM=0 with WOE=1, UM=1, INTLEVEL=3 so hardware window spill works */
    movi    a0, 0x00040023
    wsr     a0, ps
    rsync

    /* Spill all other live register windows onto the interrupted task's stack */
    call4   _xt_spill_step1

    /* Restore a1 = frame_sp (orig_sp - 128) */
    rsr     a1, excsave1

    /* Now all registers of the outgoing task are safely in memory.
     * Check EXCCAUSE == 4 (Level1InterruptCause). */
    l32i    a2, a1, 88
    movi    a3, 4
    bne     a2, a3, xtensa_sync_fault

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
    addi    a1, a1, -16         /* Reserve 16-byte base save area at top of ISR stack */
1:
    /* Read pending enabled Level-1 interrupts into a2 (preserved across call4!) */
    rsr     a2, interrupt
    rsr     a3, intenable
    and     a2, a2, a3

    /* 1. Check Software Interrupt SW1 (bit 7): clear pending flag */
    bbci    a2, 7, 3f
    movi    a3, (1 << 7)
    wsr     a3, intclear
    rsync
3:
    /* 2. Check Core Timer0 (CCOMPARE0, bit 6): 1000 Hz RTOS Tick */
    bbci    a2, 6, 4f
    call4   bsp_ack_ccount_timer
    call4   SysTick_Handler
4:
    /* 3. Check any remaining external/peripheral Level-1 IRQs (e.g. UART0 = bit 13) */
    movi    a3, ~((1 << 6) | (1 << 7))
    and     a6, a2, a3
    beqz    a6, 5f
    call4   bsp_xtensa_irq_dispatch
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
    /* Clear SW1 if already switched here */
    movi    a6, (1 << 7)
    wsr     a6, intclear
    rsync
6:
    beqz    a3, 7f
    l32i    a2, a3, 0           /* a2 = incoming current_tcb->sp */
    j       xtensa_switch_to_frame
7:
    mov     a2, a1
xtensa_switch_to_frame:
    /* Enter EXCM=1, save incoming frame pointer in EXCSAVE1, reset WindowBase/Start */
    movi    a3, 0x00040033
    wsr     a3, ps
    rsync
    wsr     a2, excsave1

    .global xtensa_restore_and_rfe
xtensa_restore_and_rfe:
    movi    a0, 0
    wsr     a0, windowbase
    rsync
    movi    a0, 1
    wsr     a0, windowstart
    rsync

    rsr     a1, excsave1

    l32i    a0, a1, 0           /* EPC1 */
    wsr     a0, epc1
    l32i    a0, a1, 72          /* SAR */
    wsr     a0, sar
    l32i    a0, a1, 76          /* LBEG */
    wsr     a0, lbeg
    l32i    a0, a1, 80          /* LEND */
    wsr     a0, lend
    l32i    a0, a1, 84          /* LCOUNT */
    wsr     a0, lcount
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
    wsr     a1, excsave1        /* Preserve fault_sp across window reset */
    movi    a0, 0
    wsr     a0, windowbase
    rsync
    movi    a0, 1
    wsr     a0, windowstart
    rsync
    rsr     a6, excsave1        /* arg0 = fault_sp */
    movi    a1, _isr_stack_top
    addi    a1, a1, -16
    call4   bsp_xtensa_fault_print
    rsr     a6, excsave1
    call4   rtos_fault_capture
8:
    j       8b

/* Weak default fault printer (overridden by bsp/esp32/esp32.zc) */
    .align 4
    .weak bsp_xtensa_fault_print
    .type bsp_xtensa_fault_print, @function
bsp_xtensa_fault_print:
    entry   a1, 16
    retw

/* Weak default external IRQ dispatcher (overridden by bsp/esp32/esp32.zc) */
    .align 4
    .weak bsp_xtensa_irq_dispatch
    .type bsp_xtensa_irq_dispatch, @function
bsp_xtensa_irq_dispatch:
    entry   a1, 16
    retw

/* Weak default Wi-Fi IRQ & shell hooks (overridden in esp32-wifi builds) */
    .align 4
    .weak bsp_wifi_irq_dispatch
    .type bsp_wifi_irq_dispatch, @function
bsp_wifi_irq_dispatch:
    entry   a1, 16
    retw

    .align 4
    .weak bsp_wifi_shell_cmd
    .type bsp_wifi_shell_cmd, @function
bsp_wifi_shell_cmd:
    entry   a1, 16
    movi    a2, 0
    retw
