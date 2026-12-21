/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_io.h"
#include "status_led.h"
#include "probex_memory.h"
#include <stdatomic.h>

#include "board.h"
#include "cdc_uart_bridge.h"
#include "hpm_adc16_drv.h"
#include "hpm_clock_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_mchtmr_drv.h"
#include "probex_usb.h"

enum {
    akalink_vref_adc_ch = 2U,
    akalink_vref_full_scale_mv = 3300U,
    akalink_vref_gain = 2U,
    akalink_reset_pin = 26U,
    akalink_led1_pin = 11U,
    akalink_led2_pin = 12U,
    akalink_power_5v_pin = 13U,
    akalink_dfu_pin = 10U,
    akalink_sample_interval_ms = 5U,
};

#define AKALINK_PAD_CTL_OUTPUT \
    (IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) | IOC_PAD_PAD_CTL_DS_SET(4U))
#define AKALINK_PAD_CTL_FAST_OUTPUT \
    (IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) | IOC_PAD_PAD_CTL_DS_SET(5U))

static akalink_vtref_t s_vtref;
static bool s_adc_ready;
static bool s_led_ready;
static bool s_reset_initialized;
static bool s_reset_asserted;
static bool s_debug_busy;
static volatile bool s_clock_parked;
static volatile uint32_t s_park_start;
static volatile bool s_uart_pins_muxed;
static volatile bool s_two_wire_active;
static akalink_leds_t s_leds;
static atomic_uint s_scan_activity;
static uint32_t s_poll_ticks;
static uint32_t s_last_sample;

static void gpio_route(uint32_t port, uint8_t pin, gpiom_gpio_t controller)
{
    gpiom_set_pin_controller(HPM_GPIOM, port, pin, controller);
    gpiom_enable_pin_visibility(HPM_GPIOM, port, pin, controller);
}

static void gpio0_output_init(uint8_t pad, uint32_t port, uint8_t pin, uint32_t pad_ctl, bool high)
{
    gpio_route(port, pin, gpiom_soc_gpio0);
    HPM_IOC->PAD[pad].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    HPM_IOC->PAD[pad].PAD_CTL = pad_ctl;
    gpio_write_pin(HPM_GPIO0, port, pin, high ? 1U : 0U);
    gpio_set_pin_output(HPM_GPIO0, port, pin);
}

static void akalink_adc_init(void)
{
    clock_set_adc_source(clock_adc0, clk_adc_src_ahb0);
    clock_add_to_group(clock_adc0, 0U);

    adc16_config_t config;
    adc16_get_default_config(&config);
    config.res = adc16_res_16_bits;
    config.conv_mode = adc16_conv_mode_oneshot;
    config.adc_clk_div = adc16_clock_divider_4;
#if !defined(HPM_IP_FEATURE_ADC16_FORCE_SYNC_AHB) || !HPM_IP_FEATURE_ADC16_FORCE_SYNC_AHB
    config.sel_sync_ahb = true;
#endif
    if (adc16_init(HPM_ADC0, &config) != status_success) {
        return;
    }

    adc16_channel_config_t channel;
    adc16_get_channel_default_config(&channel);
    channel.ch = akalink_vref_adc_ch;
    channel.sample_cycle = 20U;
    if (adc16_init_channel(HPM_ADC0, &channel) != status_success) {
        return;
    }
#if defined(ADC_SOC_BUSMODE_ENABLE_CTRL_SUPPORT) && ADC_SOC_BUSMODE_ENABLE_CTRL_SUPPORT
    adc16_enable_oneshot_mode(HPM_ADC0);
#endif
    s_adc_ready = true;
}

static void akalink_debug_pins_init(void)
{
    const uint32_t alt = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    const uint32_t pad_input_no_pull = IOC_PAD_PAD_CTL_HYS_SET(1U);

    gpio_route(GPIO_DO_GPIOA, PROBER_JTAG_TCK_PIN, PROBER_JTAG_GPIOM_CONTROLLER);
    gpio_route(GPIO_DO_GPIOA, PROBER_JTAG_TMS_PIN, PROBER_JTAG_GPIOM_CONTROLLER);
    gpio_route(GPIO_DO_GPIOA, PROBER_JTAG_TDI_PIN, PROBER_JTAG_GPIOM_CONTROLLER);
    gpio_route(GPIO_DO_GPIOA, PROBER_JTAG_TDO_PIN, PROBER_JTAG_GPIOM_CONTROLLER);
    gpio_route(GPIO_DO_GPIOA, 30U, PROBER_JTAG_GPIOM_CONTROLLER);

    HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].FUNC_CTL = alt;
    HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL = AKALINK_PAD_CTL_FAST_OUTPUT |
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(0U);
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].FUNC_CTL = alt;
    HPM_IOC->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = AKALINK_PAD_CTL_FAST_OUTPUT |
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(1U);
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].FUNC_CTL = alt;
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = AKALINK_PAD_CTL_FAST_OUTPUT |
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(1U);
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].FUNC_CTL = alt;
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].PAD_CTL = pad_input_no_pull |
        IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) |
        IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(1U);
    HPM_IOC->PAD[IOC_PAD_PA30].FUNC_CTL = alt;
    HPM_IOC->PAD[IOC_PAD_PA30].PAD_CTL = AKALINK_PAD_CTL_FAST_OUTPUT;

    AKALINK_GPIO_A_DO.CLEAR = (1UL << PROBER_JTAG_TCK_PIN) | AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TDI_PIN;
    AKALINK_GPIO_A_OE.CLEAR = (1UL << PROBER_JTAG_TCK_PIN) |
        (1UL << PROBER_JTAG_TDI_PIN) | (1UL << PROBER_JTAG_TDO_PIN) | AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.CLEAR = AKALINK_SWDIO_DIR_MASK;
    AKALINK_GPIO_A_OE.SET = AKALINK_SWDIO_DIR_MASK;
    s_uart_pins_muxed = false;
}

void akalink_io_init(void)
{
    /* USB DP/DM and ID/OC pins on the akaLink Lite schematic. */
    HPM_IOC->PAD[IOC_PAD_PA24].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
    HPM_IOC->PAD[IOC_PAD_PA25].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
    HPM_IOC->PAD[IOC_PAD_PY00].FUNC_CTL = IOC_PY00_FUNC_CTL_USB0_ID;
    HPM_IOC->PAD[IOC_PAD_PY01].FUNC_CTL = IOC_PY01_FUNC_CTL_USB0_OC;
    HPM_PIOC->PAD[IOC_PAD_PY00].FUNC_CTL = PIOC_PY00_FUNC_CTL_SOC_GPIO_Y_00;
    HPM_PIOC->PAD[IOC_PAD_PY01].FUNC_CTL = PIOC_PY01_FUNC_CTL_SOC_GPIO_Y_01;

    /* DBE/DFU strap is DNP on the Lite board; keep it input pull-down. */
    HPM_IOC->PAD[IOC_PAD_PA10].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    HPM_IOC->PAD[IOC_PAD_PA10].PAD_CTL =
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(0U);

    /* PB13 is the upstream 5V level-shifter enable, not populated on Lite.
     * Keep the upstream default high so either carrier revision is safe. */
    gpio0_output_init(IOC_PAD_PB13, GPIO_DO_GPIOB, akalink_power_5v_pin, AKALINK_PAD_CTL_OUTPUT, true);

    /* LED1 (PB11, blue) and LED2 (PB12, yellow), both active high. */
    gpio0_output_init(IOC_PAD_PB11, GPIO_DO_GPIOB, akalink_led1_pin, AKALINK_PAD_CTL_OUTPUT, false);
    gpio0_output_init(IOC_PAD_PB12, GPIO_DO_GPIOB, akalink_led2_pin, AKALINK_PAD_CTL_OUTPUT, false);
    s_led_ready = true;
    s_leds = (akalink_leds_t){0};

    /* PB10 is target VTref (ADC0 channel 2) through a 5.1k/5.1k divider. */
    HPM_IOC->PAD[IOC_PAD_PB10].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;

    /* PA26 high turns on Q104 and pulls target O_SRST low. */
    gpio0_output_init(IOC_PAD_PA26, GPIO_DO_GPIOA, akalink_reset_pin,
                      AKALINK_PAD_CTL_FAST_OUTPUT | IOC_PAD_PAD_CTL_HYS_SET(1U), false);
    s_reset_initialized = true;
    s_reset_asserted = false;

    akalink_debug_pins_init();
    akalink_adc_init();

    s_poll_ticks = clock_get_frequency(clock_mchtmr0) / 1000U;
    if (s_poll_ticks == 0U) {
        s_poll_ticks = 1U;
    }
    s_last_sample = (uint32_t)mchtmr_get_count(HPM_MCHTMR) - (akalink_sample_interval_ms * s_poll_ticks);
    s_vtref = (akalink_vtref_t){0};
}

static bool akalink_sample_vref(uint16_t *sample_mv)
{
    if (!s_adc_ready) {
        return false;
    }
    uint16_t raw = 0U;
    if (adc16_get_oneshot_result(HPM_ADC0, (uint8_t)akalink_vref_adc_ch, &raw) != status_success) {
        return false;
    }
    /* A read with VALID=0 starts the next one-shot conversion, so arm it now. */
    uint16_t discard = 0U;
    (void)adc16_get_oneshot_result(HPM_ADC0, (uint8_t)akalink_vref_adc_ch, &discard);

    const uint32_t full_scale = akalink_vref_full_scale_mv * akalink_vref_gain;
    const uint32_t mv = ((uint32_t)raw * full_scale + 32767U) / 65535U;
    *sample_mv = (uint16_t)mv;
    return true;
}

bool akalink_io_voltage_matched(void)
{
    return s_vtref.status.matched;
}

bool akalink_io_get_voltage_status(probex_board_voltage_status_t *out)
{
    if (out == NULL) {
        return false;
    }
    *out = s_vtref.status;
    return true;
}

probex_status_t akalink_io_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    if (reconnect == NULL) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    *reconnect = false;
    if (preset > PROBEX_VOLTAGE_AUTO) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    return PROBER_STATUS_UNAVAILABLE;
}

bool akalink_io_target_reset(uint8_t operation, bool *asserted)
{
    if (!s_reset_initialized || asserted == NULL || operation > 2U) {
        return false;
    }
    if (operation == 0U) {
        *asserted = s_reset_asserted;
        return true;
    }
    if (operation == 1U) {
        if (!s_vtref.status.matched || probex_usb_protocol_reset_pending()) {
            return false;
        }
        s_reset_asserted = true;
    } else {
        s_reset_asserted = false;
    }
    gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, akalink_reset_pin, s_reset_asserted ? 1U : 0U);
    *asserted = s_reset_asserted;
    return true;
}

void akalink_io_target_reset_release(void)
{
    if (!s_reset_initialized) {
        return;
    }
    s_reset_asserted = false;
    gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, akalink_reset_pin, 0U);
}

bool akalink_io_poll(bool cdc_open)
{
    (void)cdc_open;
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    if (s_clock_parked && (int32_t)(now - s_park_start) >= (int32_t)(10U * s_poll_ticks))
        akalink_io_clear_park();
    if (now - s_last_sample >= akalink_sample_interval_ms * s_poll_ticks) {
        s_last_sample = now;
        uint16_t mv = 0U;
        const bool sampled = akalink_sample_vref(&mv);
        if (akalink_vtref_update(&s_vtref, sampled, mv)) {
            probex_board_debug_pins_emergency_disable();
            akalink_io_target_reset_release();
            return true;
        }
    }
    return false;
}

bool akalink_io_led_init(void)
{
    return s_led_ready;
}

PROBER_DEBUG_RAMFUNC
bool hslink_debug_check_voltage(void)
{
    if (!s_debug_busy || !s_vtref.status.matched) {
        return false;
    }
    /* Scan admission can run in a sampling ISR. Leave GPIO and timing to the LED task. */
    atomic_store_explicit(&s_scan_activity, 1U, memory_order_relaxed);
    return true;
}

probex_status_led_state_t akalink_io_led_state(void)
{
    return akalink_led_state(probex_usb_is_configured(), s_adc_ready, &s_vtref);
}

void akalink_io_led_poll(probex_status_led_state_t state)
{
    if (!s_led_ready) {
        return;
    }
    const uint32_t now_ms = (uint32_t)(mchtmr_get_count(HPM_MCHTMR) / s_poll_ticks);
    const bool activity = atomic_exchange_explicit(&s_scan_activity, 0U, memory_order_relaxed) != 0U;
    const bool blue = s_leds.blue;
    const bool yellow = s_leds.yellow;
    akalink_led_update(&s_leds, state, now_ms, activity);
    if (blue != s_leds.blue) {
        gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOB, akalink_led1_pin, s_leds.blue);
    }
    if (yellow != s_leds.yellow) {
        gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOB, akalink_led2_pin, s_leds.yellow);
    }
}

void akalink_io_cdc_uart_init_pins_and_clock(void)
{
    clock_set_source_divider(clock_uart2, clk_src_pll0_clk0, 9U);
    clock_add_to_group(clock_uart2, 0U);
}

static void set_uart_mux_locked(bool enable)
{
    if (s_uart_pins_muxed == enable)
        return;
    cdc_uart_bridge_reset();
    AKALINK_GPIO_A_OE.CLEAR = (1UL << PROBER_JTAG_TDI_PIN) | (1UL << PROBER_JTAG_TDO_PIN);
    const uint32_t fast = AKALINK_PAD_CTL_FAST_OUTPUT |
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(1U);
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = enable ?
        IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) : fast;
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].PAD_CTL = enable ?
        IOC_PAD_PAD_CTL_HYS_SET(1U) | IOC_PAD_PAD_CTL_PE_SET(1U) | IOC_PAD_PAD_CTL_PS_SET(1U) : fast;
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].FUNC_CTL = enable ?
        PROBER_BOARD_CDC_UART_TX_FUNC : IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].FUNC_CTL = enable ?
        PROBER_BOARD_CDC_UART_RX_FUNC : IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    s_uart_pins_muxed = enable;
}

void probex_board_cdc_set_dtr(bool enabled)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    set_uart_mux_locked(s_two_wire_active && enabled);
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
}

bool akalink_io_uart_available(void)
{
    return s_uart_pins_muxed;
}

bool akalink_io_debug_acquire(bool drive_bus, bool two_wire)
{
    if (!akalink_io_voltage_matched() || probex_usb_protocol_reset_pending()) {
        return false;
    }
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (s_debug_busy && s_two_wire_active == two_wire) {
        restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
        return true;
    }
    s_clock_parked = false;
    s_two_wire_active = two_wire;
    if (two_wire)
        AKALINK_GPIO_A_OE.CLEAR = 1UL << PROBER_JTAG_TDI_PIN;
    set_uart_mux_locked(two_wire && cdc_uart_bridge_is_open());
    akalink_pa28_disable();
    AKALINK_GPIO_A_DO.CLEAR = (1UL << PROBER_JTAG_TCK_PIN) | AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TDI_PIN;
    AKALINK_GPIO_A_OE.CLEAR = 1UL << PROBER_JTAG_TDO_PIN;
    AKALINK_GPIO_A_OE.SET = 1UL << PROBER_JTAG_TCK_PIN;
    if (drive_bus) {
        if (!two_wire)
            AKALINK_GPIO_A_OE.SET = 1UL << PROBER_JTAG_TDI_PIN;
        akalink_pa28_drive(true, false);
    } else {
        AKALINK_GPIO_A_OE.CLEAR = 1UL << PROBER_JTAG_TDI_PIN;
        AKALINK_GPIO_A_DO.CLEAR = AKALINK_SWDIO_DIR_MASK;
        AKALINK_GPIO_A_OE.SET = AKALINK_SWDIO_DIR_MASK;
    }
    s_debug_busy = true;
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
    return true;
}

bool akalink_io_debug_active(void)
{
    return s_debug_busy;
}

void akalink_io_debug_park(void)
{
    if (!s_debug_busy) {
        return;
    }
    AKALINK_GPIO_A_DO.CLEAR = 1UL << PROBER_JTAG_TCK_PIN;
    AKALINK_GPIO_A_DO.SET = (1UL << PROBER_JTAG_TDI_PIN) | AKALINK_TMS_MASK;
}

static void debug_release_locked(bool park)
{
    s_clock_parked = park;
    if (park) {
        /* Keep SWCLK driven low between adjacent DAP requests. */
        AKALINK_GPIO_A_DO.CLEAR = 1UL << PROBER_JTAG_TCK_PIN;
        s_park_start = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    }
    akalink_pa28_disable();
    AKALINK_GPIO_A_OE.CLEAR = (park ? 0U : (1UL << PROBER_JTAG_TCK_PIN)) |
        (1UL << PROBER_JTAG_TDI_PIN) | (1UL << PROBER_JTAG_TDO_PIN) | AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.CLEAR = (1UL << PROBER_JTAG_TCK_PIN) | AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TDI_PIN;
    AKALINK_GPIO_A_DO.CLEAR = AKALINK_SWDIO_DIR_MASK;
    AKALINK_GPIO_A_OE.SET = AKALINK_SWDIO_DIR_MASK;
    s_debug_busy = false;
    s_two_wire_active = false;
    set_uart_mux_locked(false);
}

void akalink_io_swd_park(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    debug_release_locked(s_debug_busy && s_two_wire_active && !probex_usb_protocol_reset_pending());
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
}

PROBER_DEBUG_RAMFUNC
void akalink_io_clear_park(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (s_clock_parked) {
        AKALINK_GPIO_A_OE.CLEAR = 1UL << PROBER_JTAG_TCK_PIN;
        s_clock_parked = false;
    }
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
}

void akalink_io_debug_release(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    debug_release_locked(false);
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
}

void akalink_io_debug_emergency_disable(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    debug_release_locked(false);
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
}

bool akalink_io_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    if (!s_debug_busy || sample == NULL) {
        return false;
    }
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (select & 2U) {
        const bool high = (output & 2U) != 0U;
        if (jtag) {
            akalink_pa28_set(high);
        } else {
            akalink_pa28_drive(true, high);
        }
    }
    if (select & 4U) {
        if ((output & 4U) != 0U) {
            AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TDI_PIN;
        } else {
            AKALINK_GPIO_A_DO.CLEAR = 1UL << PROBER_JTAG_TDI_PIN;
        }
    }
    if (select & 1U) {
        if ((output & 1U) && (select & 6U)) {
            clock_cpu_delay_us(1U);
        }
        if ((output & 1U) != 0U) {
            AKALINK_GPIO_A_DO.SET = 1UL << PROBER_JTAG_TCK_PIN;
        } else {
            AKALINK_GPIO_A_DO.CLEAR = 1UL << PROBER_JTAG_TCK_PIN;
        }
        clock_cpu_delay_us(1U);
    }
    const uint32_t pins = AKALINK_GPIO_A_DI.VALUE;
    uint8_t value = 0U;
    if ((pins & (1UL << PROBER_JTAG_TCK_PIN)) != 0U) {
        value |= 1U;
    }
    if ((pins & AKALINK_TMS_MASK) != 0U) {
        value |= 2U;
    }
    if (jtag) {
        if ((pins & (1UL << PROBER_JTAG_TDI_PIN)) != 0U) {
            value |= 4U;
        }
        if ((pins & (1UL << PROBER_JTAG_TDO_PIN)) != 0U) {
            value |= 8U;
        }
    }
    *sample = value;
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
    return true;
}
