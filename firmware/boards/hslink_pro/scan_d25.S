/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "scan_clocks.h"

    /* Assemble each Lite waveform into the image selected by half-period. */
    .macro rate_image profile, half
#ifdef PROBEX_AKALINK_LITE
    .section .scan_overlay.\profile\().\half,"ax",@progbits
#endif
    .endm
    .section .scan_overlay.hslink,"ax",@progbits
    .option push
    .option norvc
    .option norelax

/* A high-slot load is retired in the following low phase. At the block
 * boundary retire that load after the final fall, then drain the delayed
 * bits at their normal sample slots with TCK held low. Shifting the tail
 * into a7 also shifts out the stale samples at the start of the block. */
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

/* Jump into the last 'count' slots. The wrapper bounds count and stages
 * input in DLM. Moving a read only changes its slot and the tail, never
 * the distance between successive edges in the wire loop. */
    .macro scan_entry kind, mhz, low, high, slots, capture
    .ifc \kind,jtag
    rate_image arm_jtag, \low
    .else
    rate_image arm_swd, \low
    .endif
    .set period\@, \low + \high
    .set phase\@, \capture % period\@
    .set lag\@, \capture / period\@
    .if lag\@ > 2
    .error "HSLink capture supports at most two delayed periods"
    .endif
    .balign 32
    .global hslink_\kind\()_\mhz
    .type hslink_\kind\()_\mhz, @function
hslink_\kind\()_\mhz:
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    li a6, 1 << HSLINK_TDI_PIN
    li a7, 0
    li t3, 0
    .set group_size\@, \slots
    .ifc \kind,jtag
    .if \mhz == 18 || \mhz == 20
    /* Enter at the first partial group, then reuse slots for the rest
     * of the raw scan. The full-frame DMI kernels share this ILM. */
    .if \mhz == 18
    .set group_size\@, 4
    .else
    .set group_size\@, 8
    .endif
    add t5, a0, a1
    addi t5, t5, 1
    addi a1, a1, -1
    andi a1, a1, group_size\@ - 1
    addi a1, a1, 1
    .endif
    .endif
    li t0, 4 * period\@
    mul t0, a1, t0
    lla t4, .Lend\@
    sub t4, t4, t0
    .ifc \kind,jtag
    lbu t0, 0(a0)
    addi a0, a0, 1
    nop
    slli t1, t0, HSLINK_TDI_PIN
    slli t2, t0, HSLINK_TMS_PIN - 1
    and t1, t1, a6
    and t2, t2, a5
    .endif
    .ifc \kind,swd_tx
    andi t0, a0, 1
    neg t0, t0
    and t0, t0, a5
    .endif
    jr t4
    .balign 32
    .ifc \kind,swd_rx
    .if \mhz == 30
    /* Join the first two clocks to the 32-slot receiver. Preserve their
     * delayed samples in a1 before they shift out of the return word. */
    .type hslink_swd_rx_data_30, @function
hslink_swd_rx_data_30:
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a7, 0
    li t3, 0
    swd_rx_slot 6, 6, 8
    swd_rx_slot 6, 6, 8
    .endif
    .endif
.Lgroup\@:
    .set first_slot\@, 0
    .ifc \kind,swd_rx
    .if \mhz == 30
    swd_rx_slot 6, 6, 8
    swd_rx_slot 6, 6, 8, "srli a1, a7, 29", nop, nop
    .set first_slot\@, 2
    .endif
    .endif
    .rept group_size\@ - 1 - first_slot\@
    \kind\()_slot \low, \high, phase\@
    .endr
    .if group_size\@ < \slots
    jtag_slot \low, \high, phase\@, .Lgroup\@
    .else
    \kind\()_slot \low, \high, phase\@
    .endif
.Lend\@:
    sw a4, HSLINK_TCK_CLEAR(a3)
    .ifc \kind,jtag
    finish_receive HSLINK_TDO_PIN, HSLINK_TDO_DI, \low, period\@, phase\@, lag\@
    .endif
    .ifc \kind,swd_rx
    finish_receive HSLINK_TMS_PIN, HSLINK_GPIOA_DI, \low, period\@, phase\@, lag\@
    .endif
    .ifc \kind,swd_tx
    li a0, 0
    .endif
    ret
    .size hslink_\kind\()_\mhz, . - hslink_\kind\()_\mhz
    .ifc \kind,swd_rx
    .if \mhz == 30
    .size hslink_swd_rx_data_30, . - hslink_swd_rx_data_30
    .endif
    .endif
    .endm

/* Launch TMS and TDI immediately after the falling edge. Prefetch the
 * next transition byte through a sentinel while the current bit clocks. */
    .macro jtag_slot low, high, phase, repeat_to=
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw t2, HSLINK_GPIOA_TOGGLE(a3)
    sw t1, HSLINK_TCK_TOGGLE(a3)
    .if \phase < \low
    .if \phase < 3 || \phase > \low - 3 || \high < 9
    .error "HSLink JTAG sample overlaps an edge or data launch"
    .endif
    .rept \phase - 3
    nop
    .endr
    lw t3, HSLINK_TDO_DI(a3)
    lbu t0, 0(a0)
    addi a0, a0, 1
    .ifnb \repeat_to
    /* Move the accumulation shift to a spare low slot so the loop
     * branch occupies the final high slot without an extra clock. */
    srli a7, a7, 1
    .rept \low - \phase - 4
    nop
    .endr
    .else
    .rept \low - \phase - 3
    nop
    .endr
    .endif
    .else
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    or a7, a7, t3
    srli a7, a7, 1
    lbu t0, 0(a0)
    addi a0, a0, 1
    .rept \low - 9
    nop
    .endr
    .endif
    sw a4, HSLINK_TCK_SET(a3)
    slli t1, t0, HSLINK_TDI_PIN
    slli t2, t0, HSLINK_TMS_PIN - 1
    and t1, t1, a6
    and t2, t2, a5
    .if \phase < \low
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    .ifb \repeat_to
    srli a7, a7, 1
    .endif
    or a7, a7, t3
    .rept \high - 9
    nop
    .endr
    .ifnb \repeat_to
    bne a0, t5, \repeat_to
    .endif
    .else
    .if \phase < \low + 5
    .error "HSLink JTAG sample overlaps transition preparation"
    .endif
    .rept \phase - \low - 5
    nop
    .endr
    lw t3, HSLINK_TDO_DI(a3)
    .rept \low + \high - \phase - 1
    nop
    .endr
    .endif
    .endm

/* At 30 MHz the caller supplies the two GPIO masks per clock. */
    rate_image arm_jtag, 6
    .balign 32
    .global hslink_jtag_masks_30
    .type hslink_jtag_masks_30, @function
hslink_jtag_masks_30:
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a7, 0
    li t0, 48
    mul t0, a1, t0
    lla t4, .Lmask30_end
    sub t4, t4, t0
    lw t1, 0(a0)
    lw t2, 4(a0)
    addi a0, a0, 8
    jr t4
    .balign 32
    .rept 32
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw t2, HSLINK_GPIOA_TOGGLE(a3)
    sw t1, HSLINK_TCK_TOGGLE(a3)
    lw t1, 0(a0)
    lw t2, 4(a0)
    srli a7, a7, 1
    sw a4, HSLINK_TCK_SET(a3)
    addi a0, a0, 8
    lw t3, HSLINK_TDO_DI(a3)
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    or a7, a7, t3
    .endr
.Lmask30_end:
    sw a4, HSLINK_TCK_CLEAR(a3)
    .rept 7
    nop
    .endr
    lw t3, HSLINK_TDO_DI(a3)
    srli a7, a7, 1
    nop
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    or a0, a7, t3
    ret
    .size hslink_jtag_masks_30, . - hslink_jtag_masks_30

/* A DRW batch takes staged words (including a write sentinel), capture
 * storage, frame count, idle clocks and an input stride of zero or four.
 * The stride also selects the precomputed read/write request transitions. */
    .macro arm_drw_begin frame
    addi sp, sp, -32
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    sw s4, 16(sp)
    sw s5, 20(sp)
    sw s6, 24(sp)
    mv s0, a0
    mv s1, a1
    mv s2, a2
    mv s3, a3
    mv s4, a4
    li s5, 0x48
    beqz s4, .Ldrw_prefix\@
    li s5, 0x50
.Ldrw_prefix\@:
    lw a7, 0(s0)
    add s0, s0, s4
    slli a0, a7, 6
    slli t0, a0, 1
    xor a0, a0, t0
    xor a0, a0, s5
    srli a1, a7, 26
    srli t0, a7, 25
    xor a1, a1, t0
    li a2, 1 << HSLINK_TMS_PIN
\frame:
    .endm

/* Two Run-Test/Idle clocks do the whole frame-to-frame handoff. The first
 * stores the captured word and ACK. The second builds the next TDI stream.
 * A failed ACK discards its staged word and stops before the next frame. */
    .macro arm_drw_tail half, width, mid
    .if \half == 6
    /* Five issue slots per half-cycle after each edge. Move the next
     * load ahead of the second falling edge to hide its latency. */
    sw a4, HSLINK_TCK_CLEAR(a3)
    srli a1, a6, 64 - \width
    andi s6, a7, 7
    srli a0, a7, 3
    slli a1, a1, 29
    or a0, a0, a1
    sw a4, HSLINK_TCK_SET(a3)
    sw a0, 0(s1)
    addi s1, s1, 4
    lw a7, 0(s0)
    add s0, s0, s4
    addi t5, s3, -2
    sw a4, HSLINK_TCK_CLEAR(a3)
    slli a0, a7, 6
    slli t0, a0, 1
    xor a0, a0, t0
    xor a0, a0, s5
    srli a1, a7, 26
    sw a4, HSLINK_TCK_SET(a3)
    srli t0, a7, 25
    xor a1, a1, t0
    addi s2, s2, -1
    mv a2, a5
    nop
    .else
    sw a4, HSLINK_TCK_CLEAR(a3)
    .if \mid
    srli a7, a7, 59 - \width
    srli a0, a0, 3
    slli a1, a7, 29
    or a0, a0, a1
    srli a1, a7, 3
    andi a1, a1, (1 << (\width - 32)) - 1
    .rept \half - 7
    nop
    .endr
    .else
    srli a1, a6, 64 - \width
    mv a0, a7
    .rept \half - 3
    nop
    .endr
    .endif
    sw a4, HSLINK_TCK_SET(a3)
    andi s6, a0, 7
    srli a0, a0, 3
    slli a1, a1, 29
    or a0, a0, a1
    sw a0, 0(s1)
    addi s1, s1, 4
    addi t5, s3, -2
    .rept \half - 8
    nop
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
    lw a7, 0(s0)
    add s0, s0, s4
    slli a0, a7, 6
    slli t0, a0, 1
    xor a0, a0, t0
    xor a0, a0, s5
    srli a1, a7, 26
    .rept \half - 8
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    srli t0, a7, 25
    xor a1, a1, t0
    addi s2, s2, -1
    mv a2, a5
    .rept \half - 5
    nop
    .endr
    .endif
    .endm

    .macro arm_drw_end frame
    li t0, 2
    bne s6, t0, .Ldrw_rejected\@
    bnez s2, \frame
    j .Ldrw_return\@
.Ldrw_rejected\@:
    addi s2, s2, 1
.Ldrw_return\@:
    slli a0, s2, 3
    or a0, a0, s6
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    lw s3, 12(sp)
    lw s4, 16(sp)
    lw s5, 20(sp)
    lw s6, 24(sp)
    addi sp, sp, 32
    ret
    .endm

/* Shift an Idle-to-Idle DR frame as a 32-clock block and a short tail.
 * TDI/TMS transitions rotate through the positions of their GPIO pins.
 * Preserve the raw scanner's TDO slot, including the one-bit lag at 18 MHz. */
    .macro midrate_dr name, low, high, capture, width, batch=0
    rate_image arm_jtag, \low
    .set period\@, \low + \high
    .set lag\@, \capture / period\@
    .if \capture != period\@ - 1 && \capture != period\@ + 3
    .error "Unsupported HSLink midrate TDO slot"
    .endif
    .balign 32
    .global \name
    .type \name, @function
\name:
    .if \batch
    arm_drw_begin .Ldrw_frame\@
    .else
    mv t5, a3
    .endif
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    li a6, 1 << HSLINK_TDI_PIN
    sw a2, HSLINK_GPIOA_TOGGLE(a3)  /* Select-DR on the first rising edge */
    rori t2, a0, 32 - HSLINK_TDI_PIN
    li t1, 1 << ((1 + HSLINK_TMS_PIN) % 32)
    li t0, 32
    li t6, 2
.Lmid_block\@:
    and t4, t1, a5
    and a2, t2, a6
    li t3, 0
    li a7, 0
    j .Lmid_clock\@
    .balign 16
    .if !lag\@
.Lmid_sample\@:
    lw t3, HSLINK_TDO_DI(a3)
    .endif
.Lmid_clock\@:
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw t4, HSLINK_GPIOA_TOGGLE(a3)
    sw a2, HSLINK_TCK_TOGGLE(a3)
    .if lag\@
    lw t3, HSLINK_TDO_DI(a3)
    .endif
    rori t1, t1, 1
    rori t2, t2, 1
    srli a7, a7, 1
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    or a7, a7, t3
    .rept \low - 9 - lag\@
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    and t4, t1, a5
    and a2, t2, a6
    addi t0, t0, -1
    .if lag\@
    .rept \high - 5
    nop
    .endr
    bnez t0, .Lmid_clock\@
    .else
    .rept \high - 6
    nop
    .endr
    bnez t0, .Lmid_sample\@
    lw t3, HSLINK_TDO_DI(a3)
    srli a7, a7, 1
    bexti t3, t3, HSLINK_TDO_PIN
    slli t3, t3, 31
    or a7, a7, t3
    .endif
    addi t6, t6, -1
    beqz t6, .Lmid_end\@
    mv a0, a7
    rori t2, a1, 32 - HSLINK_TDI_PIN
    /* Toggle on the final shift clock and again when returning to Idle. */
    li t1, (1 << ((\width - 30 + HSLINK_TMS_PIN) % 32)) | (1 << ((\width - 28 + HSLINK_TMS_PIN) % 32))
    li t0, \width - 27
    j .Lmid_block\@
.Lmid_end\@:
    .if \batch
    arm_drw_tail \low, \width, 1
    .else
    sw a4, HSLINK_TCK_CLEAR(a3)
    srli a7, a7, 59 - \width
    srli a0, a0, 3 + lag\@
    slli a1, a7, 29 - lag\@
    or a0, a0, a1
    srli a1, a7, 3 + lag\@
    andi a1, a1, (1 << (\width - 32)) - 1
    beqz t5, .Lmid_done\@
    .endif
.Lmid_idle\@:
    sw a4, HSLINK_TCK_CLEAR(a3)
    .rept \low - 1
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    addi t5, t5, -1
    .rept \high - 3
    nop
    .endr
    bnez t5, .Lmid_idle\@
    sw a4, HSLINK_TCK_CLEAR(a3)
.Lmid_done\@:
    .if \batch
    arm_drw_end .Ldrw_frame\@
    .else
    ret
    .endif
    .size \name, . - \name
    .endm

#define MID_DMI(mhz, low, high) midrate_dr hslink_jtag_dmi_##mhz, low, high, HSLINK_JTAG_CAPTURE(mhz), 41 ;
#define MID_ARM(mhz, low, high) \
    midrate_dr hslink_arm_jtag_##mhz##_35, low, high, HSLINK_JTAG_CAPTURE(mhz), 35 ; \
    midrate_dr hslink_arm_jtag_##mhz##_36, low, high, HSLINK_JTAG_CAPTURE(mhz), 36 ;
    HSLINK_UNROLLED_JTAG_CLOCKS(MID_DMI)
    HSLINK_UNROLLED_JTAG_CLOCKS(MID_ARM)
#define MID_BATCH(mhz, low, high) \
    midrate_dr hslink_arm_drw_##mhz##_35, low, high, HSLINK_JTAG_CAPTURE(mhz), 35, 1 ; \
    midrate_dr hslink_arm_drw_##mhz##_36, low, high, HSLINK_JTAG_CAPTURE(mhz), 36, 1 ;
    HSLINK_UNROLLED_JTAG_CLOCKS(MID_BATCH)
#undef MID_BATCH
#undef MID_ARM
#undef MID_DMI

/* Sample the previous bit in slot 3 at 20 MHz and slot 8 at 25/30 MHz.
 * The 20 MHz load matches the raw scanner's 21-cycle falling-edge offset. */
    .macro dmi_sample_low half
    .if \half == 9
    lw t2, HSLINK_TDO_DI(a3)
    .endif
    .endm

    .macro dmi_rise half
    .if \half == 7
    nop
    .elseif \half == 9
    nop
    nop
    .endif
    sw a4, HSLINK_TCK_SET(a3)
    .if \half == 7
    lw t2, HSLINK_TDO_DI(a3)
    .elseif \half == 9
    .rept 3
    nop
    .endr
    .endif
    .endm

    .macro dmi_capture half
    .if \half != 6
    mv t3, t2
    .else
    lw t3, HSLINK_TDO_DI(a3)
    .endif
    .endm

    .macro dmi_data_pair half, next, late=0
    .irp second, 0, 1
    sw a4, HSLINK_TCK_CLEAR(a3)
    bexti t3, t3, HSLINK_TDO_PIN
    sw t1, HSLINK_TCK_TOGGLE(a3)
    dmi_sample_low \half
    slli t3, t3, 31
    rori a0, a0, 1
    and t1, a0, t6
    dmi_rise \half
    or a7, a7, t3
    .if \late && !\second
    srli a7, a7, 1
    dmi_capture \half
    .else
    dmi_capture \half
    srli a7, a7, 1
    .endif
    .if \second
    addi t4, t4, -1
    bnez t4, \next
    .else
    nop
    nop
    .endif
    .endr
    .endm

/* Shift one complete Idle-to-Idle DR frame. */
    .macro jtag_dr_entry name, half, width, batch=0, data0_late=0
    rate_image arm_jtag, \half
    .balign 32
    .global \name
    .type \name, @function
\name:
    .if \batch
    arm_drw_begin .Ldrw_frame\@
    .else
    mv t5, a3
    .endif
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    bexti t1, a0, 0
    slli t1, t1, HSLINK_TDI_PIN
    li a6, 0
    li a7, 0
    li t6, 1 << HSLINK_TDI_PIN
    .set clock\@, 0
    .rept \width + 5
    .if clock\@ == 5
    /* Thirteen pairs shift clocks 5–30. The branch occupies the last slot of the pair. */
    .if \data0_late
    /* The load at clock 7 captures DATA0, after ACK[2] at clock 6.
     * Move it past the independent accumulator shift in that slot only. */
    dmi_data_pair \half, .Ldmi_data0\@
.Ldmi_data0\@:
    dmi_data_pair \half, .Ldmi_data\@, \data0_late
    .endif
.Ldmi_data\@:
    dmi_data_pair \half, .Ldmi_data\@
    .elseif clock\@ < 5 || clock\@ > 30
    sw a4, HSLINK_TCK_CLEAR(a3)
    .if clock\@ == 0
    sw a2, HSLINK_GPIOA_TOGGLE(a3)
    .elseif clock\@ == 1 || clock\@ == \width + 2 || clock\@ == \width + 4
    sw a5, HSLINK_GPIOA_TOGGLE(a3)
    .elseif clock\@ == 31
    bexti t3, t3, HSLINK_TDO_PIN
    .elseif clock\@ > 31
    slli t3, t3, 31
    .else
    nop
    .endif
    sw t1, HSLINK_TCK_TOGGLE(a3)
    dmi_sample_low \half
    .if clock\@ == \width + 4
    slli t3, t3, 31
    or a6, a6, t3
    .elseif clock\@ < 5
    bexti t1, a0, clock\@ + 1
    slli t1, t1, HSLINK_TDI_PIN
    .else
    bexti t1, a1, clock\@ - 31
    slli t1, t1, HSLINK_TDI_PIN
    .endif
    .if clock\@ == 31
    slli t3, t3, 31
    .elseif clock\@ >= 32 && clock\@ <= 36
    or a7, a7, t3
    .elseif (clock\@ >= 37 && clock\@ < \width + 2) || clock\@ == \width + 3
    or a6, a6, t3
    .elseif clock\@ == \width + 2
    slli t3, t3, 31
    .else
    nop
    .endif
    dmi_rise \half
    .if clock\@ >= 4 && clock\@ <= \width + 3
    .if clock\@ == 31
    or a7, a7, t3
    .elseif clock\@ < 36
    srli a7, a7, 1
    .elseif clock\@ == \width + 2
    or a6, a6, t3
    .else
    srli a6, a6, 1
    .endif
    dmi_capture \half
    .if clock\@ == 4
#ifdef PROBEX_AKALINK_LITE
    /* Clock 5 is preloaded. Align bit 5 with TDI before the pair loop
     * rotates once to emit bit 6 on the next clock. */
    rori a0, a0, 32 + 5 - HSLINK_TDI_PIN
#else
    rori a0, a0, 24
#endif
    li t4, 13
    nop
    .else
    .if clock\@ == 31
    srli a7, a7, 1
    .elseif clock\@ == \width + 2
    srli a6, a6, 1
    .else
    nop
    .endif
    nop
    bexti t3, t3, HSLINK_TDO_PIN
    .endif
    .else
    .rept 4
    nop
    .endr
    .if clock\@ == \width + 4 && !\batch
    beqz t5, .Ldmi_done\@
    .else
    nop
    .endif
    .endif
    .endif
    .set clock\@, clock\@ + 1
    .endr
    .if \batch
    arm_drw_tail \half, \width, 0
    .endif
.Ldmi_idle\@:
    sw a4, HSLINK_TCK_CLEAR(a3)
    .rept \half - 1
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    addi t5, t5, -1
    .rept \half - 3
    nop
    .endr
    bnez t5, .Ldmi_idle\@
.Ldmi_done\@:
    sw a4, HSLINK_TCK_CLEAR(a3)
    .if \batch
    arm_drw_end .Ldrw_frame\@
    .else
    srli a1, a6, 64 - \width
    mv a0, a7
    ret
    .endif
    .size \name, . - \name

    .endm

    jtag_dr_entry hslink_jtag_dmi_20, 9, 41
    jtag_dr_entry hslink_jtag_dmi_30, 6, 41
    jtag_dr_entry hslink_arm_jtag_20_35, 9, 35
    jtag_dr_entry hslink_arm_jtag_20_36, 9, 36
    jtag_dr_entry hslink_arm_jtag_30_35, 6, 35, 0, 1
    jtag_dr_entry hslink_arm_jtag_30_36, 6, 36, 0, 1
    jtag_dr_entry hslink_arm_drw_20_35, 9, 35, 1
    jtag_dr_entry hslink_arm_drw_20_36, 9, 36, 1
#ifdef PROBEX_AKALINK_LITE
    jtag_dr_entry hslink_arm_drw_30_35, 6, 35, 1, 1
    jtag_dr_entry hslink_arm_drw_30_36, 6, 36, 1, 1
#endif

    .macro swd_tx_slot low, high, phase
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw t0, HSLINK_GPIOA_TOGGLE(a3)
    srli a0, a0, 1
    .rept \low - 3
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    andi t0, a0, 1
    neg t0, t0
    and t0, t0, a5
    .rept \high - 4
    nop
    .endr
    .endm

    .macro swd_rx_slot low, high, phase, work0=, work1=, work2=, repeat_to=
    sw a4, HSLINK_TCK_CLEAR(a3)
    .if \phase < \low
    .if \phase < 1
    .error "HSLink SWD sample overlaps the falling edge"
    .endif
    .rept \phase - 1
    nop
    .endr
    lw t3, HSLINK_GPIOA_DI(a3)
    .rept \low - \phase - 1
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    srli a7, a7, 1
    bexti t3, t3, HSLINK_TMS_PIN
    slli t3, t3, 31
    or a7, a7, t3
    .ifnb \repeat_to
    addi t2, t2, -1
    .rept \high - 7
    nop
    .endr
    bnez t2, \repeat_to
    .else
    .rept \high - 5
    nop
    .endr
    .endif
    .else
    nop
    bexti t3, t3, HSLINK_TMS_PIN
    slli t3, t3, 31
    or a7, a7, t3
    srli a7, a7, 1
    .rept \low - 6
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    .if \phase == \low
    .error "HSLink SWD sample overlaps the rising edge"
    .endif
    .rept \phase - \low - 1
    nop
    .endr
    lw t3, HSLINK_GPIOA_DI(a3)
    .ifnb \work0
    .if \low + \high - \phase - 1 != 3
    .error "SWD work requires three idle issue slots"
    .endif
    \work0
    \work1
    \work2
    .else
    .rept \low + \high - \phase - 1
    nop
    .endr
    .endif
    .endif
    .endm

#define JTAG_SCAN(mhz, low, high) scan_entry jtag, mhz, low, high, HSLINK_SCAN_SLOTS(mhz), HSLINK_JTAG_CAPTURE(mhz) ;
    HSLINK_JTAG_SCAN_CLOCKS(JTAG_SCAN)

    .section .scan_overlay.hslink_swd,"ax",@progbits
#define SWD_TX_SCAN(mhz, low, high) scan_entry swd_tx, mhz, low, high, HSLINK_SCAN_SLOTS(mhz), 0 ;
    HSLINK_SWD_FIXED_CLOCKS(SWD_TX_SCAN)
#ifndef PROBEX_AKALINK_LITE
    scan_entry swd_tx, 25, 7, 7, HSLINK_JTAG_REPEAT_SLOTS_25, 0
#endif
#define SWD_RX_SCAN(mhz, low, high) scan_entry swd_rx, mhz, low, high, HSLINK_SCAN_SLOTS(mhz), HSLINK_SWD_CAPTURE(mhz) ;
    HSLINK_SWD_FIXED_CLOCKS(SWD_RX_SCAN)

/* One posted AP read at 360 MHz / 18. SWDIO is sampled three cycles
 * after the next fall, using the generic 20 MHz receiver's sample point.
 * a0: aligned result, a1: START-relative transition mask. Failure leaves RX. */
    rate_image arm_swd, 9
    .balign 32
    .global hslink_swd_timed_read_20
    .type hslink_swd_timed_read_20, @function
hslink_swd_timed_read_20:
    mv a2, a0
    mv a0, a1
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    li a6, 1 << HSLINK_SWDIO_DIR_PIN
    sw a5, HSLINK_GPIOA_SET(a3)
    li t0, 0
    .rept 8
    swd_tx_slot 9, 9, 0
    .endr

    /* Host-to-target turnaround. Release PA29 before reversing PA30. */
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw a5, HSLINK_GPIOA_OE_CLEAR(a3)
    sw a6, HSLINK_GPIOA_CLEAR(a3)
    li a7, 0
    li t2, 8
    .rept 4
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    .rept 8
    nop
    .endr

    /* ACK[0] is sampled during ACK[1], ACK[1] during ACK[2],
     * and ACK[2] during the first data slot. */
    swd_rx_slot 9, 9, 3
    swd_rx_slot 9, 9, 3
    swd_rx_slot 9, 9, 3
    sw a4, HSLINK_TCK_CLEAR(a3)
    srli t1, a7, 30
    addi t1, t1, -1
    lw t3, HSLINK_GPIOA_DI(a3)
    li a7, 0
    bexti t3, t3, HSLINK_TMS_PIN
    or t1, t1, t3
    bnez t1, .Ltimed_read_fail_20
    nop
    sw a4, HSLINK_TCK_SET(a3)
    .rept 8
    nop
    .endr

    /* Retire data[0..31] in slots data[1..31] and parity. */
.Ltimed_read_data_20:
    .rept 3
    swd_rx_slot 9, 9, 3
    .endr
    swd_rx_slot 9, 9, 3, repeat_to=.Ltimed_read_data_20

    /* Target-to-host turnaround also samples parity and starts the
     * translator settling interval. PA29 remains released through it. */
    sw a4, HSLINK_TCK_CLEAR(a3)
    cpop t1, a7
    andi t1, t1, 1
    lw t3, HSLINK_GPIOA_DI(a3)
    sw a5, HSLINK_GPIOA_CLEAR(a3)
    bexti t3, t3, HSLINK_TMS_PIN
    xor t1, t1, t3
    .rept 2
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    bnez t1, .Ltimed_read_bad_parity_20
    sw a6, HSLINK_GPIOA_SET(a3)
    sw a7, 0(a2)
    li a0, 1
    .rept 4
    nop
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw a5, HSLINK_GPIOA_OE_SET(a3)
    .rept 7
    nop
    .endr
    sw a4, HSLINK_TCK_SET(a3)
    .rept 8
    nop
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
    ret
.Ltimed_read_bad_parity_20:
    .rept 7
    nop
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
.Ltimed_read_fail_20:
    li a0, 0
    ret
    .size hslink_swd_timed_read_20, . - hslink_swd_timed_read_20

/* The DRW receiver retires each delayed sample in the following slot.
 * Its final three high-phase slots can do independent payload work. */
    .equ .Ldrw_data_pin, HSLINK_TMS_PIN
    .macro drw_rx_slot work0=nop, work1=nop, work2=nop
    swd_rx_slot 6, 6, 8, "\work0", "\work1", "\work2"
    .endm

    /* The request already lowered SWCLK and released PA29. Use the
     * turnaround itself for PA30 settling before the first ACK slot. */
    .macro drw_turn_to_rx prepare_write=0
    nop
    nop
    sw a4, HSLINK_TCK_SET(a3)
    .if \prepare_write
    cpop t1, t6
    slli t2, t6, 1
    srli t4, t6, 31
    .endif
    /* Six slots from DIR through the rise, plus this padding and the
     * next falling edge, leave three cycles beyond the settle guard. */
    .rept HSLINK_SWDIO_SETTLE_CYCLES - 4 - 3 * \prepare_write
    nop
    .endr
    .endm

    .macro drw_direction_tx first_bit, store_read=0
    /* Fall/turnaround already happened. Set the data latch while isolated. */
    sw a5, HSLINK_GPIOA_CLEAR(a3)
    .ifnc \first_bit,zero
    sw \first_bit, HSLINK_GPIOA_SET(a3)
    .endif
    sw a6, HSLINK_GPIOA_SET(a3)
    /* The fixed 360 MHz D25 path gives the translator at least four
     * cycles to change direction before enabling PA29. */
    .rept 5
    nop
    .endr
    sw a5, HSLINK_GPIOA_OE_SET(a3)
    .if \store_read
    sh a7, 0(s1)
    srli t3, a7, 16
    sh t3, 2(s1)
    .endif
    .rept HSLINK_SWDIO_SETTLE_CYCLES + 1 - 3 * \store_read
    nop
    .endr
    .endm

    /* Advance the successful batch during the idle high phase. */
    .macro drw_idle_high
    sw a4, HSLINK_TCK_SET(a3)
    addi s1, s1, 4
    addi s2, s2, -1
    .rept 3
    nop
    .endr
    .endm

/* Both timings use this DRW loop: header and ACK, 34 receive clocks,
 * parity, idle, commit. The PHY supplies the clock and direction actions.
 * a0: remaining word count, a1: halfword-aligned destination.
 * a2: header transitions (fixed slots) or its wire bits (scheduled PHY). */
    .macro swd_drw_read_batch name, fixed
    .balign 32
    .global \name
    .type \name, @function
\name:
    addi sp, sp, -32
    sw ra, 0(sp)
    sw s0, 4(sp)
    sw s1, 8(sp)
    sw s2, 12(sp)
    sw s3, 16(sp)
    mv s0, a0
    mv s1, a1
    lw s2, 0(s0)
    mv s3, a2
    .if \fixed
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    li a6, 1 << HSLINK_SWDIO_DIR_PIN
    .endif
.Ldrw_read_next\@:
    mv a0, s3
    .if \fixed
    sw a5, HSLINK_GPIOA_SET(a3)
    li t0, 0
    .rept 8
    swd_tx_slot 6, 6, 0
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw a5, HSLINK_GPIOA_OE_CLEAR(a3)
    sw a6, HSLINK_GPIOA_CLEAR(a3)
    li a7, 0
    li t3, 0
    /* The two register clears above and the first low phase also
     * contribute to the receive-direction setup window. */
    .rept HSLINK_SWDIO_SETTLE_CYCLES - 6
    nop
    .endr
    .rept 4
    drw_rx_slot
    .endr
    /* Drain ACK before entering the contiguous data and turnaround clocks. */
    sw a4, HSLINK_TCK_CLEAR(a3)
    finish_receive HSLINK_TMS_PIN, HSLINK_GPIOA_DI, 6, 12, 8, 1
    srli a0, a0, 29
    .else
    call hslink_swd_batch_read_ack
    .endif
    addi t1, a0, -1
    bnez t1, .Ldrw_read_done\@

    .if \fixed
    call hslink_swd_rx_data_30
    .else
    call hslink_swd_batch_read_data
    li t0, 3
    bgtu a1, t0, .Ldrw_read_transport_error\@
    .endif
    srli t3, a0, 30
    andi t3, t3, 1
    sh2add a7, a0, a1
    cpop t1, a7
    andi t1, t1, 1
    li a0, 8
    bne t3, t1, .Ldrw_read_done\@
    .if \fixed
    drw_direction_tx zero, 1
    drw_idle_high
    sw a4, HSLINK_TCK_CLEAR(a3)
    .else
    sw a7, 20(sp)
    call hslink_swd_batch_read_idle
    beqz a0, .Ldrw_read_transport_error\@
    lw a7, 20(sp)
    sh a7, 0(s1)
    srli t3, a7, 16
    sh t3, 2(s1)
    addi s1, s1, 4
    addi s2, s2, -1
    .endif
    bnez s2, .Ldrw_read_next\@
    li a0, 1
.Ldrw_read_done\@:
    sw s2, 0(s0)
    lw ra, 0(sp)
    lw s0, 4(sp)
    lw s1, 8(sp)
    lw s2, 12(sp)
    lw s3, 16(sp)
    addi sp, sp, 32
    ret
    .if !\fixed
.Ldrw_read_transport_error\@:
    li a0, 256
    j .Ldrw_read_done\@
    .endif
    .size \name, . - \name
    .endm

    rate_image arm_swd, 6
    swd_drw_read_batch hslink_swd_read_words_30, 1
#ifdef PROBEX_AKALINK_LITE
    .section .fast.swd_scheduled,"ax",@progbits
#endif
    swd_drw_read_batch hslink_swd_read_words_scheduled, 0

/* Compact fixed-rate DRW kernels. The framing, ACK check, parity check,
 * turnaround and buffer commit are shared; instantiations differ only in
 * low/high clock slots and the selected sample point. */
    .macro hslink_pad count
    .if (\count) > 0
    .rept \count
    c.nop
    .endr
    .endif
    .endm

    .macro hslink_fall
    sw a7, HSLINK_TCK_CLEAR(a5)
    .endm

    .macro hslink_rise
    sw a7, HSLINK_TCK_SET(a5)
    .endm

    .macro hslink_rise_sample sample
    sw a7, HSLINK_TCK_SET(a5)
    hslink_pad \sample
    lw t0, HSLINK_GPIOA_DI(a5)
    .endm

    .macro hslink_tx_loop label, low, high
    andi t0, t1, 1
    hslink_fall
    slli t0, t0, HSLINK_TMS_PIN
    sw t0, HSLINK_GPIOA_TOGGLE(a5)
    hslink_pad \low - 5
    hslink_rise
    srli t1, t1, 1
    addi t2, t2, -1
    hslink_pad \high - 6
    bnez t2, \label
    .endm

    .macro hslink_rx_bit
    bexti t0, t0, HSLINK_TMS_PIN
    srli t3, t3, 1
    slli t0, t0, 31
    or t3, t3, t0
    .endm

    .macro hslink_ack_clock low, high, sample
    hslink_fall
    hslink_pad 7 + \low - 7
    hslink_rise_sample \sample
    .endm

/* a0: remaining words, a1: halfword-aligned destination. */
    .macro hslink_read_drw name, half, odd
    .set low\@, \half
    .set high\@, \half - \odd
    .set low_pad\@, \half - 7
    .set high_pad\@, \half - \odd - 7
    .set sample\@, 3
    .balign 32
    .global \name
    .type \name, @function
    .option push
    .option rvc
\name:
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    mv s0, a0
    mv s1, a1
    lw s2, 0(s0)
    li a5, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_SWDIO_DIR_PIN
    li a6, 1 << HSLINK_TMS_PIN
    li a7, 1 << HSLINK_TCK_PIN
    /* Enter with SWDIO released. Take the translator once for the batch. */
    sw a4, HSLINK_GPIOA_SET(a5)
    .rept 4
    c.nop
    .endr
    sw a6, HSLINK_GPIOA_OE_SET(a5)
    .rept HSLINK_SWDIO_SETTLE_CYCLES
    c.nop
    .endr
.Lword\@:
    /* Drive START and the remaining seven request bits. */
    sw a6, HSLINK_GPIOA_SET(a5)
    li t1, ((0x9f ^ (0x9f << 1)) >> 1)
    li t2, 7
    hslink_fall
    hslink_pad 2 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@
.Ltx\@:
    hslink_tx_loop .Ltx\@, low\@, high\@

    /* Host-to-target turnaround. Release PA29 before reversing PA30. */
    hslink_fall
    sw a6, HSLINK_GPIOA_OE_CLEAR(a5)
    sw a4, HSLINK_GPIOA_CLEAR(a5)
    li t2, 32
    li t3, 0
    hslink_pad 4 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti a3, t0, HSLINK_TMS_PIN
    hslink_pad 3 + high_pad\@ - sample\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti t0, t0, HSLINK_TMS_PIN
    sh1add a3, t0, a3
    hslink_pad 2 + high_pad\@ - sample\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti t0, t0, HSLINK_TMS_PIN
    sh2add a3, t0, a3
    addi t4, a3, -1
    hslink_pad 2 + high_pad\@ - sample\@
    bnez t4, .Ldone\@

    /* Retire data[0..31], then parity. */
.Lrx\@:
    hslink_fall
    hslink_rx_bit
    hslink_pad 3 + low_pad\@ - 1
    hslink_rise_sample sample\@
    addi t2, t2, -1
    hslink_pad 2 + high_pad\@ - sample\@
    bnez t2, .Lrx\@
    hslink_fall
    hslink_rx_bit
    cpop t5, t3
    andi t5, t5, 1
    hslink_pad 1 + low_pad\@
    hslink_rise_sample sample\@
    bexti t0, t0, HSLINK_TMS_PIN
    xor t5, t5, t0
    srli s3, t3, 16
    hslink_pad 2 + high_pad\@ - sample\@
    bnez t5, .Lbad_parity\@

    /* Turnaround back to host drive, commit, then one idle clock. */
    hslink_fall
    sw a6, HSLINK_GPIOA_CLEAR(a5)
    sw a4, HSLINK_GPIOA_SET(a5)
    .rept 4
    c.nop
    .endr
    sw a6, HSLINK_GPIOA_OE_SET(a5)
    .rept HSLINK_SWDIO_SETTLE_CYCLES
    c.nop
    .endr
    sh t3, 0(s1)
    sh s3, 2(s1)
    addi s1, s1, 4
    addi s2, s2, -1
    hslink_rise
    hslink_pad 5 + high_pad\@
    hslink_fall
    bnez s2, .Lword\@
    li a3, 1
    j .Ldone\@

.Lbad_parity\@:
    /* Leave the failed word pending. The idle low was already entered. */
    li a3, 8
.Ldone\@:
    sw s2, 0(s0)
    mv a0, a3
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    lw s3, 12(sp)
    addi sp, sp, 16
    .option pop
    ret
    .size \name, . - \name
    .endm

    rate_image arm_swd, 23
    hslink_read_drw hslink_swd_read_words_8, 23, 1
    rate_image arm_swd, 18
    hslink_read_drw hslink_swd_read_words_10, 18, 0
    rate_image arm_swd, 15
    hslink_read_drw hslink_swd_read_words_12, 15, 0
    rate_image arm_swd, 12
    hslink_read_drw hslink_swd_read_words_15, 12, 0
    rate_image arm_swd, 10
    hslink_read_drw hslink_swd_read_words_18, 10, 0
    rate_image arm_swd, 9
    hslink_read_drw hslink_swd_read_words_20, 9, 0

/* a0: remaining words, a1: aligned source. */
    .macro hslink_write_drw name, half, odd
    .set low\@, \half
    .set high\@, \half - \odd
    .set low_pad\@, \half - 7
    .set high_pad\@, \half - \odd - 7
    .set sample\@, 3
    .balign 32
    .global \name
    .type \name, @function
    .option push
    .option rvc

\name:
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    mv s0, a0
    mv s1, a1
    lw s2, 0(s0)
    li a5, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_SWDIO_DIR_PIN
    li a6, 1 << HSLINK_TMS_PIN
    li a7, 1 << HSLINK_TCK_PIN
    /* Reverse the translator from receive to drive once for the batch. */
    sw a4, HSLINK_GPIOA_SET(a5)
    .rept 4
    c.nop
    .endr
.Lwword\@:
    hslink_fall
    sw a6, HSLINK_GPIOA_SET(a5)
    sw a6, HSLINK_GPIOA_OE_SET(a5)
    li t1, ((0xbb ^ (0xbb << 1)) >> 1)
    li t2, 7
    hslink_pad 2 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@
.Lwtx\@:
    hslink_tx_loop .Lwtx\@, low\@, high\@

    /* Release SWDIO and capture the three ACK bits. */
    hslink_fall
    sw a6, HSLINK_GPIOA_OE_CLEAR(a5)
    sw a4, HSLINK_GPIOA_CLEAR(a5)
    li t2, 32
    li t3, 0
    hslink_pad 4 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti a3, t0, HSLINK_TMS_PIN
    hslink_pad 3 + high_pad\@ - sample\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti t0, t0, HSLINK_TMS_PIN
    sh1add a3, t0, a3
    hslink_pad 2 + high_pad\@ - sample\@
    hslink_ack_clock low\@, high\@, sample\@
    bexti t0, t0, HSLINK_TMS_PIN
    sh2add a3, t0, a3
    addi t4, a3, -1
    hslink_pad 2 + high_pad\@ - sample\@
    bnez t4, .Lwdone\@

    /* The target-to-host turnaround also prepares the write transitions. */
    hslink_fall
    lw t3, 0(s1)
    slli t1, t3, 1
    xor t1, t1, t3
    xori t1, t1, 1
    cpop t5, t3
    andi t5, t5, 1
    sw a4, HSLINK_GPIOA_SET(a5)
    .rept 4
    c.nop
    .endr
    hslink_pad low_pad\@
    hslink_rise
    srli t6, t3, 31
    xor t6, t6, t5
    slli t6, t6, HSLINK_TMS_PIN
    li t2, 31
    hslink_pad high_pad\@
    andi t0, t1, 1
    hslink_fall
    slli t0, t0, HSLINK_TMS_PIN
    sw t0, HSLINK_GPIOA_TOGGLE(a5)
    sw a6, HSLINK_GPIOA_OE_SET(a5)
    hslink_pad 4 + low_pad\@
    hslink_rise
    srli t1, t1, 1
    hslink_pad 3 + high_pad\@
.Lwdata\@:
    hslink_tx_loop .Lwdata\@, low\@, high\@
    hslink_fall
    sw t6, HSLINK_GPIOA_TOGGLE(a5)
    hslink_pad 6 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@

    hslink_fall
    sw a6, HSLINK_GPIOA_CLEAR(a5)
    addi s1, s1, 4
    addi s2, s2, -1
    hslink_pad 3 + low_pad\@
    hslink_rise
    hslink_pad 5 + high_pad\@
    bnez s2, .Lwword\@
    li a3, 1
.Lwdone\@:
#ifdef PROBEX_AKALINK_LITE
    /* Scheduled 8 MHz phases expect SWCLK low on entry, including
     * the status read and ACK recovery following the batch. */
    .if \half == 23
    hslink_fall
    .endif
#endif
    sw s2, 0(s0)
    mv a0, a3
    lw s0, 0(sp)
    lw s1, 4(sp)
    lw s2, 8(sp)
    lw s3, 12(sp)
    addi sp, sp, 16
    .option pop
    ret
    .size \name, . - \name
    .endm

#ifdef PROBEX_AKALINK_LITE
    rate_image arm_swd, 23
    hslink_write_drw hslink_swd_write_words_8, 23, 1
#endif
    rate_image arm_swd, 18
    hslink_write_drw hslink_swd_write_words_10, 18, 0
    rate_image arm_swd, 15
    hslink_write_drw hslink_swd_write_words_12, 15, 0
    rate_image arm_swd, 12
    hslink_write_drw hslink_swd_write_words_15, 12, 0
    rate_image arm_swd, 10
    hslink_write_drw hslink_swd_write_words_18, 10, 0
    rate_image arm_swd, 9
    hslink_write_drw hslink_swd_write_words_20, 9, 0



/* a0: remaining word count, a1: aligned source, a2: header transitions.
 * On failure return ACK with the failed word still pending. */
    rate_image arm_swd, 6
    .balign 32
    .global hslink_swd_write_words_30
    .type hslink_swd_write_words_30, @function
hslink_swd_write_words_30:
    addi sp, sp, -16
    sw s0, 0(sp)
    sw s1, 4(sp)
    sw s2, 8(sp)
    sw s3, 12(sp)
    mv s3, a2
    mv s0, a0
    mv s1, a1
    lw s2, 0(s0)
    li a3, HSLINK_FGPIO_BASE
    li a4, 1 << HSLINK_TCK_PIN
    li a5, 1 << HSLINK_TMS_PIN
    li a6, 1 << HSLINK_SWDIO_DIR_PIN
.Ldrw_next_30:
    mv a0, s3
    lw t6, 0(s1)
    sw a5, HSLINK_GPIOA_SET(a3)
    li t0, 0
    .rept 8
    swd_tx_slot 6, 6, 0
    .endr
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw a5, HSLINK_GPIOA_OE_CLEAR(a3)
    sw a6, HSLINK_GPIOA_CLEAR(a3)
    li a7, 0
    li t3, 0
    j .Ldrw_write_turn_30
.Ldrw_return_30:
    sw s2, 0(s0)
    mv a0, a1
    lw s3, 12(sp)
    lw s2, 8(sp)
    lw s1, 4(sp)
    lw s0, 0(sp)
    addi sp, sp, 16
    ret

.Ldrw_write_turn_30:
    drw_turn_to_rx 1
    /* The ACK clocks finish the transition stream and the parity/idle toggles. */
    drw_rx_slot "andi t1, t1, 1", "xor t2, t2, t6", "andi t5, t6, 1"
    drw_rx_slot "xor t4, t4, t1", "andi t2, t2, -2", "slli t5, t5, .Ldrw_data_pin"
    drw_rx_slot "slli t4, t4, .Ldrw_data_pin", "slli t1, t1, .Ldrw_data_pin"
    drw_rx_slot
    sw a4, HSLINK_TCK_CLEAR(a3)
    /* The delayed load in the write turnaround already sampled ACK[2].
     * Retire it without reading back the unused turnaround bit. */
    nop
    bexti t3, t3, HSLINK_TMS_PIN
    slli t3, t3, 31
    or a7, a7, t3
    srli a1, a7, 29
    addi t0, a1, -1
    bnez t0, .Ldrw_return_30

    drw_direction_tx t5
    /* The turnaround placed data[0] and satisfied its low-phase setup. */
    srli a0, t2, 1
    sw a4, HSLINK_TCK_SET(a3)
    andi t0, a0, 1
    neg t0, t0
    and t0, t0, a5
    nop
    nop
    .rept 31
    swd_tx_slot 6, 6, 0
    .endr
    mv t0, t4
    swd_tx_slot 6, 6, 0
    sw a4, HSLINK_TCK_CLEAR(a3)
    sw t1, HSLINK_GPIOA_TOGGLE(a3)
    .rept 4
    nop
    .endr
    drw_idle_high
.Ldrw_complete_30:
    sw a4, HSLINK_TCK_CLEAR(a3)
    bnez s2, .Ldrw_next_30
    j .Ldrw_return_30
    .size hslink_swd_write_words_30, . - hslink_swd_write_words_30

    .option pop
