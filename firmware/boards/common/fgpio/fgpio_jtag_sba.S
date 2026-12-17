/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

    .option push
    .option norvc

    .macro delay slots
    .rept \slots
    nop
    .endr
    .endm

    .macro sample_early
    .if !late
    lw t0, 0(a7)
    .endif
    .endm

    .macro sample_late
    .if late
    lw t0, 0(a7)
    .endif
    .endm

    .macro data_low work:vararg
    sw s0, 0x108(a7)
    andi t1, t4, 32
    sw t1, 0x10c(a7)
    nop
    nop
    sample_early
    rori t4, t4, 1
    \work
    sample_late
    delay low_pad
    sw s0, 0x104(a7)
    bexti t0, t0, 4
    or t5, t5, t0
    .endm

/* a0: input frames; a1: output words; a2: suffix clocks; a3: frames;
 * a4: write flag; a5: suffix transitions. Return status:remaining. */
    .macro sba_frames half, odd
    .section .scan_overlay.arm_jtag.\half,"ax",@progbits
    .set low_pad, \half - 6
    .set high_pad, \half - 6 - \odd
    .set late, \half == 6 || \half == 9
    .globl fgpio_lite_sba_frames_\half
    .type fgpio_lite_sba_frames_\half,@function
fgpio_lite_sba_frames_\half:
    addi sp, sp, -16
    sw s0, 0(sp)
    slli a4, a4, 3
    li a7, 0xc0000
    li s0, 64
    lw t4, 0(a0)
    lw t3, 4(a0)
    li a6, 0
    li t2, 6
    .option push
    .option rvc
    .balign 8
    .option pop
1:
    sw s0, 0x108(a7)
    lbu t1, 0(t3)
    sw t1, 0x10c(a7)
    sample_early
    addi t3, t3, 1
    .if late
    addi t2, t2, -1
    .endif
    sample_late
    delay low_pad
    sw s0, 0x104(a7)
    bexti t0, t0, 4
    sh1add a6, a6, t0
    .if !late
    addi t2, t2, -1
    .endif
    delay high_pad
    bnez t2, 1b

    li t2, 16
    li t5, 0
    .option push
    .option rvc
    .balign 8
    .option pop
2:
    /* Work for two payload bits fits in the high and low issue slots. */
    data_low rori t5, t5, 1
    rori t5, t5, 1
    delay high_pad
    data_low addi t2, t2, -1
    delay high_pad
    bnez t2, 2b

    /* Suffix bit 38 has no transition. */
    sw s0, 0x108(a7)
    rori t5, t5, 1
    addi t6, a5, 1
    addi t2, a2, -3
    delay low_pad + 2
    sw s0, 0x104(a7)
    delay high_pad + 5
3:
    sw s0, 0x108(a7)
    lbu t1, 0(t6)
    sw t1, 0x10c(a7)
    addi t6, t6, 1
    addi t2, t2, -1
    delay low_pad + 1
    sw s0, 0x104(a7)
    delay high_pad + 2
    bnez t2, 3b

    /* Prepare the next frame during the last two idle clocks. */
    sw s0, 0x108(a7)
    add a0, a0, a4
    lw t4, 0(a0)
    lw t3, 4(a0)
    andi a6, a6, 3
    li t2, 6
    delay low_pad
    sw s0, 0x104(a7)
    addi t1, a3, -1
    addi t6, a1, 4
    delay high_pad + 3
    sw s0, 0x108(a7)
    delay low_pad + 5
    sw s0, 0x104(a7)
    bnez a6, 5f
    sw t5, 0(a1)
    mv a1, t6
    mv a3, t1
    li a6, 0
    delay high_pad
    .if \half == 9
    sw s0, 0x108(a7)
    delay 12
    .endif
    bnez a3, 1b
5:
    sw s0, 0x108(a7)
    srli a1, a6, 1
    andi t0, a6, 1
    sh1add a1, t0, a1
    mv a0, a3
    lw s0, 0(sp)
    addi sp, sp, 16
    ret
    .size fgpio_lite_sba_frames_\half, .-fgpio_lite_sba_frames_\half
    .endm

#define SBA(mhz, half, odd) sba_frames half, odd ;
LITE_DEBUG_FAST_CLOCKS(SBA)
    .option pop
