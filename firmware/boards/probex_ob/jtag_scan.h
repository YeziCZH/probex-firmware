/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBER_OB_JTAG_SCAN_H
#define PROBER_OB_JTAG_SCAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_hal.h"

extern const probex_paced_stream_t probex_ob_paced_stream;

void probex_ob_scan_set_active(bool active);
bool probex_ob_jtag_rate_supported(uint32_t hz);
bool probex_ob_jtag_repeat(bool tms, bool tdi, size_t count);
bool probex_ob_jtag_dmi_full(const uint8_t request[6], uint8_t response[6], uint32_t idle);
bool probex_ob_jtag_bind_dmi(jtag_dmi_stream_backend_t *backend);

#endif
