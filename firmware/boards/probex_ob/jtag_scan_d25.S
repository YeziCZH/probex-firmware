/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "jtag_clocks.h"

    .section .fast.probex_ob_scan,"ax",@progbits
    .option push
    .option norvc
    .option norelax

    .macro finish_receive pin, input, low, period, phase, lag
    .set ready\@, 1
    .if \phase >= \low
    nop
    bexti t3, t3, \pin
    slli t3, t3, 31
    or a7, a7, t3
    .set ready\@, 5
    .endif
    .if \lag > 0
    .rept \phase - ready\@
    nop
    .endr
    .set remaining\@, \lag
    .rept \lag
    lw t3, \input(a3)
    srli a7, a7, 1
    nop
    bexti t3, t3, \pin
    slli t3, t3, 31
    or a7, a7, t3
    .set remaining\@, remaining\@ - 1
    .if remaining\@ > 0
    .rept \period - 6
    nop
    .endr
    .endif
    .endr
    .endif
    mv a0, a7
    .endm

    .macro jtag_entry mhz, low, high, slots, capture
    .set period\@, \low + \high
    .set phase\@, \capture % period\@
    .set lag\@, \capture / period\@
    .if lag\@ > 2
    .error "ProbeX OB capture supports at most two delayed periods"
    .endif
    .balign 32
    .global probex_ob_jtag_\mhz
    .type probex_ob_jtag_\mhz, @function
probex_ob_jtag_\mhz:
    li a3, PROBEX_OB_FGPIO_BASE
    li a4, 1 << PROBEX_OB_TCK_PIN
    li a5, 1 << PROBEX_OB_TMS_PIN
    li a6, 1 << PROBEX_OB_TDI_PIN
    li a7, 0
    li t3, 0
    .if \mhz == 18
    add t5, a0, a1
    addi t5, t5, 1
    addi a1, a1, -1
    andi a1, a1, 3
    addi a1, a1, 1
    .endif
    li t0, 4 * period\@
    mul t0, a1, t0
    lla t4, .Lend\@
    sub t4, t4, t0
    lbu t0, 0(a0)
    addi a0, a0, 1
    nop
    slli t1, t0, PROBEX_OB_TDI_PIN
    slli t2, t0, PROBEX_OB_TMS_PIN - 1
    and t1, t1, a6
    and t2, t2, a5
    jr t4
    .balign 32
    .if \mhz == 18
.Lslow_group\@:
    .rept 3
    jtag_slot \low, \high, phase\@
    .endr
    jtag_slot \low, \high, phase\@, .Lslow_group\@
    .else
    .rept \slots
    jtag_slot \low, \high, phase\@
    .endr
    .endif
.Lend\@:
    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)
    finish_receive PROBEX_OB_TDO_PIN, PROBEX_OB_GPIOB_DI, \low, period\@, phase\@, lag\@
    ret
    .size probex_ob_jtag_\mhz, . - probex_ob_jtag_\mhz
    .endm

    .macro jtag_slot low, high, phase, loop=
    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)
    sw t2, PROBEX_OB_GPIOA_TOGGLE(a3)
    sw t1, PROBEX_OB_GPIOB_TOGGLE(a3)
    .if \phase < \low
    .if \phase < 3 || \phase > \low - 3 || \high < 9
    .error "ProbeX OB JTAG sample overlaps an edge or data launch"
    .endif
    .rept \phase - 3
    nop
    .endr
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    lbu t0, 0(a0)
    addi a0, a0, 1
    .rept \low - \phase - 3
    nop
    .endr
    .else
    bexti t3, t3, PROBEX_OB_TDO_PIN
    slli t3, t3, 31
    or a7, a7, t3
    srli a7, a7, 1
    lbu t0, 0(a0)
    addi a0, a0, 1
    .rept \low - 9
    nop
    .endr
    .endif
    sw a4, PROBEX_OB_GPIOB_SET(a3)
    slli t1, t0, PROBEX_OB_TDI_PIN
    slli t2, t0, PROBEX_OB_TMS_PIN - 1
    and t1, t1, a6
    and t2, t2, a5
    .if \phase < \low
    bexti t3, t3, PROBEX_OB_TDO_PIN
    slli t3, t3, 31
    srli a7, a7, 1
    or a7, a7, t3
    .ifnb \loop
    .rept \high - 10
    nop
    .endr
    bne a0, t5, \loop
    .else
    .rept \high - 9
    nop
    .endr
    .endif
    .else
    .if \phase < \low + 5
    .error "ProbeX OB JTAG sample overlaps transition preparation"
    .endif
    .rept \phase - \low - 5
    nop
    .endr
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    .rept \low + \high - \phase - 1
    nop
    .endr
    .endif
    .endm

    .macro jtag_fast_slot low, high, phase, loop=
    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)
    sw t2, PROBEX_OB_GPIOA_TOGGLE(a3)
    sw t1, PROBEX_OB_GPIOB_TOGGLE(a3)
    sw t3, 0(t6)
    addi t6, t6, 4
    .rept \low - 6
    nop
    .endr
    .if \phase == \low - 1
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    .else
    nop
    .endif
    sw a4, PROBEX_OB_GPIOB_SET(a3)
    .if \phase == \low - 1
    lw t1, 0(t5)
    lw t2, 4(t5)
    addi t5, t5, 8
    nop
    .elseif \phase == \low + 1
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    lw t1, 0(t5)
    lw t2, 4(t5)
    addi t5, t5, 8
    .elseif \phase == \low + 2
    lw t1, 0(t5)
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    lw t2, 4(t5)
    addi t5, t5, 8
    .elseif \phase == \low + 3
    lw t1, 0(t5)
    lw t2, 4(t5)
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    addi t5, t5, 8
    .else
    .error "Unsupported fast JTAG capture phase"
    .endif
    .ifnb \loop
    .rept \high - 6
    nop
    .endr
    bne t6, a2, \loop
    .else
    .rept \high - 5
    nop
    .endr
    .endif
    .endm

    .macro jtag_fast_entry mhz, low, high, slots, capture
    .set period\@, \low + \high
    .set phase\@, \capture % period\@
    .balign 32
    .global probex_ob_jtag_\mhz
    .type probex_ob_jtag_\mhz, @function
probex_ob_jtag_\mhz:
    addi sp, sp, -400
    li a3, PROBEX_OB_FGPIO_BASE
    li a4, 1 << PROBEX_OB_TCK_PIN
    li a5, 1 << PROBEX_OB_TMS_PIN
    li a6, 1 << PROBEX_OB_TDI_PIN
    mv t5, sp
    mv t0, a0
    mv t6, a1
.Lprep\@:
    lbu t1, 0(t0)
    addi t0, t0, 1
    slli t2, t1, PROBEX_OB_TMS_PIN - 1
    slli t1, t1, PROBEX_OB_TDI_PIN
    and t2, t2, a5
    and t1, t1, a6
    sw t1, 0(t5)
    sw t2, 4(t5)
    addi t5, t5, 8
    addi t6, t6, -1
    bnez t6, .Lprep\@
    li t3, 0
    /* Enter the first partial group. The branch in the last high slot
     * reuses this group without changing the period or the sample phase. */
    addi t6, sp, 256
    sh2add a2, a1, t6
    addi t0, a1, -1
    andi t0, t0, 3
    addi t0, t0, 1
    li t4, 4 * period\@
    mul t0, t0, t4
    lla t4, .Lend\@
    sub t4, t4, t0
    lw t1, 0(sp)
    lw t2, 4(sp)
    addi t5, sp, 8
    jr t4
    .balign 32
.Lfast_group\@:
    .rept 3
    jtag_fast_slot \low, \high, phase\@
    .endr
    jtag_fast_slot \low, \high, phase\@, .Lfast_group\@
.Lend\@:
    sw a4, PROBEX_OB_GPIOB_CLEAR(a3)
    sw t3, 0(t6)
    addi t6, t6, 4
    .rept phase\@ - 3
    nop
    .endr
    lw t3, PROBEX_OB_GPIOB_DI(a3)
    sw t3, 0(t6)
    li a0, 0
    addi t5, sp, 264
    mv t6, a1
.Lunpack\@:
    lw t3, 0(t5)
    addi t5, t5, 4
    bexti t3, t3, PROBEX_OB_TDO_PIN
    slli t3, t3, 31
    srli a0, a0, 1
    or a0, a0, t3
    addi t6, t6, -1
    bnez t6, .Lunpack\@
    addi sp, sp, 400
    ret
    .size probex_ob_jtag_\mhz, . - probex_ob_jtag_\mhz
    .endm

#define JTAG_SCAN(mhz, low, high) \
    .if low < 9 ; \
        jtag_fast_entry mhz, low, high, PROBEX_OB_SCAN_SLOTS(mhz), PROBEX_OB_JTAG_CAPTURE(mhz) ; \
    .else ; \
        jtag_entry mhz, low, high, PROBEX_OB_SCAN_SLOTS(mhz), PROBEX_OB_JTAG_CAPTURE(mhz) ; \
    .endif ;
    PROBEX_OB_JTAG_FIXED_CLOCKS(JTAG_SCAN)


    .option pop
