/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_ISR_CONTEXT_H
#define PROBEX_HPM_ISR_CONTEXT_H

#include "hpm_interrupt.h"

#ifndef PROBEX_ISR_SAVE_CACHE_CTL_CONTEXT
#define PROBEX_ISR_SAVE_CACHE_CTL_CONTEXT 0
#endif

/*
 * Project-owned vector wrapper for machine-mode ISRs.
 *
 * The interrupted context may hold any caller-saved register live. Save the
 * complete RISC-V ILP32 caller-saved set before calling a normal C ISR body.
 * The body remains ABI-compatible and preserves any callee-saved register it
 * uses. CSR values are spilled instead of occupying s registers.
 *
 * Frame layout:
 *   0..60  ra, t0-t2, a0-a7, t3-t6
 *   64     mepc
 *   68     mstatus
 *   72     mcctlbeginaddr (optional)
 *   76     mcctldata      (optional)
 */
#if (!defined(USE_NONVECTOR_MODE) || (USE_NONVECTOR_MODE == 0)) && \
    (!defined(CONFIG_FREERTOS) || !CONFIG_FREERTOS) && \
    (!defined(DISABLE_IRQ_PREEMPTIVE) || (DISABLE_IRQ_PREEMPTIVE == 0)) && \
    !defined(__riscv_flen) && !defined(__riscv_dsp)
#if PROBEX_ISR_SAVE_CACHE_CTL_CONTEXT
#define PROBEX_ISR_CACHE_CTL_SAVE_ASM \
        "csrr t0, mcctlbeginaddr\n\t" \
        "sw t0, 72(sp)\n\t" \
        "csrr t0, mcctldata\n\t" \
        "sw t0, 76(sp)\n\t"
#define PROBEX_ISR_CACHE_CTL_RESTORE_ASM \
        "lw t0, 76(sp)\n\t" \
        "csrw mcctldata, t0\n\t" \
        "lw t0, 72(sp)\n\t" \
        "csrw mcctlbeginaddr, t0\n\t"
#else
#define PROBEX_ISR_CACHE_CTL_SAVE_ASM
#define PROBEX_ISR_CACHE_CTL_RESTORE_ASM
#endif
#ifdef PROBEX_CDC_COPY_AUDIT
#define PROBEX_ISR_COPY_AUDIT_ENTER_ASM "call probex_cdc_copy_audit_irq_enter\n\t"
#define PROBEX_ISR_COPY_AUDIT_LEAVE_ASM "call probex_cdc_copy_audit_irq_leave\n\t"
#else
#define PROBEX_ISR_COPY_AUDIT_ENTER_ASM
#define PROBEX_ISR_COPY_AUDIT_LEAVE_ASM
#endif
#define PROBEX_DECLARE_ISR_M(irq_num, isr) \
void isr(void) __attribute__((section(".isr_vector"))); \
HPM_EXTERN_C void ISR_NAME_M(irq_num)(void) __attribute__((section(".isr_vector"), naked, aligned(4))); \
void ISR_NAME_M(irq_num)(void) __attribute__((section(".isr_vector"), naked, aligned(4))); \
void ISR_NAME_M(irq_num)(void) \
{ \
    __asm__ volatile( \
        "addi sp, sp, -80\n\t" \
        "sw ra,  0(sp)\n\t" \
        "sw t0,  4(sp)\n\t" \
        "sw t1,  8(sp)\n\t" \
        "sw t2, 12(sp)\n\t" \
        "sw a0, 16(sp)\n\t" \
        "sw a1, 20(sp)\n\t" \
        "sw a2, 24(sp)\n\t" \
        "sw a3, 28(sp)\n\t" \
        "sw a4, 32(sp)\n\t" \
        "sw a5, 36(sp)\n\t" \
        "sw a6, 40(sp)\n\t" \
        "sw a7, 44(sp)\n\t" \
        "sw t3, 48(sp)\n\t" \
        "sw t4, 52(sp)\n\t" \
        "sw t5, 56(sp)\n\t" \
        "sw t6, 60(sp)\n\t" \
        "csrr t0, mepc\n\t" \
        "sw t0, 64(sp)\n\t" \
        "csrr t0, mstatus\n\t" \
        "sw t0, 68(sp)\n\t" \
        PROBEX_ISR_CACHE_CTL_SAVE_ASM \
        PROBEX_ISR_COPY_AUDIT_ENTER_ASM \
        "fence iorw, iorw\n\t" \
        "csrsi mstatus, 8\n\t" \
        "jal ra, %0\n\t" \
        "csrci mstatus, 8\n\t" \
        "li a4, 0xe4200004\n\t" \
        "li a3, %1\n\t" \
        "sw a3, 0(a4)\n\t" \
        PROBEX_ISR_COPY_AUDIT_LEAVE_ASM \
        PROBEX_ISR_CACHE_CTL_RESTORE_ASM \
        "lw t0, 68(sp)\n\t" \
        "csrw mstatus, t0\n\t" \
        "lw t0, 64(sp)\n\t" \
        "csrw mepc, t0\n\t" \
        "lw ra,  0(sp)\n\t" \
        "lw t0,  4(sp)\n\t" \
        "lw t1,  8(sp)\n\t" \
        "lw t2, 12(sp)\n\t" \
        "lw a0, 16(sp)\n\t" \
        "lw a1, 20(sp)\n\t" \
        "lw a2, 24(sp)\n\t" \
        "lw a3, 28(sp)\n\t" \
        "lw a4, 32(sp)\n\t" \
        "lw a5, 36(sp)\n\t" \
        "lw a6, 40(sp)\n\t" \
        "lw a7, 44(sp)\n\t" \
        "lw t3, 48(sp)\n\t" \
        "lw t4, 52(sp)\n\t" \
        "lw t5, 56(sp)\n\t" \
        "lw t6, 60(sp)\n\t" \
        "addi sp, sp, 80\n\t" \
        "fence io, io\n\t" \
        "mret\n\t" \
        : : "i"(isr), "i"(irq_num) : "memory"); \
}
#else
#ifdef PROBEX_CDC_COPY_AUDIT
#error "CDC copy audit requires the project ISR wrapper"
#endif
#define PROBEX_DECLARE_ISR_M(irq_num, isr) SDK_DECLARE_EXT_ISR_M(irq_num, isr)
#endif

#endif /* PROBEX_HPM_ISR_CONTEXT_H */
