/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

    .option push
    .option norvc

/* t2 holds the active toggle bytes. Sample the prior bit before the
 * next byte is prefetched. */
    .macro raw_pulse shift, mhz, half, work:vararg
    sw a7, 0x108(a6)
    andi t1, t2, 160
    sw t1, 0x10c(a6)
    .if \mhz == 30
    nop
    .endif
    lw t0, 0(a6)
    .if \shift
    srli t2, t2, 8
    .endif
    \work
    .if \mhz != 30
    nop
    .endif
    .rept \half - 6
    nop
    .endr
    sw a7, 0x104(a6)
    .endm

    .macro raw_low bit
    bexti t0, t0, 4
    sh\bit\()add t5, t0, t5
    .endm

    .macro raw_high_bits shift
    andi t0, t0, 16
    sh\shift\()add t5, t0, t5
    .endm

/* a0: TX, a1: RX, a2: byte count, a3: carry, a4: first masks,
 * a5: toggle table. The C caller reserves the prefetched tail. */
    .macro raw_shift mhz, half, odd
    .section .scan_overlay.arm_jtag.\half,"ax",@progbits
    .globl fgpio_raw_jtag_shift_\half
    .type fgpio_raw_jtag_shift_\half,@function
fgpio_raw_jtag_shift_\half:
    li a6, 0xc0000
    li a7, 64
    .if \mhz == 9
    .balign 32
    .rept 4
    nop
    .endr
    .elseif \mhz == 10
    .balign 16
    .else
    .balign 8
    .endif
    mv t2, a4
    j 3f
    /* First clock of subsequent bytes. It completes the previous byte. */
1:
    raw_pulse 1, \mhz, \half, lbu t3, 1(a0)
    raw_high_bits 3
    sb t5, 0(a1)
    addi a1, a1, 1
    .rept \half - 6 - \odd
    nop
    .endr
2:
    raw_pulse 1, \mhz, \half, sh2add t4, t3, a3
    bexti t5, t0, 4
    xor t4, t4, t3
    andi t4, t4, 255
    nop
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, sh2add t4, t4, a5
    raw_low 1
    nop
    srli a3, t3, 6
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, nop
    raw_low 2
    lw t2, 0(t4)
    addi a2, a2, -1
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, lbu t3, 2(a0)
    raw_low 3
    nop
    addi a0, a0, 2
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, sh2add t4, t3, a3
    andi t0, t0, 16
    or t5, t5, t0
    nop
    xor t4, t4, t3
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, andi t4, t4, 255
    raw_high_bits 1
    nop
    sh2add t4, t4, a5
    .rept \half - 6 - \odd
    nop
    .endr
    raw_pulse 1, \mhz, \half, srli a3, t3, 6
    raw_high_bits 2
    lw t2, 0(t4)
    .rept \half - 6 - \odd
    nop
    .endr
    bnez a2, 1b
    sw a7, 0x108(a6)
    nop
    nop
    .if \mhz == 30
    nop
    .endif
    lw t0, 0(a6)
    raw_high_bits 3
    sb t5, 0(a1)
    j 4f
    /* Start the pipeline. Discard the pin value from before clock 0. */
3:
    raw_pulse 1, \mhz, \half, lbu t3, 1(a0)
    .rept \half - 6 - \odd
    nop
    .endr
    nop
    nop
    nop
    j 2b
4:
    ret
    .size fgpio_raw_jtag_shift_\half, .-fgpio_raw_jtag_shift_\half
    .endm

#define RAW_CLOCK(mhz, half, odd) raw_shift mhz, half, odd ;
LITE_RAW_JTAG_CLOCKS(RAW_CLOCK)
    .option pop
