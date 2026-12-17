/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_PAL_PORT_H
#define PROBEX_HPM_PAL_PORT_H

#include <stdbool.h>
#include <stdint.h>

/* Keep HPM placement sections and inline CSR primitives self-contained so
 * probex_layout.h / probex_pal.h never drag hpm_csr_regs.h macros (CSR_MISA,
 * CSR_DCSR, CSR_TSELECT, ...) into target-RISC-V debug sources. */
#if defined(PROBEX_LIMIT_DEBUG_ILM)
/* Leave infrequent setup in XIP when the scan overlay needs the space. */
#define PROBER_DEBUG_COLD_RAMFUNC
#endif

#ifdef PROBEX_LIMIT_DEBUG_ILM
/* Preserve --gc-sections for hot functions even in a shared translation unit. */
#define PROBEX_FAST_SECTION_(n) __attribute__((section(".fast.fn." #n)))
#define PROBEX_FAST_SECTION(n) PROBEX_FAST_SECTION_(n)
#define PROBER_DEBUG_RAMFUNC PROBEX_FAST_SECTION(__COUNTER__)
#else
#define PROBER_DEBUG_RAMFUNC                           __attribute__((section(".fast")))
#endif
#define PROBER_DEBUG_RAMFUNC_SECTION(name)             __attribute__((section(".fast." name)))
#define PROBER_DEBUG_RAMFUNC_WITH_ALIGNMENT(alignment) __attribute__((section(".fast"), aligned(alignment)))
#define PROBER_EXECUTABLE_ILM                          __attribute__((section(".fast.jtag_sequence"), aligned(16)))
#define PROBER_NONCACHEABLE_BSS(alignment)             __attribute__((section(".noncacheable.bss"), aligned(alignment)))
#define PROBER_AHB_DMA                                 __attribute__((section(".ahb_sram.dma")))
#define PROBEX_PAL_HAS_USB_IRQ_LOCK 1
#define PROBEX_PAL_DEFERRED_USB 1

extern volatile bool g_probex_hpm_usb_link_event;
extern volatile bool g_probex_hpm_usb_irq_deferred;

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
bool probex_pal_usb_prime_ready(void);
#endif

static inline bool probex_pal_usb_link_event_pending(void)
{
    return g_probex_hpm_usb_link_event;
}

static inline bool probex_pal_usb_irq_deferred(void)
{
    return g_probex_hpm_usb_irq_deferred;
}

static inline uint32_t probex_pal_irq_lock(void)
{
    uint32_t mstatus;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) :: "memory");
    return mstatus & 8U;
}

static inline void probex_pal_irq_unlock(uint32_t state)
{
    __asm__ volatile("csrs mstatus, %0" :: "r"(state & 8U) : "memory");
}

static inline uint32_t probex_pal_cycles32_now(void)
{
    uint32_t low;
    __asm__ volatile("csrr %0, mcycle" : "=r"(low));
    return low;
}

static inline uint64_t probex_pal_cycles_now(void)
{
    uint32_t hi1;
    uint32_t lo;
    uint32_t hi2;
    do {
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi1));
        __asm__ volatile("csrr %0, mcycle" : "=r"(lo));
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi2));
    } while (hi1 != hi2);
    return ((uint64_t)hi1 << 32U) | lo;
}

#endif /* PROBEX_HPM_PAL_PORT_H */
