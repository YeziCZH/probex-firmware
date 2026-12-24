// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>
#include <string.h>
#include "../boards/pico2/rvswd_pack.h"

// Independent slot-by-slot encoding of the original 53-clock short frame.
static void check(const rv_encoder_t *enc, unsigned hz, bool narrow, bool early,
                  unsigned header, uint32_t value)
{
    const bool write = header & 1;
    uint32_t actual[9] = {enc->header[header], rv_turnaround(enc, enc->header[header]),
                          rv_prefix(enc, write, early)};
    rv_body(enc, write, value, early, actual + 3);

    enum { RELEASE = 2 };
    unsigned char slots[53];
    memset(slots, RELEASE, sizeof(slots));
    for (unsigned i = 0; i < 8; ++i) slots[i] = (header >> (7 - i)) & 1;
    slots[8] = __builtin_parity(header);
    slots[12] = 0;
    if (write || !early) slots[13] = 1;
    if (write) {
        for (unsigned i = 0; i < 32; ++i) slots[i + 14] = (value >> (31 - i)) & 1;
        slots[46] = __builtin_parity(value);
    }
    slots[50] = slots[51] = 1;
    slots[52] = 0;

    const unsigned len[] = {9, 3, 2, 33, 3, 3};
    uint32_t expected[9] = {0};
    unsigned word = 0, bit = 0, level = 0;
    for (unsigned phase = 0; phase < 6; ++phase) {
        unsigned delay = phase == 4 ? (hz - 1) / 1000000 : (hz - 1) / 5000000;
        if (!phase || phase == 5) delay = 0;
        bool short_low = narrow && (phase == 4 || (phase == 3 && !write));
        expected[word] = len[phase] | (delay << 6) | (short_low << 13);
        for (unsigned i = 0; i < len[phase]; ++i, ++bit) {
            bool drive = slots[bit] != RELEASE;
            if (drive) level = slots[bit];
            unsigned pos = i ? 12 + 2*i : 11;
            expected[word + pos/32] |= (level | (drive << 1)) << (pos % 32);
        }
        word += (12 + 2*len[phase] + 31) / 32;
    }
    assert(!memcmp(expected, actual, sizeof(actual)));
}

int main(void)
{
    const unsigned rates[] = {100000, 600000, 1000000, 5000000, 12000000, 30000000};
    rv_encoder_t enc;
    uint32_t data = 2350;
    for (unsigned r = 0; r < sizeof(rates)/sizeof(*rates); ++r) {
        for (unsigned narrow = 0; narrow < 2; ++narrow) {
            rv_prepare(&enc, rates[r], narrow);
            for (unsigned h = 0; h < 256; ++h) {
                for (unsigned early = 0; early < 2; ++early) {
                    for (unsigned i = 0; i < 64; ++i) {
                        data = data * 1664525u + 1013904223u;
                        check(&enc, rates[r], narrow, early, h, i < 32 ? 1u << i : data);
                    }
                }
            }
        }
    }
}
