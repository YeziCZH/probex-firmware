/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/** @file wch_io.c @brief HSLink Pro electrical ownership for SDI and RVSWD. */
#include "../common/fgpio/fgpio_internal.h"

volatile fgpio_debug_owner_t g_fgpio_debug_owner;
uint32_t g_fgpio_debug_ticks;
static uint32_t s_wch_pad_ctl;

probex_status_t fgpio_debug_start(fgpio_debug_owner_t owner, uint32_t hz)
{
    const uint32_t cpu_hz = clock_get_frequency(clock_cpu0);
    const bool sdi = owner == fgpio_debug_sdi;
    const uint32_t edge_hz = sdi ? hz : 2U * hz;
    if ((!sdi && owner != fgpio_debug_rvswd) || !edge_hz ||
        cpu_hz != PROBER_BOARD_CPU_CLOCK_HZ || clock_get_frequency(clock_ahb) != 180000000U)
        return PROBER_STATUS_UNAVAILABLE;
    if (g_fgpio_debug_owner != fgpio_debug_idle)
        return PROBER_STATUS_RESOURCE_CONFLICT;
    if (!hslink_wch_pins_acquire(!sdi)) {
        hslink_debug_release();
        return probex_usb_protocol_reset_pending() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_SAFETY_INTERLOCK;
    }

    const uint32_t irq = fgpio_irq_mask();
    if (!hslink_debug_active() || probex_usb_protocol_reset_pending()) {
        hslink_debug_release();
        fgpio_irq_restore(irq);
        return PROBER_STATUS_CANCELLED;
    }
    g_fgpio_debug_ticks = (cpu_hz + edge_hz / 2U) / edge_hz;
    /* PA29 is on the MCU side of the direction-controlled translator.
     * The strongest local bias (22 kOhm) cannot pull up a released J1.7. */
    s_wch_pad_ctl = HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL;
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL =
        (s_wch_pad_ctl & ~IOC_PAD_PAD_CTL_PRS_MASK) | IOC_PAD_PAD_CTL_PRS_SET(3U) |
        IOC_PAD_PAD_CTL_PS_MASK | IOC_PAD_PAD_CTL_PE_MASK;
    if (sdi) {
        fgpio_sdi_on_start(hz, cpu_hz);
    } else {
        gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
        fgpio_rvswd_on_start(hz, cpu_hz);
    }
    g_fgpio_debug_owner = owner;
    fgpio_irq_restore(irq);
    return PROBER_STATUS_OK;
}

void fgpio_debug_stop(fgpio_debug_owner_t owner)
{
    const uint32_t irq = fgpio_irq_mask();
    if (g_fgpio_debug_owner == owner) {
        g_fgpio_debug_owner = fgpio_debug_idle;
        hslink_debug_release();
        gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
        HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = s_wch_pad_ctl;
    }
    fgpio_irq_restore(irq);
}
