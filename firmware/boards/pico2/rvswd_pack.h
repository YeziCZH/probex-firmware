// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <stdbool.h>
#include <stdint.h>

// Each slot is a (level, output enable) pair, consumed LSB first.
// SM0 takes the first pair at bit 11, then the narrow flag at bit 13.
static inline uint32_t rv_first(uint32_t pairs)
{
    return ((pairs & 3u) << 11) | ((pairs & ~3u) << 12);
}

typedef struct {
    uint32_t header[256];
    uint16_t byte[256];
    uint32_t turn, status, narrow;
} rv_encoder_t;

static inline void rv_prepare(rv_encoder_t *enc, unsigned hz, bool narrow)
{
    // Each hold iteration lasts 6/4 or 8/5 bit periods.
    // Round up to preserve the 300 ns turnaround and 1.5 us status waits.
    enc->turn = ((hz - 1) / 5000000) << 6;
    enc->narrow = narrow << 13;
    enc->status = 3u | (((hz - 1) / 1000000) << 6) | enc->narrow;
    for (unsigned b = 0; b < 256; ++b) {
        unsigned pairs = 0;
        for (unsigned i = 0; i < 8; ++i)
            pairs = (pairs << 2) | 2u | ((b >> i) & 1u);
        enc->byte[b] = pairs;
        enc->header[b] = 9u | rv_first(pairs | ((2u | __builtin_parity(b)) << 16));
    }
}

// Keep the output latch at its last level when releasing SWIO.
static inline uint32_t rv_release(unsigned high)
{
    return high ? rv_first(0x15u) : 0;
}

static inline uint32_t rv_turnaround(const rv_encoder_t *enc, uint32_t first)
{
    // Bit 28 carries the header parity, the last level before release.
    return 3u | enc->turn | rv_release((first >> 28) & 1u);
}

static inline uint32_t rv_prefix(const rv_encoder_t *enc, bool write, bool early)
{
    // Drive 0, then either drive 1 or release one clock early.
    return 2u | enc->turn | rv_first(write || !early ? 14u : 2u);
}

static inline void rv_body(const rv_encoder_t *enc, bool write, uint32_t data, bool early,
                           uint32_t body[6])
{
    unsigned last;
    if (write) {
        uint32_t lo = enc->byte[data >> 24] | ((uint32_t)enc->byte[(data >> 16) & 255] << 16);
        uint32_t hi = enc->byte[(data >> 8) & 255] | ((uint32_t)enc->byte[data & 255] << 16);
        last = __builtin_parity(data);
        body[0] = 33u | enc->turn | rv_first(lo);
        body[1] = (lo >> 20) | (hi << 12);
        body[2] = (hi >> 20) | ((2u | last) << 12);
    } else {
        last = !early;
        body[0] = 33u | enc->turn | enc->narrow | (last ? rv_first(0x55555u) : 0);
        body[1] = last ? 0x55555555u : 0;
        body[2] = last ? 0x1555u : 0;
    }
    body[3] = enc->status | rv_release(last);
    body[4] = 3u | rv_first(0x2fu); // high, high, low
    body[5] = 0; // STOP
}
