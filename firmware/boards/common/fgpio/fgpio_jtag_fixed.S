/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

    .option push
    .option norvc

/* a0: transition bytes, a1: capture words/bytes, a2: clock count,
 * Capture slot zero is unused. The caller masks IRQs. */
    .macro jtag_capture name, half, odd, late, size, store
    .section .scan_overlay.arm_jtag.\half,"ax",@progbits
    .balign 4
    .globl \name
    .type \name,@function
\name:
    li a3, 0xc0000
    li a4, 64
    li t0, 0
1:
    sw a4, 0x108(a3)
    lbu t1, 0(a0)
    sw t1, 0x10c(a3)
    .if !\late
    lw t0, 0(a3)
    .endif
    addi a0, a0, 1
    .if \late
    addi a2, a2, -1
    lw t0, 0(a3)
    .endif
    .rept \half - 6
    nop
    .endr
    sw a4, 0x104(a3)
    \store t0, 0(a1)
    addi a1, a1, \size
    .if !\late
    addi a2, a2, -1
    .endif
    .rept \half - 6 - \odd
    nop
    .endr
    bnez a2, 1b
    sw a4, 0x108(a3)
    .rept 2 + \late
    nop
    .endr
    lw t0, 0(a3)
    \store t0, 0(a1)
    ret
    .size \name, .-\name
    .endm

#define CAPTURE_WORD(mhz, half, odd) jtag_capture fgpio_jtag_##half, half, odd, 0, 4, sw ;
LITE_DEBUG_FAST_CLOCKS(CAPTURE_WORD)
    jtag_capture fgpio_jtag_6_late, 6, 0, 2, 4, sw

#define CAPTURE_BYTE(half, late) jtag_capture fgpio_jtag_periodic_##half, half, 0, late, 1, sb ;
LITE_PERIODIC_JTAG_PROFILES(CAPTURE_BYTE)
    .option pop
