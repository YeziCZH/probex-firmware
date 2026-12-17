/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/* HPM5151 / D25, 400 MHz. Scheduled OScan1 on PA06/PA07.
 * Derived from the existing HPM6200 scheduled scanner; distinct hardware
 * addresses and bit positions. Fixed D45 waveform profiles are not emitted.
 * The mode-2 body uses absolute mcycle deadlines and samples TMSC while
 * still input. Interrupt admission and restoration remain per eight bits.
 */
#define CJTAG_SCHEDULE_SECTION .fast
#define CJTAG_DMI_SECTION .fast
    .section CJTAG_SCHEDULE_SECTION, "ax", @progbits
    .align 5
#define CJTAG_D25_FGPIO_BASE 0x000c0000
    .option push
    .option norvc

    .macro DELAY n
    .rept \n
    addi t4, t4, 0
    .endr
    .endm

/* Absolute rising-edge deadlines prevent per-bit work from accumulating
 * into clock error. Signed subtraction is safe for 1..18 MHz periods. */
    .macro RISE mode
    .if \mode == 2
.Lwait_\@:
    csrr s2, mcycle
    sub s2, s2, s1
    bltz s2, .Lwait_\@
    add s1, s1, s0
    .endif
    .endm

/* Share the fixed 25 MHz body with 20 MHz. The conditional padding adds
 * six cycles per TCKC period for the slower variant without another body.
 * The common pad also accounts for the fixed DMI scanner call pattern. */
    .macro PAD20 mode
    .if \mode == 1
    beqz t4, .Lpad_done_\@
    DELAY 6
.Lpad_done_\@:
    DELAY 1
    .endif
    .endm

    .macro BIT name, mode, index, last=7
.Lbit\index\()_\name:
    .if \mode < 5
    sw t2, 0(a3)           /* nTDI low, preload before enabling output */
    .endif
    sw t1, 0(a4)
    .if \mode >= 4
    DELAY 1
    .else
    DELAY 3
    .endif
    RISE \mode
    sw t0, 4(a3)           /* nTDI high */
    .if \mode >= 5
    /* Interleave the independent previous-TDO and current-TMS chains.
     * Keep the DI load before OESET; no input-pipeline stale-data assumption. */
    .if \index > 0
    andi t6, t6, 128
    .endif
    andi t3, a2, 1
    .if \index > 0
    .if \index < 8
    srli t6, t6, (8-\index)
    .elseif \index > 8
    slli t6, t6, (\index-8)
    .endif
    .endif
    slli t3, t3, 7
    .if \index > 0
    or a7, a7, t6
    .endif
    or t3, t3, a6
    srli a0, a0, 1
    srli a2, a2, 1
    .else
    .if \index > 0
    andi t6, t6, 128
    .if \index < 8
    srli t6, t6, (8-\index)
    .elseif \index > 8
    slli t6, t6, (\index-8)
    .endif
    or a7, a7, t6
    .endif
    andi t3, a2, 1
    slli t3, t3, 7
    or t3, t3, a6
    srli a0, a0, 1
    srli a2, a2, 1
    .endif
    .if \mode == 3
    DELAY 5
    .elseif \mode == 4
    DELAY 4
    .elseif \mode == 5
    DELAY 4
    .elseif \mode == 6
    DELAY 3
    .elseif \mode < 2
    DELAY 8
    .endif
    sw t0, 8(a3)
    sw t3, 0(a3)           /* TMS low */
    andi t2, a0, 1
    slli t2, t2, 7
    or t2, t2, a6
    .if \mode == 1
    DELAY 8
    .elseif \mode == 5
    DELAY 4
    .elseif \mode == 6
    DELAY 3
    .elseif \mode != 2
    DELAY 5
    .endif
    PAD20 \mode
    RISE \mode
    sw t0, 4(a3)           /* TMS high */
    .if \mode == 3
    DELAY 6
    .elseif \mode == 4
    DELAY 5
    .elseif \mode == 5
    DELAY 3
    .elseif \mode == 6
    DELAY 2
    .else
    DELAY 8
    .endif
    sw t1, 4(a4)
    /* TMSC is released before the following TDO falling edge. */
    DELAY 2
    sw t0, 8(a3)           /* TDO low */
    .if \mode == 0
    DELAY 10
    .elseif \mode == 1
    DELAY 13
    .elseif \mode == 3
    DELAY 9
    .elseif \mode == 4
    DELAY 8
    .elseif \mode >= 5
    DELAY 7
    /* Preload NEXT nTDI while TMSC is input and TCKC is low. This
     * changes no wire and removes an LSU operation after the TDO read. */
    sw t2, 0(a3)
    .endif
    PAD20 \mode
    RISE \mode
    sw t0, 4(a3)           /* TDO high; keeper holds returned bit */
    .if \index < \last
    .if \mode == 0
    DELAY 15
    .elseif \mode == 1
    DELAY 18
    .elseif \mode == 3
    DELAY 11
    .elseif \mode == 5
    DELAY 11
    .elseif \mode >= 4
    DELAY 10
    .else
    DELAY 12
    .endif
    PAD20 \mode
    sw t0, 8(a3)           /* next nTDI low, still high-Z */
    .if \mode >= 4
    DELAY 2
    .endif
    .else
    .if \mode == 2
    DELAY 12
    .elseif \mode == 3
    DELAY 12
    .elseif \mode >= 4
    DELAY 16
    .else
    DELAY 16
    .endif
    .endif
    lw t6, 0(a5)           /* read while TMSC is still input, before OESET */
    .if \index == \last
    andi t6, t6, 128
    slli t6, t6, (\last-7)
    or a7, a7, t6
    .endif
    .endm

    .macro ENTRY name, mode, width=8
    .global \name
    .type \name, @function
\name:
    .if \mode == 2
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    mv s0, a4             /* fifth argument: CPU cycles per TCKC period */
    .endif
    .if \mode == 1
    mv t4, a4             /* fifth argument: nonzero selects 20 MHz */
    .endif
    csrrci t5, mstatus, 8
    lbu t6, 0(a3)          /* atomic admission against emergency disable */
    beqz t6, .Ldisabled_\name
    li a3, (CJTAG_D25_FGPIO_BASE + 0x100)      /* FGPIO DO[GPIOY] */
    li a4, (CJTAG_D25_FGPIO_BASE + 0x204)      /* FGPIO OE[GPIOY].SET */
    li a5, (CJTAG_D25_FGPIO_BASE + 0)      /* FGPIO DI[GPIOY] */
    lw a6, 0(a3)
    andi a6, a6, -193       /* preserve all except TCKC/TMSC */
    li t0, 64
    li t1, 128
    .if \mode != 1
    li t4, 0
    .endif
    li a7, 0
    xori a0, a0, -1        /* nTDI */
    andi t2, a0, 1
    slli t2, t2, 7
    or t2, t2, a6
    li t6, \width
    sub a1, t6, a1        /* skip leading unrolled slots for short scans */
    la t6, .Lentries_\name
    slli t3, a1, 2
    add t6, t6, t3
    lw t6, 0(t6)
    mv t3, t6
    li t6, 0
    .if \mode >= 5
    sw t2, 0(a3)           /* first nTDI latch before any suffix */
    .else
    sw t0, 8(a3)
    .endif
    .if \mode == 2
    csrr s1, mcycle
    add s1, s1, s0
    .endif
    jr t3
    BIT \name, \mode, 0, (\width-1)
    BIT \name, \mode, 1, (\width-1)
    BIT \name, \mode, 2, (\width-1)
    BIT \name, \mode, 3, (\width-1)
    BIT \name, \mode, 4, (\width-1)
    BIT \name, \mode, 5, (\width-1)
    BIT \name, \mode, 6, (\width-1)
    BIT \name, \mode, 7, (\width-1)
    .if \width > 8
    BIT \name, \mode, 8, (\width-1)
    BIT \name, \mode, 9, (\width-1)
    BIT \name, \mode, 10, (\width-1)
    BIT \name, \mode, 11, (\width-1)
    .endif
    .if \width > 12
    BIT \name, \mode, 12, (\width-1)
    BIT \name, \mode, 13, (\width-1)
    BIT \name, \mode, 14, (\width-1)
    BIT \name, \mode, 15, (\width-1)
    .endif
.Ldone_\name:
    andi t5, t5, 8
    csrs mstatus, t5
    srl a0, a7, a1
    .if \mode == 2
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    addi sp, sp, 16
    .endif
    ret
.Ldisabled_\name:
    andi t5, t5, 8
    csrs mstatus, t5
    li a0, 0x80000000
    .if \mode == 2
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    addi sp, sp, 16
    .endif
    ret
    .size \name, .-\name
    .align 2
.Lentries_\name:
    .word .Lbit0_\name, .Lbit1_\name, .Lbit2_\name, .Lbit3_\name
    .word .Lbit4_\name, .Lbit5_\name, .Lbit6_\name, .Lbit7_\name
    .if \width > 8
    .word .Lbit8_\name, .Lbit9_\name, .Lbit10_\name, .Lbit11_\name
    .endif
    .if \width > 12
    .word .Lbit12_\name, .Lbit13_\name, .Lbit14_\name, .Lbit15_\name
    .endif
    .endm

    ENTRY probex_board_cjtag_d25_shift_scheduled, 2

/* Complete 41-bit DMI scan, reusing the calibrated byte waveform above.
 * a0/a1 = packed request low/high, a2 = additional idle, a3 = drive flag,
 * a4 = 20 MHz selector or scheduled period. Return bits 0..40 + success bit63.
 * Keep request packing and result accumulation in registers across bursts.
 * IRQs are restored by the existing byte epilogue, then masked again before
 * each admission check and port-latch reload. Thus emergency-disable latency
 * remains bounded to 16 bits (30 MHz), 12 bits (20/25 MHz) or eight bits
 * (scheduled/polled); unrelated GPIO ownership is reloaded per burst. */
    .macro DMI_ENTRY name, byte, mode, width=8, capacity=8
    .section CJTAG_DMI_SECTION, "ax", @progbits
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
    xori a0, a0, -1
    andi t2, a0, 1
    slli t2, t2, 7
    or t2, t2, a6
    li t6, \capacity
    sub a1, t6, a1
    la t3, .Lentries_\byte
    slli t6, a1, 2
    add t3, t3, t6
    lw t3, 0(t3)
    li t6, 0
    li a7, 0
    .if \mode >= 5
    sw t2, 0(a3)           /* first nTDI latch before any suffix */
    .else
    sw t0, 8(a3)
    .endif
    .if \mode == 2
    csrr s1, mcycle
    add s1, s1, s0
    .endif
    jalr ra, 0(t3)        /* proper call/return pairing for the return predictor */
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

    DMI_ENTRY probex_board_cjtag_d25_dmi_scheduled, probex_board_cjtag_d25_shift_scheduled, 2
    .option pop
