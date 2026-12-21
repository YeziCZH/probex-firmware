/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/* Electrical adapter for the shared HSLink scan kernels. */
#include "board_io.h"
#include "hpm_clock_drv.h"
#include "probex_usb.h"

bool hslink_debug_active(void)
{
    return akalink_io_debug_active();
}

bool hslink_debug_pins_acquire(bool drive)
{
    return clock_get_frequency(clock_cpu0) == PROBER_BOARD_CPU_CLOCK_HZ &&
           akalink_io_debug_acquire(drive, false);
}

bool probex_board_two_wire_pins_acquire(bool drive_data)
{
    return clock_get_frequency(clock_cpu0) == PROBER_BOARD_CPU_CLOCK_HZ &&
           akalink_io_debug_acquire(drive_data, true) &&
           hslink_debug_active() && !probex_usb_protocol_reset_pending();
}

bool hslink_wch_pins_acquire(bool clocked)
{
    if (!probex_board_two_wire_pins_acquire(false)) {
        return false;
    }
    AKALINK_GPIO_A_OE.CLEAR = 1UL << PROBER_JTAG_TCK_PIN;
    akalink_pa28_set(clocked);
    if (clocked) {
        AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TCK_PIN;
    }
    return true;
}

void hslink_swdio_drive(bool drive)
{
    hslink_swdio_direction(drive);
}

void hslink_debug_release(void)
{
    akalink_io_debug_release();
}

void hslink_swd_park(void)
{
    akalink_io_swd_park();
}

bool probex_board_debug_gpio_available(void)
{
    return true;
}

bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    return akalink_io_swj_pins(jtag, output, select, sample);
}

void probex_board_debug_pins_park(void)
{
    akalink_io_debug_park();
}

void probex_board_debug_pins_clear_park(void)
{
    akalink_io_clear_park();
}

void probex_board_debug_pins_emergency_disable(void)
{
    akalink_io_debug_emergency_disable();
    probex_wire_emergency_disable();
}

void probex_board_debug_pins_release(void)
{
    probex_wire_arm_jtag_stop();
    akalink_io_debug_release();
}
