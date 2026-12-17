/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_common.h"
#include <board_pins.h>
#include "scan.h"
#include "wch_clocks.h"
#include "scan_overlay.h"
#include "probex_usb.h"

bool probex_board_debug_pins_acquire(uint32_t clock_hz)
{
    (void)clock_hz;
    /* Per-rate JTAG and cJTAG select their own image before pin acquisition. */
#if !PROBEX_USE_SCAN_OVERLAY
    if (!scan_overlay_select(SCAN_OVERLAY_HSLINK))
        return false;
#endif
    if (!hslink_debug_pins_acquire(true))
        return false;
    return hslink_debug_active() && !probex_usb_protocol_reset_pending();
}

bool probex_board_jtag_clock_supported(uint32_t hz)
{
    return hslink_jtag_rate_supported(hz);
}

void probex_board_jtag_get_supported_frequency_bitmap(uint32_t words[4])
{
    words[0] = HSLINK_JTAG_CLOCK_BITMAP;
    words[3] = HSLINK_JTAG_SUB_MHZ_BITMAP_WORD3;
    words[1] = 0U;
    words[2] = 0U;
}

bool probex_board_arm_jtag_rate_supported(uint32_t hz)
{
    return hslink_jtag_fgpio_rate_supported(hz);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_repeat(bool tms, bool tdi, size_t count, uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    (void)clock_hz;
    return hslink_jtag_repeat(tms, tdi, count);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_clock_sample(bool tms, bool tdi, uint32_t half_period_cycles, uint32_t clock_hz, bool *tdo)
{
    const uint8_t symbol = (tms ? 2U : 0U) | (tdi ? 1U : 0U);
    uint8_t sample;
    (void)half_period_cycles;
    if (!probex_wire_jtag_execute(&symbol, &sample, 1U, clock_hz)) {
        return false;
    }
    if (tdo != NULL) {
        *tdo = (sample & 1U) != 0U;
    }
    return true;
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bit_count,
                               uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    if ((cycles == NULL) || (tdo == NULL) || (bit_count == 0U)) {
        return false;
    }
    return probex_wire_jtag_execute(cycles, tdo, bit_count, clock_hz);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_scan_dr_41_idle(const uint8_t tdi[6], uint8_t tdo[6], uint32_t additional_idle_cycles,
                                     uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    (void)clock_hz;
    return hslink_jtag_dmi_full(tdi, tdo, additional_idle_cycles);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_bind_dmi_stream_backend(uint32_t clock_hz, jtag_dmi_stream_backend_t *backend)
{
    (void)clock_hz;
    if (backend == NULL) {
        return false;
    }
    *backend = (jtag_dmi_stream_backend_t){ 0 };
    return hslink_jtag_bind_dmi(backend);
}
