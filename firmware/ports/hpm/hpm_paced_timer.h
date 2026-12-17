/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef HPM_PACED_TIMER_H
#define HPM_PACED_TIMER_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    HPM_PACED_TIMER_0,
    HPM_PACED_TIMER_1,
} hpm_paced_timer_id_t;

typedef void (*hpm_paced_tick_fn_t)(void *ctx);

/** Set the period of an idle timer.
 * @param[in] timer Board-selected controller, channel zero.
 * @param[in] period_us Period in microseconds.
 * @param[out] period_ticks Hardware reload value.
 * @return True if the timer can represent the period exactly.
 */
bool hpm_paced_timer_prepare(hpm_paced_timer_id_t timer, uint32_t period_us, uint32_t *period_ticks);
/** Start a prepared timer with its first release one full period later.
 * @param[in] timer Prepared controller.
 * @param[in] cb Callback invoked after acknowledging each tick.
 * @param[in] ctx Callback state.
 */
void hpm_paced_timer_start(hpm_paced_timer_id_t timer, hpm_paced_tick_fn_t cb, void *ctx);
/** Stop the timer and retire its callback.
 * @param[in] timer Timer to stop.
 */
void hpm_paced_timer_stop(hpm_paced_timer_id_t timer);
bool hpm_paced_timer_is_running(hpm_paced_timer_id_t timer);

#endif
