/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "lite_debug_clocks.h"

#define EVK_FGPIO_BASE 0xc0000
#define EVK_SWCLK_MASK (1 << 6)

    .section .scan_overlay.arm_swd.6,"ax",@progbits
    .option push
    .option norvc

/* Keep the GPIO ordering of the 30 MHz scalar reader. Pack the prior
 * sample during SWCLK low. The last sample is folded after the final fall. */
    .macro rx_fall
    sw a1, 0(a3)
    .endm

    .macro rx_rise
    sw zero, 0(a5)
    sw a1, 0(a2)
    nop
    nop
    nop
    lw t0, 0(a4)
    .endm

    .macro rx_prime
    rx_fall
    nop
    nop
    nop
    nop
    rx_rise
    nop
    .endm

    .macro rx_pack_one
    bexti t0, t0, 7
    or t4, t4, t0
    rori t4, t4, 1
    .endm

    .macro rx_four loop
    rx_fall
    bexti t1, t0, 7
    addi t2, t2, -1
    nop
    nop
    rx_rise
    nop
    rx_fall
    bexti t0, t0, 7
    sh1add t1, t0, t1
    nop
    nop
    rx_rise
    nop
    rx_fall
    bexti t0, t0, 7
    sh2add t1, t0, t1
    nop
    nop
    rx_rise
    nop
    rx_fall
    bexti t0, t0, 7
    sh3add t1, t0, t1
    or t4, t4, t1
    rori t4, t4, 4
    rx_rise
    bnez t2, \loop

    .endm

/* (clocks, clock_mask, set, clear, input, oe_clear) -> prefix:payload.
 * For 34 clocks the first two bits are the prefix. Payload is left aligned
 * for shorter scans. A discard-only 33-clock scan clocks all 33 bits. */
    .balign 16
    .globl fgpio_swd_rx_6
    .type fgpio_swd_rx_6,@function
fgpio_swd_rx_6:
    li t4, 0
    li t5, 0
    li t6, 34
    beq a0, t6, .Lprefix
    addi a0, a0, -1
    srli t2, a0, 2
    andi t3, a0, 3
    rx_prime
    beqz t2, .Ltail
.Lfour:
    rx_four .Lfour
.Ltail:
    beqz t3, .Ldone
.Lone:
    rx_fall
    rx_pack_one
    addi t3, t3, -1
    rx_rise
    bnez t3, .Lone

.Ldone:
    rx_fall
    rx_pack_one
    mv a0, t4
    mv a1, t5
    ret
/* The 34-clock packet always has the same path. Its prefix and tail
 * meet the four-bit loop with one high-phase slot after each sample. */
.Lprefix:
    li t2, 7
    rx_prime
    rx_fall
    bexti t5, t0, 7
    nop
    nop
    nop
    rx_rise
    nop
    rx_fall
    bexti t0, t0, 7
    sh1add t5, t0, t5
    nop
    nop
    rx_rise
    nop
.Lprefix_four:
    rx_four .Lprefix_four
    .rept 3
    rx_fall
    rx_pack_one
    nop
    rx_rise
    nop
    .endr
    rx_fall
    rx_pack_one
    mv a0, t4
    mv a1, t5
    ret
    .size fgpio_swd_rx_6, .-fgpio_swd_rx_6
/* TX uses transition bytes, RX retains the latest bit in bit 31 of
 * the second word. Each fixed profile keeps its original edge slots. */
    .macro tx_fixed half, odd
    .section .scan_overlay.arm_swd.\half,"ax",@progbits
    .globl fgpio_swd_tx_\half
    .type fgpio_swd_tx_\half,@function
fgpio_swd_tx_\half:
    li a3, EVK_FGPIO_BASE
    li a4, EVK_SWCLK_MASK
    .balign 16
1:
    lbu t0, 0(a0)
    sw a4, 0x108(a3)
    nop
    sw t0, 0x10c(a3)
    .if \half == 10 || \half == 15
    .rept \half - 3
    nop
    .endr
    .else
    .rept \half - 2
    nop
    .endr
    .endif
    sw a4, 0x104(a3)
    addi a0, a0, 1
    addi a1, a1, -1
    .if \half == 10 || \half == 15
    .rept \half - 5 - \odd
    nop
    .endr
    .else
    .rept \half - 6 - \odd
    nop
    .endr
    .endif
    bnez a1, 1b
    sw a2, 0x108(a3)
    ret
    .size fgpio_swd_tx_\half, .-fgpio_swd_tx_\half
    .endm

    .macro shift_sample
    slli t3, t2, 31
    srli t1, t1, 1
    or t1, t1, t3
    srli t2, t2, 1
    bexti t0, t0, 7
    slli t0, t0, 31
    or t2, t2, t0
    .endm

    .macro rx_fixed half, odd
    .section .scan_overlay.arm_swd.\half,"ax",@progbits
    .globl fgpio_swd_rx_\half
    .type fgpio_swd_rx_\half,@function
fgpio_swd_rx_\half:
    li a3, EVK_FGPIO_BASE
    li a4, EVK_SWCLK_MASK
    li t0, 0
    li t1, 0
    li t2, 0
    .balign 16
1:
    sw a4, 0x108(a3)
    shift_sample
    .set low_pad\@, \half - 7
    .set high_pad\@, \half - 5 - \half / 3 - \odd
    .if \half == 10
    .set low_pad\@, low_pad\@ - 1
    .set high_pad\@, high_pad\@ + 1
    .endif
    .rept low_pad\@
    nop
    .endr
    sw a4, 0x104(a3)
    .rept \half / 3
    nop
    .endr
    lw t0, 0(a3)
    addi a1, a1, -1
    .rept high_pad\@
    nop
    .endr
    bnez a1, 1b
    sw a4, 0x108(a3)
    shift_sample
    sw t1, 0(a0)
    sw t2, 4(a0)
    ret
    .size fgpio_swd_rx_\half, .-fgpio_swd_rx_\half
    .endm

    tx_fixed 6, 0
#define SWD_SCALAR(mhz, half, odd) tx_fixed half, odd ; rx_fixed half, odd ;
LITE_SWD_SCALAR_CLOCKS(SWD_SCALAR)
    .option pop
