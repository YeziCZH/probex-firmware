/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <limits.h>

#include "fgpio_timing.h"
#include "fgpio_sdi.h"

int main(void)
{
    const unsigned cpu_hz = 360000000U;
    const unsigned budget = fgpio_slice_cycles(cpu_hz);

    assert(fgpio_slice_clocks(cpu_hz, 45U) == 159U);
    assert(fgpio_slice_clocks(cpu_hz, 1800U) == 3U);
    assert(fgpio_slice_clocks(cpu_hz, budget - 1U) == 1U);
    assert(fgpio_slice_clocks(cpu_hz, budget) == 1U);
    assert(fgpio_slice_clocks(cpu_hz, budget + 1U) == 1U);
    assert(fgpio_slice_clocks(cpu_hz, UINT_MAX) == 1U);
    assert(fgpio_slice_clocks(cpu_hz, 0U) == 1U);
    /* CPBR read, CFGR write, and both 33-slot bypass directions. */
    assert(fgpio_sdi_pulses(0x7c, false, false, 0U) == 0x1fffffffe3fULL);
    assert(fgpio_sdi_pulses(0x7d, true, false, 0x80000001U) == 0x100000003bfULL);
    assert(fgpio_sdi_pulses(0, false, true, 0U) == 0x1fffffffeULL);
    assert(fgpio_sdi_pulses(0, true, true, 1U) == 0x100000000ULL);
    return 0;
}
