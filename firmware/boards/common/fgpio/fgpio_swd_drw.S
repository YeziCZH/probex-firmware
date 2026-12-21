/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

    .option push
    .option norvc

    .macro pad count
    .if fixed && (\count) > 0
    .rept \count
    .if compact
    .option push
    .option rvc
    c.nop
    .option pop
    .else
    nop
    .endif
    .endr
    .endif
    .endm

    .macro edge phase
    .if !fixed
5:
    csrr s1, mcycle
    sub s1, s1, s0
    bltz s1, 5b
    add s0, s0, \phase
    .endif
    .endm

    .macro fall
    edge a2
    sw a7, 0x108(a5)
    .endm

    .macro rise
    edge s2
    sw a7, 0x104(a5)
    .endm

    .macro rise_sample
    .if fixed
    sw a7, 0x104(a5)
    .rept sample
    nop
    .endr
    lw t0, 0(a5)
    .else
    edge s2
    lw t0, 0(a5)
    sw a7, 0x104(a5)
    .endif
    .endm

    .macro ack_clock
    fall
    pad 7 + low_pad
    rise_sample
    .endm

    .macro tx_loop label, trim
    andi t0, t1, 1
    fall
    slli t0, t0, 7
    sw t0, 0x10c(a5)
    pad 5 + low_pad - \trim
    rise
    srli t1, t1, 1
    addi t2, t2, -1
    pad 1 + high_pad
    bnez t2, \label
    .endm

    .macro rx_bit
    bexti t0, t0, 7
    srli t3, t3, 1
    slli t0, t0, 31
    or t3, t3, t0
    .endm

/* a0: remaining words in/out, a1: buffer, a2: runtime half period
 * or header transitions after START for the 30 MHz fixed kernel.
 * Return ACK 8 for bad parity. Keep the failed word in remaining. */
    .macro drw name, half, odd, write
    .if \half
    .section .scan_overlay.arm_swd.\half,"ax",@progbits
    .else
    .section .fast,"ax",@progbits
    .endif
    .set fixed, \half != 0
    .set compact, \half > 7
    .set low_pad, \half - 7
    .set high_pad, \half - 7 - \odd
    .set sample, \half / 3
    .set tx_trim, 0
    .set rx_trim, 0
    .if \half == 6
    .set sample, 3
    .set rx_trim, 2
    .elseif \half == 9 || \half == 10 || \half == 15
    .set rx_trim, 1
    .endif
    .if \half == 12
    .set tx_trim, 1
    .endif
    .globl \name
    .type \name,@function
\name:
    lw a3, 0(a0)
    li a5, 0xc0000
    li a6, 128
    li a7, 64
    .if !fixed
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    xori s2, a2, 23
    seqz s2, s2
    sub s2, a2, s2
    csrr s0, mcycle
    add s0, s0, a2
    .endif
    .option push
    .option rvc
    .balign 16
    .option pop

    /* Drive START and then clock the remaining header bits. */
1:
    fall
    sw a6, 0x104(a5)
    sw a6, 0x204(a5)
    .if \half == 6
    mv t1, a2
    .elseif \write
    li t1, ((0xbb ^ (0xbb << 1)) >> 1)
    .else
    li t1, ((0x9f ^ (0x9f << 1)) >> 1)
    .endif
    li t2, 7
    pad 2 + low_pad
    rise
    pad 5 + high_pad
2:
    tx_loop 2b, 0

    /* Release SWDIO for turnaround and capture ACK. */
    fall
    sw a6, 0x208(a5)
    li t2, 32
    li t3, 0
    pad 4 + low_pad
    rise
    pad 5 + high_pad
    ack_clock
    bexti a4, t0, 7
    pad 3 + high_pad - sample
    ack_clock
    bexti t0, t0, 7
    sh1add a4, t0, a4
    pad 2 + high_pad - sample
    ack_clock
    bexti t0, t0, 7
    sh2add a4, t0, a4
    addi t4, a4, -1
    pad 2 + high_pad - sample

    .if \write
    /* Use the target-to-host turnaround to prepare TDI transitions. */
    fall
    lw t3, 0(a1)
    slli t1, t3, 1
    xor t1, t1, t3
    xori t1, t1, 1
    cpop t5, t3
    andi t5, t5, 1
    pad low_pad
    rise
    srli t6, t3, 31
    xor t6, t6, t5
    slli t6, t6, 7
    li t2, 31
    bnez t4, 9f
    pad high_pad
    andi t0, t1, 1
    fall
    slli t0, t0, 7
    sw t0, 0x10c(a5)
    sw a6, 0x204(a5)
    pad 4 + low_pad
    rise
    srli t1, t1, 1
    pad 3 + high_pad
4:
    tx_loop 4b, tx_trim
    fall
    sw t6, 0x10c(a5)
    pad 6 + low_pad
    rise
    pad 5 + high_pad

    .else
    bnez t4, 9f
3:
    fall
    rx_bit
    pad 3 + low_pad - rx_trim
    rise_sample
    addi t2, t2, -1
    pad 2 + high_pad - sample
    bnez t2, 3b
    fall
    rx_bit
    cpop t5, t3
    andi t5, t5, 1
    pad 1 + low_pad
    rise_sample
    bexti t0, t0, 7
    xor t5, t5, t0
    srli t6, t3, 16
    pad 2 + high_pad - sample
    fall
    pad 7 + low_pad
    rise
    pad 4 + high_pad
    bnez t5, 8f
    /* USB records can align the data to two bytes. */
    sh t3, 0(a1)
    sh t6, 2(a1)
    .endif

    fall
    sw a6, 0x108(a5)
    sw a6, 0x204(a5)
    addi a1, a1, 4
    addi a3, a3, -1
    pad 3 + low_pad
    rise
    pad 5 + high_pad
    bnez a3, 1b
    j 9f
8:
    li a4, 8
9:
    fall
    sw a3, 0(a0)
    mv a0, a4
    .if !fixed
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    addi sp, sp, 16
    .endif
    ret
    .size \name, .-\name
    .endm

#define SWD_DRW(mhz, half, odd) drw swd_drw_read_##half, half, odd, 0 ; drw swd_drw_write_##half, half, odd, 1 ;
LITE_DEBUG_SHORT_PHASE_CLOCKS(SWD_DRW)
SWD_DRW(0, 0, 0)
    .option pop
