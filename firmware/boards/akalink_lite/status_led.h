// SPDX-License-Identifier: BSD-3-Clause
#ifndef PROBEX_AKALINK_STATUS_LED_H
#define PROBEX_AKALINK_STATUS_LED_H

#include "vtref.h"

typedef struct {
    uint32_t start_ms;
    bool pulse;
    bool blue;
    bool yellow;
} akalink_leds_t;

static inline probex_status_led_state_t akalink_led_state(bool configured, bool adc_ready,
                                                         const akalink_vtref_t *ref)
{
    if (!configured) {
        return PROBEX_STATUS_LED_OFF;
    }
    if (ref->status.matched) {
        return PROBEX_STATUS_LED_READY;
    }
    /* A disconnected divider reads near zero. Only flag sustained bad samples. */
    if (!adc_ready || (ref->bad >= AKALINK_LOSS_SAMPLES &&
                       (!ref->status.valid || ref->status.vref_mv >= 500U))) {
        return PROBEX_STATUS_LED_ERROR;
    }
    return PROBEX_STATUS_LED_WAIT_TARGET;
}

static inline void akalink_led_update(akalink_leds_t *leds, probex_status_led_state_t state,
                                      uint32_t now_ms, bool activity)
{
    const bool ready = state == PROBEX_STATUS_LED_READY;
    leds->blue = ready || (state == PROBEX_STATUS_LED_WAIT_TARGET && now_ms % 1000U < 500U);
    /* Keep a dark interval even when every poll sees a new scan. */
    if (!ready || now_ms - leds->start_ms >= 160U) {
        leds->pulse = false;
    }
    if (ready && activity && !leds->pulse) {
        leds->start_ms = now_ms;
        leds->pulse = true;
    }
    leds->yellow = state == PROBEX_STATUS_LED_ERROR ||
                   (leds->pulse && now_ms - leds->start_ms < 80U);
}

#endif
