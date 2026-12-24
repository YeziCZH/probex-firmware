// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "hardware/pio.h"
#include "probex_usb.h"
#include <string.h>

enum { MODE = 3, CLK = 4, SM = 0 };
// SWD uses the early threshold only, ARM JTAG the late one only.
enum { SAMPLE_EARLY_MAX_HZ = 6000000U, SAMPLE_LATE_MIN_HZ = 25000000U };
void pico2_cjtag_disconnect(void);
void pico2_wch_disconnect(void);

/* Pipeline complete groups without waiting for a round trip per FIFO word.
 * Limit outstanding responses to four so that RX can never block TX. */
static inline __attribute__((always_inline)) bool scan_fifo(PIO pio, const uint8_t *cycles,
    uint32_t fill, uint32_t invert, uint8_t *tdo, size_t bits, bool (*running)(void))
{
    while (bits) {
        unsigned n = bits > 65536 ? 65536 : bits;
        unsigned groups = (n + 15) / 16;
        pio_sm_put_blocking(pio, SM, ((n - 1) << 16) | (n & 15));
        /* Prime four groups, then replenish TX as soon as RX has space.
         * Only the last group can require a short copy or a partial push. */
        for (unsigned sent = 0; sent < groups; ++sent) {
            if (cycles) {
                unsigned left = n - sent * 16;
                if (left >= 16) {
                    memcpy(&fill, cycles, 4);
                    cycles += 4;
                } else {
                    memcpy(&fill, cycles, (left + 3) / 4);
                }
            }
            pio_sm_put_blocking(pio, SM, fill ^ invert);
            if (sent < 3) continue;
            uint32_t result = pio_sm_get_blocking(pio, SM);
            if (tdo) {
                *tdo++ = (uint8_t)(result >> 16);
                *tdo++ = (uint8_t)(result >> 24);
            }
            /* A USB reset disconnects the pads immediately in the ISR. */
            if (!running() || ((sent & 15) == 15 && probex_usb_protocol_reset_pending())) {
                pio_sm_set_enabled(pio, SM, false);
                return false;
            }
        }
        for (unsigned left = groups < 3 ? groups : 3; left; --left) {
            unsigned width = left == 1 && (n & 15) ? (n & 15) : 16;
            uint32_t result = pio_sm_get_blocking(pio, SM) >> (32 - width);
            if (tdo) {
                *tdo++ = (uint8_t)result;
                if (width > 8) *tdo++ = (uint8_t)(result >> 8);
            }
        }
        if (!running() || probex_usb_protocol_reset_pending()) return false;
        bits -= n;
    }
    return true;
}
