/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_UART_CLOCK_H
#define PROBEX_HPM_UART_CLOCK_H

#include "hpm_clock_drv.h"
#include "hpm_uart_drv.h"

/* UART root clocks on the HPM5100 and HPM5300 are limited to 80 MHz. */
#define PROBEX_UART_CLOCK_MAX_HZ 80000000U
#define PROBEX_UART_CLOCK_DIV_MAX 256U

static inline hpm_stat_t probex_hpm_select_uart_clock(clock_name_t clock,
                                                     const clk_src_t *sources,
                                                     size_t source_count,
                                                     uint32_t baudrate)
{
    if (baudrate == 0U) {
        return status_uart_no_suitable_baudrate_parameter_found;
    }

    clk_src_t best_source = 0;
    uint32_t best_divider = 0U;
    uint32_t best_samples = 0U;
    uint64_t best_error = 0U;
    uint64_t best_requested = 1U;

    for (size_t i = 0; i < source_count; ++i) {
        const uint32_t source_hz = get_frequency_for_source(GET_CLOCK_SOURCE_FROM_CLK_SRC(sources[i]));
        /* Round up so even the physical (untruncated) clock fits the limit. */
        uint32_t divider = source_hz / PROBEX_UART_CLOCK_MAX_HZ;
        if (source_hz % PROBEX_UART_CLOCK_MAX_HZ != 0U) {
            ++divider;
        }
        if (divider == 0U) {
            continue;
        }
        for (; divider <= PROBEX_UART_CLOCK_DIV_MAX; ++divider) {
            const uint32_t hz = source_hz / divider;
            if ((uint64_t)hz * 100U < (uint64_t)baudrate * 8U * 97U) {
                break;
            }
            /* Match hpm_uart_drv.c's legal divisors, rounding and tolerance. */
            for (uint32_t samples = 8U; samples <= UART_SOC_OVERSAMPLE_MAX; samples += 2U) {
                const uint64_t bit_clock = (uint64_t)baudrate * samples;
                const uint32_t uart_div = (uint32_t)((hz + bit_clock / 2U) / bit_clock);
                if (uart_div == 0U || uart_div > UINT16_MAX) {
                    continue;
                }
                const uint64_t requested = bit_clock * uart_div;
                const uint64_t error = hz > requested ? hz - requested : requested - hz;
                if (error * 100U > requested * 3U) {
                    continue;
                }
                const uint64_t score = error * best_requested;
                const uint64_t best_score = best_error * requested;
                if (best_divider == 0U || score < best_score || (score == best_score && samples > best_samples)) {
                    best_source = sources[i];
                    best_divider = divider;
                    best_samples = samples;
                    best_error = error;
                    best_requested = requested;
                }
            }
        }
    }

    if (best_divider == 0U) {
        return status_uart_no_suitable_baudrate_parameter_found;
    }
    if (clock_get_source(clock) == best_source && clock_get_divider(clock) == best_divider) {
        return status_success;
    }
    hpm_stat_t status = clock_set_source_divider(clock, best_source, best_divider);
    return status == status_success ? clock_wait_source_stable(clock) : status;
}

#endif
