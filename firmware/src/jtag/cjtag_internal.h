/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_CJTAG_INTERNAL_H
#define PROBEX_CJTAG_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if __has_include("board_pins.h")
#include "board_pins.h"
#else
#include "board_pins_evk.h"
#endif

#define CJTAG_TCKC_MASK (1UL << PROBER_BOARD_CJTAG_TCKC_PIN)
#define CJTAG_TMSC_MASK (1UL << PROBER_BOARD_CJTAG_TMSC_PIN)
#define PROBER_CJTAG_SAME_PORT_PA06_PA07 \
    ((PROBER_BOARD_CJTAG_TCKC_PORT == PROBER_BOARD_CJTAG_TMSC_PORT) && \
     (PROBER_BOARD_CJTAG_TCKC_PIN == 6U) && \
     (PROBER_BOARD_CJTAG_TMSC_PIN == 7U))

bool cjtag_internal_raw_active(void);
bool cjtag_raw_execute(const uint8_t *tx, uint8_t *rx, size_t count,
                       uint32_t clock_hz, uint32_t period_cycles);

#endif
