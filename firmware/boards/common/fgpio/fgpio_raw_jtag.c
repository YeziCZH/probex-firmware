/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

/* Four packed symbols index four GPIO toggle bytes. */
#define RAW_TOGGLE(symbol) ((((symbol) & 1U) << PROBER_JTAG_TDI_PIN) | (((symbol) & 2U) << (PROBER_JTAG_TMS_PIN - 1U)))
#define RAW_TOGGLE_PAIR(n) (RAW_TOGGLE((n) & 3U) | (RAW_TOGGLE((n) >> 2U) << 8U))
#define RAW_TOGGLE_ROW(h) \
    (h) | RAW_TOGGLE_PAIR(0), (h) | RAW_TOGGLE_PAIR(1), (h) | RAW_TOGGLE_PAIR(2), (h) | RAW_TOGGLE_PAIR(3), \
    (h) | RAW_TOGGLE_PAIR(4), (h) | RAW_TOGGLE_PAIR(5), (h) | RAW_TOGGLE_PAIR(6), (h) | RAW_TOGGLE_PAIR(7), \
    (h) | RAW_TOGGLE_PAIR(8), (h) | RAW_TOGGLE_PAIR(9), (h) | RAW_TOGGLE_PAIR(10), (h) | RAW_TOGGLE_PAIR(11), \
    (h) | RAW_TOGGLE_PAIR(12), (h) | RAW_TOGGLE_PAIR(13), (h) | RAW_TOGGLE_PAIR(14), (h) | RAW_TOGGLE_PAIR(15)
static const uint32_t s_raw_jtag_toggles[256] = {
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(0) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(1) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(2) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(3) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(4) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(5) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(6) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(7) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(8) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(9) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(10) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(11) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(12) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(13) << 16U),
    RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(14) << 16U), RAW_TOGGLE_ROW(RAW_TOGGLE_PAIR(15) << 16U),
};
#undef RAW_TOGGLE_ROW
#undef RAW_TOGGLE_PAIR

_Static_assert(PROBER_JTAG_TDO_PIN == 4U, "Raw JTAG capture inserts bits relative to PA04");

#define RAW_CLOCK(mhz, half, odd) \
    void fgpio_raw_jtag_shift_##half(const uint8_t *tx, uint8_t *rx, unsigned bytes, \
                                     unsigned carry, unsigned masks, const uint32_t *table);
LITE_RAW_JTAG_CLOCKS(RAW_CLOCK)
#undef RAW_CLOCK

/* The pipelined loop prefetches into the next byte. Finish the last
 * fragment with the existing short scan and its calibrated sampling slot. */
static PROBER_DEBUG_RAMFUNC void fgpio_raw_jtag_finish(const uint8_t *tx, uint8_t *rx, unsigned count,
                                                       unsigned previous)
{
    uint8_t masks[8];
    uint32_t samples[9];
    for (unsigned i = 0U; i < count; ++i) {
        const unsigned next = (tx[i / 4U] >> (2U * (i % 4U))) & 3U;
        masks[i] = RAW_TOGGLE(previous ^ next);
        previous = next;
    }
    fgpio_jtag_clock(masks, samples, count);
    unsigned packed = 0U;
    for (unsigned i = 0U; i < count; ++i)
        packed |= (unsigned)!!(samples[i + 1U] & FGPIO_JTAG_TDO) << i;
    rx[0] = (uint8_t)packed;
}
#undef RAW_TOGGLE

PROBER_DEBUG_RAMFUNC
bool fgpio_raw_jtag_shift(const uint8_t *tx, uint8_t *rx, size_t count, unsigned half)
{
    void (*fast)(const uint8_t *, uint8_t *, unsigned, unsigned, unsigned, const uint32_t *) = NULL;
    switch (half) {
#define RAW_JTAG_SELECT(mhz, half, odd) case half: fast = fgpio_raw_jtag_shift_##half; break;
    LITE_RAW_JTAG_CLOCKS(RAW_JTAG_SELECT)
#undef RAW_JTAG_SELECT
    default: break;
    }

    if (!fast) {
        probex_memset(rx, 0, (count + 7U) / 8U);
        return fgpio_jtag_execute(tx, rx, count, fgpio_debug_idle);
    }
    const unsigned limit = MIN(512U, MAX(8U, fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, half) & ~7U));
    unsigned previous = 3U;
    while (count != 0U) {
        /* The fast loop prefetches one byte beyond its current eight clocks.
         * Reserve a final fragment to prevent a read past the input buffer. */
        const unsigned chunk = MIN(count, limit);
        const unsigned bytes = MIN((count - 1U) / 8U, chunk / 8U);
        const unsigned clocks = bytes ? bytes * 8U : chunk;
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != fgpio_debug_idle || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        if (bytes) {
            const unsigned input = tx[0];
            const unsigned masks = s_raw_jtag_toggles[(uint8_t)(input ^ ((input << 2U) | previous))];
            fast(tx, rx, bytes, input >> 6U, masks, s_raw_jtag_toggles);
            previous = tx[2U * bytes - 1U] >> 6U;
        } else {
            fgpio_raw_jtag_finish(tx, rx, clocks, previous);
        }
        if (clocks == count) {
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        }
        fgpio_irq_restore(irq);
        tx += (clocks + 3U) / 4U;
        rx += (clocks + 7U) / 8U;
        count -= clocks;
        if (count != 0U) {
            probex_watchdog_progress();
        }
    }
    return true;
}
