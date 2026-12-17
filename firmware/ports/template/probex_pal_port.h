/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_TEMPLATE_PAL_PORT_H
#define PROBEX_TEMPLATE_PAL_PORT_H

#include <stdint.h>

/*
 * Template port header for bringing ProbeX V2.0 onto a new MCU family
 * (for example ARM Cortex-M via CMSIS/DWT/PRIMASK, RP2350, ESP32-S3, etc.).
 *
 * Copy firmware/ports/template/ to firmware/ports/<mcu>/ and fill in the
 * inline critical-section, cycle-counter, and microsecond-delay primitives.
 */

#ifndef PROBER_DEBUG_RAMFUNC
#define PROBER_DEBUG_RAMFUNC
#endif

#ifndef PROBER_NONCACHEABLE_BSS
#define PROBER_NONCACHEABLE_BSS(alignment) __attribute__((aligned(alignment)))
#endif

static inline uint32_t probex_pal_irq_lock(void)
{
    /* Example (ARM Cortex-M): uint32_t p = __get_PRIMASK(); __disable_irq(); return p; */
    return 0U;
}

static inline void probex_pal_irq_unlock(uint32_t state)
{
    /* Example (ARM Cortex-M): if ((state & 1U) == 0U) __enable_irq(); */
    (void)state;
}

static inline uint32_t probex_pal_cycles32_now(void)
{
    /* Example (ARM Cortex-M DWT): return DWT->CYCCNT; */
    return 0U;
}

static inline uint64_t probex_pal_cycles_now(void)
{
    return (uint64_t)probex_pal_cycles32_now();
}

#endif /* PROBEX_TEMPLATE_PAL_PORT_H */
