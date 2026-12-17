/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_hal.h"
#include "board_common.h"

#include "hpm_clock_drv.h"
#include "hpm_mchtmr_drv.h"
#include "hpm_ppor_drv.h"
#include "hpm_romapi.h"
#include "probex_memory.h"
#include "probex_usb.h"

static uint32_t s_led_poll_ticks;
static uint32_t s_led_last_poll;

_Noreturn void probex_board_reset_to_rom_isp(void)
{
    api_boot_arg_t boot_arg = { .U = 0U };

    /*
     * Force the ROM into USB-HID ISP independently of the boot straps and of
     * any valid image in external flash. The ROM API records this request in
     * its handoff register and initiates a cold reset.
     */
    boot_arg.tag = API_BOOT_TAG;
    boot_arg.src = API_BOOT_SRC_ISP;
    boot_arg.peripheral = API_BOOT_PERIPH_USBHID;
    boot_arg.index = 0U;
    (void)rom_enter_bootloader(&boot_arg);

    ppor_sw_reset(HPM_PPOR, 1000U);
    while (1) {
        /* Wait for the 24 MHz PPOR reset counter to expire. */
    }
}

void probex_status_led_init(void)
{
    if (!probex_board_info()->status_led_supported) {
        return;
    }
    const uint32_t ticks_per_ms = clock_get_frequency(clock_mchtmr0) / 1000U;
    if (ticks_per_ms == 0U || !probex_board_status_led_init()) {
        return;
    }
    s_led_last_poll = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    s_led_poll_ticks = ticks_per_ms;
}

void probex_status_led_poll(void)
{
    if (s_led_poll_ticks == 0U) {
        return;
    }
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    if (now - s_led_last_poll < s_led_poll_ticks) {
        return;
    }
    s_led_last_poll = now;

    probex_status_led_state_t state = PROBEX_STATUS_LED_OFF;
    const probex_board_info_t *board = probex_board_info();
    if (board->get_status_led_state != NULL) {
        state = board->get_status_led_state();
    } else if (probex_usb_is_configured()) {
        state = probex_board_voltage_matched_for_debug()
            ? PROBEX_STATUS_LED_READY
            : PROBEX_STATUS_LED_WAIT_TARGET;
    }
    probex_board_status_led_poll(state);
}

uint32_t probex_board_jtag_half_period_cycles(uint32_t clock_hz)
{
    uint32_t cpu_hz;
    uint32_t divisor;

    if (clock_hz == 0U) {
        clock_hz = 100000U;
    }

    /* Round up so the deadline scanner never intentionally overclocks. */
    cpu_hz = clock_get_frequency(clock_cpu0);
    divisor = clock_hz * 2U;
    return (cpu_hz + divisor - 1U) / divisor;
}
