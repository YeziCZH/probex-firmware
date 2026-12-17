/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_FGPIO_TIMING_H
#define PROBEX_FGPIO_TIMING_H

#define FGPIO_IRQ_SLICE_US 40U

static inline unsigned fgpio_slice_cycles(unsigned cpu_hz)
{
    return (cpu_hz / 1000000U) * FGPIO_IRQ_SLICE_US;
}

static inline unsigned fgpio_slice_clocks(unsigned cpu_hz, unsigned half)
{
    const unsigned budget = fgpio_slice_cycles(cpu_hz);
    if (half == 0U || half >= budget) {
        return 1U;
    }
    /* Leave half a period for entry or direction turnaround. */
    const unsigned clocks = (budget - half) / (2U * half);
    return clocks != 0U ? clocks : 1U;
}

#endif
