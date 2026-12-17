/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

volatile fgpio_debug_owner_t g_fgpio_debug_owner;
uint32_t g_fgpio_debug_ticks;
uint32_t g_fgpio_lite_jtag_ticks;

static probex_status_t fgpio_debug_start_direction(fgpio_debug_owner_t owner, uint32_t hz,
                                                   bool drive_data)
{
    const uint32_t cpu_hz = clock_get_frequency(clock_cpu0);
    const uint32_t edge_hz = owner == fgpio_debug_sdi ? hz : 2U * hz;
    if (cpu_hz != PROBER_BOARD_CPU_CLOCK_HZ || clock_get_frequency(clock_ahb) != 180000000U ||
        !edge_hz || cpu_hz / edge_hz < 6U)
        return PROBER_STATUS_UNAVAILABLE;

    uint32_t irq = fgpio_irq_mask();
    probex_status_t status = PROBER_STATUS_OK;
    if (g_fgpio_debug_owner != fgpio_debug_idle)
        status = PROBER_STATUS_RESOURCE_CONFLICT;
    else if (probex_usb_protocol_reset_pending())
        status = PROBER_STATUS_CANCELLED;
    if (status != PROBER_STATUS_OK) {
        fgpio_irq_restore(irq);
        return status;
    }

    const uint32_t ticks = (cpu_hz + edge_hz / 2U) / edge_hz;
    fgpio_irq_restore(irq);
    bool loaded;
    if (owner == fgpio_debug_swd)
        loaded = scan_overlay_select_rate(SCAN_OVERLAY_SWD, hz >= 8000000U ? ticks : 0U);
    else if (owner == fgpio_debug_jtag)
        loaded = scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, hz >= 4000000U ? ticks : 0U);
    else if (owner == fgpio_debug_rvswd)
        loaded = scan_overlay_select_rate(SCAN_OVERLAY_WCH_RVSWD, hz >= 3000000U ? ticks : 0U);
    else
        loaded = scan_overlay_select(SCAN_OVERLAY_WCH_SDI);
    if (!loaded)
        return PROBER_STATUS_BUSY;

    irq = fgpio_irq_mask();
    if (probex_usb_protocol_reset_pending() || g_fgpio_debug_owner != fgpio_debug_idle) {
        fgpio_irq_restore(irq);
        return PROBER_STATUS_CANCELLED;
    }
    g_fgpio_debug_ticks = ticks;
    if (owner == fgpio_debug_rvswd)
        fgpio_rvswd_on_start(hz, cpu_hz);
    else if (owner == fgpio_debug_sdi)
        fgpio_sdi_on_start(hz, cpu_hz);
    const bool sdi = owner == fgpio_debug_sdi;
    const uint32_t pins = FGPIO_DEBUG_DATA | (sdi ? 0U : FGPIO_DEBUG_CLOCK);
    FGPIO_DEBUG_OE.CLEAR = pins;
    gpiom_set_pin_controller(HPM_GPIOM, PROBER_JTAG_GPIO_ASSIGN_PORT, PROBER_JTAG_TMS_PIN,
                             PROBER_JTAG_GPIOM_CONTROLLER);
    gpiom_enable_pin_visibility(HPM_GPIOM, PROBER_JTAG_GPIO_ASSIGN_PORT, PROBER_JTAG_TMS_PIN,
                                PROBER_JTAG_GPIOM_CONTROLLER);
    uint32_t data_pad = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_ACTIVE |
        IOC_PAD_PAD_CTL_PRS_SET(2U) | (sdi ? IOC_PAD_PAD_CTL_OD_MASK : 0U);
    /* Use the gentler SWIO drive for the bidirectional RVSWD bus. */
    if (owner == fgpio_debug_rvswd)
        data_pad &= ~(IOC_PAD_PAD_CTL_SR_MASK | IOC_PAD_PAD_CTL_SPD_MASK | IOC_PAD_PAD_CTL_DS_MASK);
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = data_pad;
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].FUNC_CTL = IOC_PA07_FUNC_CTL_GPIO_A_07 | IOC_PAD_FUNC_CTL_LOOP_BACK_MASK;
    fgpio_data(true);

    if (!sdi) {
        gpiom_set_pin_controller(HPM_GPIOM, PROBER_JTAG_GPIO_ASSIGN_PORT, PROBER_JTAG_TCK_PIN,
                                 PROBER_JTAG_GPIOM_CONTROLLER);
        HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL = PROBER_BOARD_JTAG_TCK_PAD_CTL_ACTIVE;
        HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].FUNC_CTL = IOC_PA06_FUNC_CTL_GPIO_A_06;
        if (owner == fgpio_debug_rvswd)
            FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_CLOCK;
        else
            FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
    }
    FGPIO_DEBUG_OE.SET = drive_data ? pins : pins & ~FGPIO_DEBUG_DATA;
    g_fgpio_debug_owner = owner;
    fgpio_irq_restore(irq);
    return PROBER_STATUS_OK;
}

probex_status_t fgpio_debug_start(fgpio_debug_owner_t owner, uint32_t hz)
{
    return fgpio_debug_start_direction(owner, hz, true);
}

probex_status_t fgpio_swd_start_released(uint32_t hz)
{
    return fgpio_debug_start_direction(fgpio_debug_swd, hz, false);
}

void fgpio_debug_stop(fgpio_debug_owner_t owner)
{
    const uint32_t irq = fgpio_irq_mask();
    if (g_fgpio_debug_owner != owner) {
        fgpio_irq_restore(irq);
        return;
    }
    if (owner != fgpio_debug_sdi) {
        FGPIO_DEBUG_OE.CLEAR = FGPIO_DEBUG_CLOCK;
        HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL = PROBER_BOARD_JTAG_TCK_PAD_CTL_IDLE;
    }
    FGPIO_DEBUG_OE.CLEAR = FGPIO_DEBUG_DATA;
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_IDLE;
    g_fgpio_debug_owner = fgpio_debug_idle;
    fgpio_irq_restore(irq);
}
