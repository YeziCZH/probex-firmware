/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/* Frozen qualified schedule; retired generator is indexed in the historical archive.
 * HPM5151 / 400 MHz single-issue D25. DO snapshots preserve other pins.
 * Whole-port writes schedule both clock halves; no branches,
 * calls, CSR reads or RAM accesses occur inside an eight-bit waveform.
 * The synchronized FGPIO input exposes the previous target TDO later than
 * the pad transition. Read that delayed value three issue slots after the
 * next nTDI rise, then fold it into the response. This aperture is qualified
 * only for the 400 MHz HPM5151 profile; it is not an instantaneous pad read.
 * The final TDO is drained separately. Final TCK is low and TMSC input.
 * At 50 MHz each suffix has its own first bit, with two extra high slots
 * after a dispatch gap. No first-bit test or branch enters the waveform.
 */
#define CJTAG_D25_FGPIO_BASE 0x000c0000
.option push
.option norvc
.macro PAD n
.rept \n
    addi t4, t4, 0
.endr
.endm
.macro PREPARE name
    lw t4, 0(a3)
    andi t4, t4, -193
    not a0, a0
    andi t2, a0, 1
    slli t2, t2, 7
    or t2, t2, t4
    andi t3, a2, 1
    slli t3, t3, 7
    or t3, t3, t4
    li t6, 8
    sub a1, t6, a1
    sll a0, a0, a1
    sll a2, a2, a1
    la a6, .Lentries_\name
    slli t6, a1, 2
    add a6, a6, t6
    lw t6, 0(a6)
    ori a6, t2, 64
    ori t0, t4, 64
    li a7, 0
    sw t2, 0(a3)
    sw t1, 0(a4)
    PAD 3
.endm
.macro FIXED_BIT name, index, p1, p2, p3, lead=0
/* At 50 MHz, move one slot from the third high phase to the first low
 * phase, and one slot from the second high phase to its low. A steady
 * bit still uses 24 slots, with the TDO sample at the same position. */
.Lbit\index\()_\name:
    sw a6, 0(a3)           /* nTDI rising edge */
    ori t6, t3, 64
    PAD 1
    lw a5, -256(a3)       /* previous TDO through FGPIO input pipeline */
    PAD ((\p1/2)-4+\lead)
    sw t3, 0(a3)           /* TMS falling edge and data */
.if \index > 0
    bexti a5, a5, 7
    sh1add a7, a7, a5
.else
    PAD 2
.endif
    PAD (\p1-(\p1/2)-3)
.if \p1 == 8
    PAD 1
.endif
    sw t6, 0(a3)           /* TMS rising edge */
    sw t1, 4(a4)
.if \index < 7
    bexti t2, a0, (\index+1)
.if \p2 != 8
    slli t2, t2, 7
.endif
.else
.if \p2 == 8
    PAD 1
.else
    PAD 2
.endif
.endif
    PAD ((\p2/2)-4)
    sw t4, 0(a3)           /* TDO falling edge */
.if \index < 7
.if \p2 == 8
    slli t2, t2, 7
.endif
    or t2, t2, t4
    bexti t3, a2, (\index+1)
    slli t3, t3, 7
.else
.if \p2 == 8
    PAD 4
.else
    PAD 3
.endif
.endif
    PAD (\p2-(\p2/2)-4)
    sw t0, 0(a3)           /* TDO rising edge */
.if \index < 7
    or t3, t3, t4
.else
    PAD 1
.endif
    ori a6, t2, 64
.if \p3 == 8
    PAD ((\p3/2)-4)
.else
    PAD ((\p3/2)-3)
.endif
    sw t2, 0(a3)           /* next nTDI falling */
    PAD (\p3-(\p3/2)-2)
.if \index < 7
    sw t1, 0(a4)
.else
    PAD 1
.endif
.endm


#define CJTAG_20_PERIOD 18
#define CJTAG_25_PERIOD 14
.section .scan_overlay.cjtag.9, "ax", @progbits
.balign 32
.global probex_board_cjtag_d25_shift_20mhz
.type probex_board_cjtag_d25_shift_20mhz, @function
probex_board_cjtag_d25_shift_20mhz:
    csrrci t5, mstatus, 8
    lbu t6, 0(a3)
    beqz t6, .Ldisabled_probex_board_cjtag_d25_shift_20mhz
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)
    li a5, (CJTAG_D25_FGPIO_BASE + 0)
    li t0, 64
    li t1, 128
    PREPARE probex_board_cjtag_d25_shift_20mhz
    jr t6
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 0, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 1, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 2, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 3, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 4, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 5, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 6, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_20mhz, 7, CJTAG_20_PERIOD, CJTAG_20_PERIOD, CJTAG_20_PERIOD, 0
    PAD 3
    lw a5, -256(a3)
    bexti a5, a5, 7
    sh1add a7, a7, a5
    li t2, 85
    srli t3, a7, 1
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 1
    or a7, a7, t3
    li t2, 51
    srli t3, a7, 2
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 2
    or a7, a7, t3
    li t2, 15
    srli t3, a7, 4
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 4
    or a7, a7, t3
    andi t5, t5, 8
    csrs mstatus, t5
    srl a0, a7, a1
    ret
.Ldisabled_probex_board_cjtag_d25_shift_20mhz:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0x80000000
    ret
.size probex_board_cjtag_d25_shift_20mhz, .-probex_board_cjtag_d25_shift_20mhz
.balign 4
.Lentries_probex_board_cjtag_d25_shift_20mhz:
    .word .Lbit0_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit1_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit2_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit3_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit4_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit5_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit6_probex_board_cjtag_d25_shift_20mhz
    .word .Lbit7_probex_board_cjtag_d25_shift_20mhz

.section .scan_overlay.cjtag.7, "ax", @progbits
.balign 32
.global probex_board_cjtag_d25_shift_25mhz
.type probex_board_cjtag_d25_shift_25mhz, @function
probex_board_cjtag_d25_shift_25mhz:
    csrrci t5, mstatus, 8
    lbu t6, 0(a3)
    beqz t6, .Ldisabled_probex_board_cjtag_d25_shift_25mhz
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)
    li a5, (CJTAG_D25_FGPIO_BASE + 0)
    li t0, 64
    li t1, 128
    PREPARE probex_board_cjtag_d25_shift_25mhz
    jr t6
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 0, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 1, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 2, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 3, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 4, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 5, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 6, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    FIXED_BIT probex_board_cjtag_d25_shift_25mhz, 7, CJTAG_25_PERIOD, CJTAG_25_PERIOD, CJTAG_25_PERIOD, 0
    PAD 3
    lw a5, -256(a3)
    bexti a5, a5, 7
    sh1add a7, a7, a5
    li t2, 85
    srli t3, a7, 1
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 1
    or a7, a7, t3
    li t2, 51
    srli t3, a7, 2
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 2
    or a7, a7, t3
    li t2, 15
    srli t3, a7, 4
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 4
    or a7, a7, t3
    andi t5, t5, 8
    csrs mstatus, t5
    srl a0, a7, a1
    ret
.Ldisabled_probex_board_cjtag_d25_shift_25mhz:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0x80000000
    ret
.size probex_board_cjtag_d25_shift_25mhz, .-probex_board_cjtag_d25_shift_25mhz
.balign 4
.Lentries_probex_board_cjtag_d25_shift_25mhz:
    .word .Lbit0_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit1_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit2_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit3_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit4_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit5_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit6_probex_board_cjtag_d25_shift_25mhz
    .word .Lbit7_probex_board_cjtag_d25_shift_25mhz

.section .scan_overlay.cjtag.6, "ax", @progbits
.balign 32
#define CJTAG_30_PERIOD_A 12
#define CJTAG_30_PERIOD_B 12
.global probex_board_cjtag_d25_shift_30mhz
.type probex_board_cjtag_d25_shift_30mhz, @function
probex_board_cjtag_d25_shift_30mhz:
    csrrci t5, mstatus, 8
    lbu t6, 0(a3)
    beqz t6, .Ldisabled_probex_board_cjtag_d25_shift_30mhz
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)
    li a5, (CJTAG_D25_FGPIO_BASE + 0)
    li t0, 64
    li t1, 128
    PREPARE probex_board_cjtag_d25_shift_30mhz
    jr t6
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 0, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 1, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 2, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 3, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 4, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 5, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 6, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    FIXED_BIT probex_board_cjtag_d25_shift_30mhz, 7, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_A, CJTAG_30_PERIOD_B, 0
    PAD 3
    lw a5, -256(a3)
    bexti a5, a5, 7
    sh1add a7, a7, a5
    li t2, 85
    srli t3, a7, 1
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 1
    or a7, a7, t3
    li t2, 51
    srli t3, a7, 2
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 2
    or a7, a7, t3
    li t2, 15
    srli t3, a7, 4
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 4
    or a7, a7, t3
    andi t5, t5, 8
    csrs mstatus, t5
    srl a0, a7, a1
    ret
.Ldisabled_probex_board_cjtag_d25_shift_30mhz:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0x80000000
    ret
.size probex_board_cjtag_d25_shift_30mhz, .-probex_board_cjtag_d25_shift_30mhz
.balign 4
.Lentries_probex_board_cjtag_d25_shift_30mhz:
    .word .Lbit0_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit1_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit2_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit3_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit4_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit5_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit6_probex_board_cjtag_d25_shift_30mhz
    .word .Lbit7_probex_board_cjtag_d25_shift_30mhz

.macro CJTAG_MID_SHIFT name, period, long_period
.section .scan_overlay.cjtag.10, "ax", @progbits
.balign 32
.global \name
.type \name, @function
\name:
    csrrci t5, mstatus, 8
    lbu t6, 0(a3)
    beqz t6, .Ldisabled_\name
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)
    li a5, (CJTAG_D25_FGPIO_BASE + 0)
    li t0, 64
    li t1, 128
    PREPARE \name
    jr t6
    FIXED_BIT \name, 0, \period, \period, \period, 0
    FIXED_BIT \name, 1, \period, \period, \period, 0
    FIXED_BIT \name, 2, \period, \period, \long_period, 0
    FIXED_BIT \name, 3, \period, \period, \period, 0
    FIXED_BIT \name, 4, \period, \period, \period, 0
    FIXED_BIT \name, 5, \period, \period, \long_period, 0
    FIXED_BIT \name, 6, \period, \period, \period, 0
    FIXED_BIT \name, 7, \period, \period, \long_period, 0
    PAD 3
    lw a5, -256(a3)
    bexti a5, a5, 7
    sh1add a7, a7, a5
    li t2, 85
    srli t3, a7, 1
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 1
    or a7, a7, t3
    li t2, 51
    srli t3, a7, 2
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 2
    or a7, a7, t3
    li t2, 15
    srli t3, a7, 4
    and t3, t3, t2
    and a7, a7, t2
    slli a7, a7, 4
    or a7, a7, t3
    andi t5, t5, 8
    csrs mstatus, t5
    srl a0, a7, a1
    ret
.Ldisabled_\name:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0x80000000
    ret
.size \name, .-\name
.balign 4
.Lentries_\name:
    .word .Lbit0_\name
    .word .Lbit1_\name
    .word .Lbit2_\name
    .word .Lbit3_\name
    .word .Lbit4_\name
    .word .Lbit5_\name
    .word .Lbit6_\name
    .word .Lbit7_\name
.endm

    CJTAG_MID_SHIFT probex_board_cjtag_d25_shift_18mhz, 20, 20


    .macro DMI_ENTRY name, byte, mode, half, width=8, capacity=8
    .section .scan_overlay.cjtag.\half, "ax", @progbits
    .align 5
    .global \name
    .type \name, @function
\name:
    addi sp, sp, -48
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    sw s4, 16(sp)
    sw s5, 20(sp)
    sw s6, 24(sp)
    sw s7, 28(sp)
    sw s8, 32(sp)
    sw s9, 36(sp)
    sw s10, 40(sp)
    sw ra, 44(sp)
    mv s3, a0
    andi s4, a1, 0x1ff
    li s5, 0
    mv s6, a2
    li s7, 0
    mv s8, a3
    li s9, 0
    li s10, 0
    .if \mode == 2
    mv s0, a4
    .endif
    .if \mode == 1
    mv t4, a4
    .else
    li t4, 0
    .endif
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)
    li a5, (CJTAG_D25_FGPIO_BASE + 0)
    li t0, 64
    li t1, 128
.Lnext_\name:
    csrrci t5, mstatus, 8
    lbu t6, 0(s8)
    beqz t6, .Ldisabled_\name
    lw a6, 0(a3)
    andi a6, a6, -193
    li a2, 0
    li a1, \width
    li t6, ((46+\width-1)/\width)
    bgeu s7, t6, .Lidle_\name
    slli a0, s3, 3
    or a0, a0, s5
    srli s5, s3, (\width-3)
    andi s5, s5, 7
    srli s3, s3, \width
    slli t6, s4, (32-\width)
    or s3, s3, t6
    srli s4, s4, \width
    bnez s7, .Lnot_first_\name
    li a2, 1
.Lnot_first_\name:
    li t6, ((46+\width-1)/\width-1)
    bne s7, t6, .Lemit_\name
    .if \width == 16
    slli a0, a0, 20
    srli a0, a0, 20
    li a2, 0x1800
    li a1, 14
    .elseif \width == 12
    andi a0, a0, 0xff
    li a2, 0x180
    li a1, 10
    .else
    andi a0, a0, 0x0f
    li a2, 0x18
    li a1, 6
    .endif
    li t6, 2
    bgeu s6, t6, .Ltwo_idle_\name
    add a1, a1, s6
    li s6, 0
    j .Lemit_\name
.Ltwo_idle_\name:
    addi s6, s6, -2
    li a1, \width
    j .Lemit_\name
.Lidle_\name:
    li a0, 0
    li t6, \width
    bgeu s6, t6, .Lidle_count_\name
    mv a1, s6
.Lidle_count_\name:
    sub s6, s6, a1
.Lemit_\name:
    .if \mode == 2
    /* The scheduled byte epilogue expects its original 16-byte save area. */
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    .endif
    PREPARE \byte
    jalr ra, 0(t6)
        /* proper call/return pairing for the return predictor */
.Ldrained_\name:
    /* The byte epilogue has drained TDO and restored the caller's MIE. */
    li t6, ((46+\width-1)/\width)
    bgeu s7, t6, .Lcaptured_\name
    .if \width == 16
    slli t2, s7, 4
    .elseif \width == 12
    slli t2, s7, 3
    slli t3, s7, 2
    add t2, t2, t3
    .else
    slli t2, s7, 3
    .endif
    li t6, 32
    bgeu t2, t6, .Lupper_\name
    sll t3, a0, t2
    or s9, s9, t3
    .if \width == 12
    li t6, 2
    bne s7, t6, .Lcaptured_\name
    srli t3, a0, 8
    or s10, s10, t3
    .endif
    j .Lcaptured_\name
.Lupper_\name:
    addi t2, t2, -32
    sll t3, a0, t2
    or s10, s10, t3
.Lcaptured_\name:
    addi s7, s7, 1
    li t6, ((46+\width-1)/\width)
    bltu s7, t6, .Lnext_\name
    bnez s6, .Lnext_\name
    srli a0, s9, 3
    slli t2, s10, 29
    or a0, a0, t2
    srli a1, s10, 3
    andi a1, a1, 0x1ff
    lui t2, 0x80000
    or a1, a1, t2
    j .Lreturn_\name
.Ldisabled_\name:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0
    li a1, 0
.Lreturn_\name:
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    lw s3, 12(sp)
    lw s4, 16(sp)
    lw s5, 20(sp)
    lw s6, 24(sp)
    lw s7, 28(sp)
    lw s8, 32(sp)
    lw s9, 36(sp)
    lw s10, 40(sp)
    lw ra, 44(sp)
    addi sp, sp, 48
    ret
    .size \name, .-\name
    .endm


    DMI_ENTRY probex_board_cjtag_d25_dmi_20mhz, probex_board_cjtag_d25_shift_20mhz, 7, 9

    DMI_ENTRY probex_board_cjtag_d25_dmi_25mhz, probex_board_cjtag_d25_shift_25mhz, 7, 7

    DMI_ENTRY probex_board_cjtag_d25_dmi_30mhz, probex_board_cjtag_d25_shift_30mhz, 7, 6

    DMI_ENTRY probex_board_cjtag_d25_dmi_18mhz, probex_board_cjtag_d25_shift_18mhz, 7, 10

.option pop
