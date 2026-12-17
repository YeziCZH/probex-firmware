/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * HPM port implementation. The linker copies both .fast sections into ILM.
 */

    /* Independent loads hide load-use latency. a0-a5 also allow c.lw/c.sw. */
    .macro  probex_copy16 offset
    lw      a2, \offset(a1)
    lw      a3, (\offset+4)(a1)
    lw      a4, (\offset+8)(a1)
    lw      a5, (\offset+12)(a1)
    sw      a2, \offset(a0)
    sw      a3, (\offset+4)(a0)
    sw      a4, (\offset+8)(a0)
    sw      a5, (\offset+12)(a0)
    .endm

    .macro  probex_copy_shifted_word offset, previous, next
    srli    \previous, \previous, 16
    slli    a3, \next, 16
    or      \previous, \previous, a3
    sw      \previous, \offset(a0)
    .endm

    .macro  probex_fill16 offset
    sw      a1, \offset(a0)
    sw      a1, (\offset+4)(a0)
    sw      a1, (\offset+8)(a0)
    sw      a1, (\offset+12)(a0)
    .endm

    .section .fast.probex_memcpy, "ax", @progbits
    .align  2
    .globl  probex_memcpy
    .type   probex_memcpy, @function
probex_memcpy:
    addi    t6, a0, 0
    beq     a2, zero, .Lprobex_memcpy_done

    /*
     * Preserve an aligned source whenever possible.  A byte-aligned
     * destination must not be aligned first when the source is aligned:
     * doing so would turn the source into an unaligned pointer and force four
     * byte loads plus shifts for every word. Use packed word stores where
     * the destination is halfword-aligned and byte stores on odd addresses.
     */
    andi    t0, a1, 3
    bne     t0, zero, .Lprobex_memcpy_align_destination
    andi    t0, a0, 3
    beq     t0, zero, .Lprobex_memcpy_destination_aligned
    srli    t0, a2, 2
    beq     t0, zero, .Lprobex_memcpy_byte_loop
    andi    t1, a0, 1
    bnez    t1, .Lprobex_memcpy_source_aligned_dest_unaligned

    /* Peel the first and last halfwords. In between, join the high
     * half of the previous source word with the low half of the next. */
    lw      t1, 0(a1)
    sh      t1, 0(a0)
    addi    a1, a1, 4
    addi    a0, a0, 2
    addi    t0, t0, -1
    andi    a2, a2, 3
    andi    a4, t0, 3
    beq     t0, a4, .Lprobex_memcpy_shifted_word_tail
    sub     a5, t0, a4
    slli    a5, a5, 2
    add     a5, a1, a5
.Lprobex_memcpy_shifted_block_loop:
    lw      t2, 0(a1)
    lw      t3, 4(a1)
    lw      t4, 8(a1)
    lw      t5, 12(a1)
    probex_copy_shifted_word 0, t1, t2
    probex_copy_shifted_word 4, t2, t3
    probex_copy_shifted_word 8, t3, t4
    probex_copy_shifted_word 12, t4, t5
    mv      t1, t5
    addi    a1, a1, 16
    addi    a0, a0, 16
    bne     a1, a5, .Lprobex_memcpy_shifted_block_loop
.Lprobex_memcpy_shifted_word_tail:
    mv      t0, a4
    beqz    t0, .Lprobex_memcpy_halfword_end
.Lprobex_memcpy_shifted_word_loop:
    lw      t2, 0(a1)
    probex_copy_shifted_word 0, t1, t2
    mv      t1, t2
    addi    a1, a1, 4
    addi    a0, a0, 4
    addi    t0, t0, -1
    bnez    t0, .Lprobex_memcpy_shifted_word_loop
.Lprobex_memcpy_halfword_end:
    srli    t1, t1, 16
    sh      t1, 0(a0)
    addi    a0, a0, 2
    j       .Lprobex_memcpy_byte_loop

.Lprobex_memcpy_source_aligned_dest_unaligned:
    lw      t1, 0(a1)
    sb      t1, 0(a0)
    srli    t2, t1, 8
    sb      t2, 1(a0)
    srli    t2, t1, 16
    sb      t2, 2(a0)
    srli    t2, t1, 24
    sb      t2, 3(a0)
    addi    a0, a0, 4
    addi    a1, a1, 4
    addi    a2, a2, -4
    addi    t0, t0, -1
    bne     t0, zero, .Lprobex_memcpy_source_aligned_dest_unaligned
    j       .Lprobex_memcpy_byte_loop

.Lprobex_memcpy_align_destination:
    andi    t0, a0, 3
    beq     t0, zero, .Lprobex_memcpy_destination_aligned
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    bne     a2, zero, .Lprobex_memcpy_align_destination
    j       .Lprobex_memcpy_done

.Lprobex_memcpy_destination_aligned:
    andi    t0, a1, 3
    bne     t0, zero, .Lprobex_memcpy_unaligned_source
    andi    t0, a2, 63
    sub     t1, a2, t0
    add     t1, a1, t1
    beq     a1, t1, .Lprobex_memcpy_short_blocks

.Lprobex_memcpy_block_loop:
    probex_copy16 0
    probex_copy16 16
    probex_copy16 32
    probex_copy16 48
    addi    a0, a0, 64
    addi    a1, a1, 64
    bne     a1, t1, .Lprobex_memcpy_block_loop

.Lprobex_memcpy_short_blocks:
    andi    t1, t0, 48
    beqz    t1, .Lprobex_memcpy_word_tail
    add     t1, a1, t1
.Lprobex_memcpy_short_loop:
    probex_copy16 0
    addi    a0, a0, 16
    addi    a1, a1, 16
    bne     a1, t1, .Lprobex_memcpy_short_loop

.Lprobex_memcpy_word_tail:
    andi    a2, t0, 15
    srli    t0, a2, 2
    andi    a2, a2, 3
    beq     t0, zero, .Lprobex_memcpy_byte_loop
.Lprobex_memcpy_word_loop:
    lw      t1, 0(a1)
    sw      t1, 0(a0)
    addi    a0, a0, 4
    addi    a1, a1, 4
    addi    t0, t0, -1
    bne     t0, zero, .Lprobex_memcpy_word_loop
    j       .Lprobex_memcpy_byte_loop

.Lprobex_memcpy_unaligned_source:
    srli    t0, a2, 2
    beq     t0, zero, .Lprobex_memcpy_byte_loop
.Lprobex_memcpy_unaligned_word_loop:
    lbu     t1, 0(a1)
    lbu     t2, 1(a1)
    lbu     t3, 2(a1)
    lbu     t4, 3(a1)
    slli    t2, t2, 8
    slli    t3, t3, 16
    slli    t4, t4, 24
    or      t1, t1, t2
    or      t1, t1, t3
    or      t1, t1, t4
    sw      t1, 0(a0)
    addi    a0, a0, 4
    addi    a1, a1, 4
    addi    a2, a2, -4
    addi    t0, t0, -1
    bne     t0, zero, .Lprobex_memcpy_unaligned_word_loop

.Lprobex_memcpy_byte_loop:
    beq     a2, zero, .Lprobex_memcpy_done
    lbu     t1, 0(a1)
    sb      t1, 0(a0)
    addi    a0, a0, 1
    addi    a1, a1, 1
    addi    a2, a2, -1
    j       .Lprobex_memcpy_byte_loop

.Lprobex_memcpy_done:
    addi    a0, t6, 0
    ret
    .size   probex_memcpy, .-probex_memcpy

    .section .fast.probex_memset, "ax", @progbits
    .align  2
    .globl  probex_memset
    .type   probex_memset, @function
probex_memset:
    addi    t6, a0, 0
    beq     a2, zero, .Lprobex_memset_done
    beq     a1, zero, .Lprobex_memset_align_destination
    andi    t0, a1, 0xff
    slli    t1, t0, 8
    or      t0, t0, t1
    slli    t1, t0, 16
    or      a1, t0, t1

.Lprobex_memset_align_destination:
    andi    t1, a0, 3
    beq     t1, zero, .Lprobex_memset_destination_aligned
    sb      a1, 0(a0)
    addi    a0, a0, 1
    addi    a2, a2, -1
    bne     a2, zero, .Lprobex_memset_align_destination
    j       .Lprobex_memset_done

.Lprobex_memset_destination_aligned:
    andi    t0, a2, 63
    sub     t1, a2, t0
    add     t1, a0, t1
    beq     a0, t1, .Lprobex_memset_short_blocks

.Lprobex_memset_block_loop:
    probex_fill16 0
    probex_fill16 16
    probex_fill16 32
    probex_fill16 48
    addi    a0, a0, 64
    bne     a0, t1, .Lprobex_memset_block_loop

.Lprobex_memset_short_blocks:
    andi    t1, t0, 48
    beqz    t1, .Lprobex_memset_word_tail
    add     t1, a0, t1
.Lprobex_memset_short_loop:
    probex_fill16 0
    addi    a0, a0, 16
    bne     a0, t1, .Lprobex_memset_short_loop

.Lprobex_memset_word_tail:
    andi    a2, t0, 15
    srli    t1, a2, 2
    andi    a2, a2, 3
    beq     t1, zero, .Lprobex_memset_byte_tail
.Lprobex_memset_word_loop:
    sw      a1, 0(a0)
    addi    a0, a0, 4
    addi    t1, t1, -1
    bne     t1, zero, .Lprobex_memset_word_loop

.Lprobex_memset_byte_tail:
    beq     a2, zero, .Lprobex_memset_done
    sb      a1, 0(a0)
    addi    a0, a0, 1
    addi    a2, a2, -1
    j       .Lprobex_memset_byte_tail

.Lprobex_memset_done:
    addi    a0, t6, 0
    ret
    .size   probex_memset, .-probex_memset

    .section .note.GNU-stack, "", @progbits
