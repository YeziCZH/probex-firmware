// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "scan_fifo.h"
#include "debug_transport_stream.h"

// Spread sixteen TDI bits into the even positions of a PIO FIFO word.
static inline uint32_t spread(uint16_t value)
{
    uint32_t x = value;
    x = (x | (x << 8)) & 0x00ff00ffu;
    x = (x | (x << 4)) & 0x0f0f0f0fu;
    x = (x | (x << 2)) & 0x33333333u;
    return (x | (x << 1)) & 0x55555555u;
}

/* Idle -> Shift-DR, exit on the last payload bit, Update-DR -> Idle.
 * All data and TMS edges fit in three words. Clock up to one more
 * word of zeros inline for targets requiring additional idle. */
static inline __attribute__((always_inline)) uint64_t fifo_dr(PIO pio,
    unsigned width, uint64_t request, unsigned clocks)
{
    uint64_t mask = (1ULL << width) - 1;
    uint64_t bits = (request & mask) << 3;
    uint32_t exit_tms = 0xau << (2 * (width + 2 - 32));
    pio_sm_put(pio, SM, ((clocks - 1) << 16) | (clocks & 15));
    pio_sm_put(pio, SM, spread(bits) | 2u);
    pio_sm_put(pio, SM, spread(bits >> 16));
    pio_sm_put(pio, SM, spread(bits >> 32) | exit_tms);
    if (clocks > 48) pio_sm_put_blocking(pio, SM, 0);
    uint32_t lo = pio_sm_get_blocking(pio, SM) >> 16;
    lo |= pio_sm_get_blocking(pio, SM) & 0xffff0000u;
    uint32_t hi = pio_sm_get_blocking(pio, SM) >> (64 - MIN(clocks, 48u));
    if (clocks > 48) (void)pio_sm_get_blocking(pio, SM);
    return (((uint64_t)hi << 29) | (lo >> 3)) & mask;
}

/* The DTM primes the pipeline and drains the final response. Each scan
 * confirms the preceding request. Never post another scan after BUSY. */
static inline __attribute__((always_inline)) uint64_t fifo_dmi_burst(
    bool (*scan)(uint64_t, uint32_t, uint64_t *),
    const uint8_t *write, uint8_t *read, size_t count,
    uint32_t high, uint32_t idle, const debug_transport_dmi_stream_t *stream,
    const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
    const uint64_t base = ((uint64_t)high << 32) | (write ? 2u : 1u);
    for (size_t i = 0; i < count; ++i) {
        uint64_t request = base, response;
        if (write) request |= (uint64_t)probex_load_le32(write + 4*i) << 2;
        if (!debug_transport_dmi_stream_bound_guard_fast_inline(stream) ||
            (abort_generation && atomic_load(abort_generation) != epoch) ||
            !scan(request, idle, &response))
            return (4ULL << 32) | i;
        if (response & 3u) return ((response & 3u) << 32) | i;
        if (read) probex_store_le32(read + 4*i, (uint32_t)(response >> 2));
    }
    return count;
}
