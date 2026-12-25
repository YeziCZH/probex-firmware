/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_AG32_PAL_PORT_H
#define PROBEX_AG32_PAL_PORT_H

#include <stdint.h>

#ifndef PROBEX_AG32_HOST_TEST
/* Keep 16 KiB ITIM dedicated to `ag32_dbg_gpio.c`/`ag32_dbg_fpga.c` tight wire loops;
 * hot streaming loops are selectively placed in `.text.sram` via `ag32_flash.ld`. */
#define PROBER_DEBUG_RAMFUNC
#define PROBER_EXECUTABLE_ILM
#define PROBEX_DAP_BATCH_RAMFUNC  __attribute__((noinline))
#endif

#ifndef PROBEX_AG32_HOST_TEST
static inline uint32_t probex_pal_irq_lock(void)
{
    uint32_t mstatus;
    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) :: "memory");
    return mstatus & 8U;
}

static inline void probex_pal_irq_unlock(uint32_t state)
{
    if (state != 0U) {
        __asm__ volatile("csrsi mstatus, 8" ::: "memory");
    }
}

static inline uint32_t probex_pal_cycles32_now(void)
{
    uint32_t lo;
    __asm__ volatile("csrr %0, mcycle" : "=r"(lo));
    return lo;
}

static inline uint64_t probex_pal_cycles_now(void)
{
    uint32_t hi1;
    uint32_t lo;
    uint32_t hi2;
    do {
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi1));
        __asm__ volatile("csrr %0, mcycle"  : "=r"(lo));
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi2));
    } while (hi1 != hi2);
    return ((uint64_t)hi1 << 32) | (uint64_t)lo;
}
#else
static inline uint32_t probex_pal_irq_lock(void) { return 0U; }
static inline void probex_pal_irq_unlock(uint32_t state) { (void)state; }
static inline uint32_t probex_pal_cycles32_now(void) { return 0U; }
static inline uint64_t probex_pal_cycles_now(void) { return 0U; }
#endif

#endif /* PROBEX_AG32_PAL_PORT_H */
