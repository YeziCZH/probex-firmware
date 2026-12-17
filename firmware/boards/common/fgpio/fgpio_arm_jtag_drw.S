/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

    .option push
    .option norvc

    .macro pad count
    .if fixed && (\count) > 0
    .option push
    .option rvc
    .rept \count
    c.nop
    .endr
    .option pop
    .endif
    .endm

    .macro wait_for deadline
5:
    csrr s6, mcycle
    sub s6, s6, \deadline
    bltz s6, 5b
    .endm

    .macro fall
    .if !fixed
    wait_for s5
    add s5, s5, a4
    .endif
    sw s3, 0x108(s4)
    .endm

    .macro rise
    .if !fixed
    wait_for s5
    add s5, s5, s7
    .endif
    sw s3, 0x104(s4)
    .endm

    .macro prior_sample
    .if !fixed
    sub t0, s5, s8
    wait_for t0
    lw t0, 0(s4)
    .endif
    .endm

    .macro fixed_sample
    .if fixed
    lw t0, 0(s4)
    .endif
    .endm

    .macro ack_bit
    bexti t0, t0, 4
    sh1add s2, s2, t0
    .endm

    .macro pack_bit
    bexti t0, t0, 4
    or t5, t5, t0
    .endm

    .macro data_clock advance, work:vararg
    prior_sample
    fall
    andi t1, t4, 32
    sw t1, 0x10c(s4)
    .if tight && \advance
    pad 1
    rori t4, t4, 1
    fixed_sample
    .else
    pad 2
    fixed_sample
    rori t4, t4, 1
    .endif
    \work
    pad low_pad
    rise
    pack_bit
    .endm

/* TDI leads TDO by one slot. Capture three ACK bits followed by 32
 * data bits, then finish the current scan before rejecting ACK.
 * a0: input; a1: output; a2: frames; a3: schedule; a4: runtime half. */
    .macro arm_drw half, odd
    .if \half
    .section .scan_overlay.arm_jtag.\half,"ax",@progbits
    .else
    .section .fast,"ax",@progbits
    .endif
    .set fixed, \half != 0
    .set tight, \half == 6
    .set low_pad, \half - 6
    .set high_pad, \half - 6 - \odd
    .globl arm_drw_\half
    .type arm_drw_\half,@function
arm_drw_\half:
    addi sp, sp, -48
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    sw s4, 16(sp)
    lw s0, 16(a3)
    seqz s1, s0
    slli s1, s1, 2
    lw a5, 4(a3)
    lw a6, 8(a3)
    lw a7, 12(a3)
    lw a3, 0(a3)
    li s3, 64
    li s4, 0xc0000
    .if !fixed
    sw s5, 20(sp)
    sw s6, 24(sp)
    sw s7, 28(sp)
    sw s8, 32(sp)
    xori s7, a4, 23
    seqz s7, s7
    sub s7, a4, s7
    li s8, 3
    divu s8, a4, s8
    sub s8, s7, s8
    csrr s5, mcycle
    add s5, s5, a4
    .endif
    .option push
    .option rvc
    .balign 8
    .option pop
4:
    lw t4, 0(a0)
    slli t1, t4, 1
    xor t1, t1, t4
    xori t1, t1, 1
    srli t6, t4, 31
    slli t6, t6, 5
    or t6, t6, a7
    rori t4, t1, 27
    add a0, a0, s0
    mv t3, a3
    li t2, 6
    li s2, 0
1:
    prior_sample
    fall
    lbu t1, 0(t3)
    sw t1, 0x10c(s4)
    fixed_sample
    addi t3, t3, 1
    pad low_pad
    rise
    ack_bit
    addi t2, t2, -1
    pad high_pad
    bnez t2, 1b

    /* TDI data bit 0 and ACK bit 2. */
    prior_sample
    fall
    andi t1, t4, 32
    sw t1, 0x10c(s4)
    pad 2
    fixed_sample
    rori t4, t4, 1
    li t2, 15
    pad low_pad
    rise
    ack_bit
    li t5, 0
    pad high_pad + 1
2:
    data_clock 0, rori t5, t5, 1
    rori t5, t5, 1
    pad high_pad
    data_clock 1, addi t2, t2, -1
    pad high_pad - 1
    bnez t2, 2b

    /* TDI data bit 31, then BYPASS or Update-DR. */
    prior_sample
    fall
    andi t1, t4, 32
    or t1, t1, a6
    sw t1, 0x10c(s4)
    pad 1
    fixed_sample
    rori t5, t5, 1
    pad low_pad
    rise
    pack_bit
    rori t5, t5, 1
    pad high_pad + 1
    prior_sample
    fall
    nop
    sw t6, 0x10c(s4)
    pad 2
    fixed_sample
    mv t2, a5
    pad low_pad
    rise
    pack_bit
    andi s2, s2, 7
    pad high_pad + 1

    /* Finish Update-DR and enter Run-Test/Idle. */
    fall
    sw a6, 0x10c(s4)
    rori t5, t5, 1
    srli t6, t5, 16
    pad low_pad + 1
    rise
    pad high_pad + 5
    fall
    sw a7, 0x10c(s4)
    xori s2, s2, 2
    pad low_pad + 3
    rise
    pad high_pad + 5
3:
    fall
    pad low_pad + 5
    rise
    addi t2, t2, -1
    pad high_pad + 3
    bnez t2, 3b
    bnez s2, 6f
    sh t5, 0(a1)
    sh t6, 2(a1)
    add a1, a1, s1
    addi a2, a2, -1
    bnez a2, 4b
6:
    fall

    /* Convert wire-order ACK and combine it with the remaining count. */
    xori s2, s2, 2
    srli a0, s2, 2
    andi t1, s2, 2
    or a0, a0, t1
    andi t1, s2, 1
    sh2add a0, t1, a0
    sh3add a0, a2, a0
    .if !fixed
    lw s5, 20(sp)
    lw s6, 24(sp)
    lw s7, 28(sp)
    lw s8, 32(sp)
    .endif
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    lw s3, 12(sp)
    lw s4, 16(sp)
    addi sp, sp, 48
    ret
    .size arm_drw_\half, .-arm_drw_\half
    .endm

#define ARM_DRW(mhz, half, odd) arm_drw half, odd ;
LITE_DEBUG_SHORT_PHASE_CLOCKS(ARM_DRW)
ARM_DRW(0, 0, 0)
    .option pop
