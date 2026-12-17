/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_CORTEX_M7_PAL_PORT_H
#define PROBEX_CORTEX_M7_PAL_PORT_H

#include <stddef.h>
#include <stdint.h>

/*
 * ARMv7E-M (Cortex-M7) inline PAL primitives modeled on MIMXRT1011.
 *
 * Placement policy:
 *   - PROBER_NONCACHEABLE_BSS(align) and PROBER_AHB_DMA target MPU Non-Cacheable
 *     OCRAM (0x20200000) with 32-byte L1 D-Cache line alignment.
 *   - PROBER_EXECUTABLE_ILM targets ITCM (0x00000000) for critical wire scans.
 *   - PROBER_DEBUG_RAMFUNC defaults to FlexSPI XIP backed by CM7 16 KiB L1
 *     I-Cache so 128 KiB total FlexRAM parts (e.g., MIMXRT1011 32K/32K/64K) keep
 *     ~60 KiB RAM headroom; define -DPROBEX_CM7_RAMFUNC_ITCM=1 on >=256 KiB ITCM
 *     devices (such as RT1060/STM32H7) to relocate all hot code into ITCM.
 */
#ifndef PROBEX_CM7_RAMFUNC_ITCM
#define PROBEX_CM7_RAMFUNC_ITCM 0
#endif

#if PROBEX_CM7_RAMFUNC_ITCM
#define PROBER_DEBUG_RAMFUNC __attribute__((section(".itcm.func")))
#define PROBER_DEBUG_RAMFUNC_WITH_ALIGNMENT(alignment) \
    __attribute__((section(".itcm.func"), aligned(alignment)))
#else
#define PROBER_DEBUG_RAMFUNC
#define PROBER_DEBUG_RAMFUNC_WITH_ALIGNMENT(alignment) __attribute__((aligned(alignment)))
#endif

#define PROBER_EXECUTABLE_ILM __attribute__((section(".itcm.func"), aligned(16)))
#define PROBER_NONCACHEABLE_BSS(alignment) \
    __attribute__((section(".noncacheable.bss"), aligned((alignment) < 32U ? 32U : (alignment))))
#define PROBER_AHB_DMA __attribute__((section(".ahb_sram.dma"), aligned(32)))

#define PROBEX_CM7_DWT_CYCCNT_ADDR 0xE0001004UL

static inline uint32_t probex_pal_irq_lock(void)
{
    uint32_t primask;
    __asm__ volatile(
        "mrs %0, primask\n\t"
        "cpsid i\n\t"
        "dsb\n\t"
        "isb"
        : "=r"(primask)
        :
        : "memory");
    return primask;
}

static inline void probex_pal_irq_unlock(uint32_t state)
{
    __asm__ volatile(
        "msr primask, %0\n\t"
        "dsb\n\t"
        "isb"
        :
        : "r"(state)
        : "memory");
}

static inline uint32_t probex_pal_cycles32_now(void)
{
    return *(const volatile uint32_t *)(uintptr_t)PROBEX_CM7_DWT_CYCCNT_ADDR;
}

uint64_t probex_cm7_dwt_cycles64_now(void);

static inline uint64_t probex_pal_cycles_now(void)
{
    return probex_cm7_dwt_cycles64_now();
}

void probex_cm7_dcache_clean(uintptr_t addr, size_t size);
void probex_cm7_dcache_invalidate(uintptr_t addr, size_t size);
void probex_cm7_dcache_clean_invalidate(uintptr_t addr, size_t size);

#endif /* PROBEX_CORTEX_M7_PAL_PORT_H */
