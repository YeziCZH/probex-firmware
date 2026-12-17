// SPDX-License-Identifier: BSD-3-Clause
#ifndef PROBEX_AKALINK_VTREF_H
#define PROBEX_AKALINK_VTREF_H

#include "board_hal.h"

#define AKALINK_VTREF_MIN_MV 1700U
#define AKALINK_VTREF_MAX_MV 5000U
#define AKALINK_LOSS_SAMPLES 3U

typedef struct {
    probex_board_voltage_status_t status;
    unsigned good;
    unsigned bad;
} akalink_vtref_t;

/* Report only the transition to lost. Missing conversions interrupt recovery
 * and count toward loss just like measured excursions outside the range. */
static inline bool akalink_vtref_update(akalink_vtref_t *state, bool sampled, uint16_t mv)
{
    probex_board_voltage_status_t *v = &state->status;
    const bool was_matched = v->matched;
    if (sampled) {
        v->valid = true;
        v->vref_mv = mv;
    }
    if (sampled && mv >= AKALINK_VTREF_MIN_MV && mv <= AKALINK_VTREF_MAX_MV) {
        state->bad = 0U;
        if (!v->matched && ++state->good >= 2U) {
            v->matched = true;
        }
    } else {
        state->good = 0U;
        if (state->bad < AKALINK_LOSS_SAMPLES) {
            ++state->bad;
        }
        if (state->bad == AKALINK_LOSS_SAMPLES) {
            v->matched = false;
            if (!sampled) {
                v->valid = false;
                v->vref_mv = 0U;
            }
        }
    }
    /* The translator B rail is VTref, not an independently measured supply. */
    v->io_mv = v->valid ? v->vref_mv : 0U;
    v->port_enabled = v->matched;
    return was_matched && !v->matched;
}
#endif
