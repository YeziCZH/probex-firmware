// SPDX-License-Identifier: BSD-3-Clause
#ifndef PROBEX_FGPIO_SDI_H
#define PROBEX_FGPIO_SDI_H

#include <stdbool.h>
#include <stdint.h>

/* Bit zero is sent first. Standard frames send start, A6..A0, then W.
 * Bypass repeats the last access with a single long start pulse.
 * Each read slot starts short so the target can stretch it before sampling. */
static inline uint64_t fgpio_sdi_pulses(uint8_t address, bool write, bool bypass, uint32_t payload)
{
    uint64_t pulses = 0U;
    if (!bypass) {
        pulses = 1U | ((unsigned)write << 8U);
        for (unsigned bit = 0U; bit < 7U; ++bit)
            pulses |= ((address >> (6U - bit)) & 1U) << (1U + bit);
    }
    const unsigned offset = bypass ? 1U : 9U;
    if (!write)
        return pulses | ((uint64_t)UINT32_MAX << offset);
    for (unsigned bit = 0U; bit < 32U; ++bit)
        pulses |= (uint64_t)((payload >> (31U - bit)) & 1U) << (offset + bit);
    return pulses;
}

#endif
