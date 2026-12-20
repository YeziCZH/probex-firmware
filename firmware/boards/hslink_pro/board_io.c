/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_io.h"

#include "hpm_adc16_drv.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gptmr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "hpm_l1c_drv.h"
#include "hpm_mchtmr_drv.h"
#include "hpm_ppor_drv.h"
#include "hpm_romapi.h"
#include "hpm_board_hw.h"
#include "board_pins.h"
#include "probex_pal.h"
#include "probex_usb.h"

/* ADC0 inputs */
static const uint8_t vref_channel = 11U; /* PB08 */
static const uint8_t io_channel = 1U;    /* PB09 */

/* GPTMR0 output */
static const uint8_t pwm_channel = 2U; /* PA10 */
static const uint32_t pwm_frequency_hz = 100000U;

/* Voltage tracking, sampled every millisecond */
static const uint16_t voltage_match_mv = 120U;
static const uint16_t voltage_retune_mv = 80U;
static const unsigned voltage_stable_samples = 3U;
static const unsigned voltage_loss_samples = 3U;
static const unsigned voltage_error_samples = 100U;
static const unsigned power_settle_samples = 5U;

/* SWD parking after release */
static const uint32_t swd_park_ms = 10U;

static const hslink_revision_t *s_revision;
static probex_board_voltage_status_t s_voltage;
static probex_voltage_preset_t s_voltage_preset = PROBER_BOARD_VTREF_DEFAULT_PRESET;
static const struct {
    uint16_t nominal_mv;
    uint16_t min_mv;
    uint16_t max_mv;
} s_voltage_presets[] = {
    [PROBEX_VOLTAGE_1V8] = {1800U, 1600U, 1900U},
    [PROBEX_VOLTAGE_2V5] = {2500U, 2200U, 2700U},
    [PROBEX_VOLTAGE_3V3] = {3300U, 2900U, 3600U},
    [PROBEX_VOLTAGE_5V0] = {5000U, 4700U, 5200U},
    [PROBEX_VOLTAGE_AUTO] = {0U, PROBER_BOARD_VTREF_MIN_MV, PROBER_BOARD_VTREF_MAX_MV},
};
static uint32_t s_poll_ticks;
static uint32_t s_last_sample;
static uint32_t s_adc_started;
static uint32_t s_pwm_period;
static volatile uint32_t s_port_started;
static uint16_t s_setpoint_mv;
static unsigned s_stable_samples;
static unsigned s_unmatched_samples;
static unsigned s_power_settle;
static uint8_t s_loss_samples;
static bool s_adc_ready;
static enum { voltage_idle, voltage_pending, voltage_discard } s_adc_state;
static volatile bool s_debug;
static volatile bool s_reset;
static volatile bool s_cdc_open;
static volatile bool s_port_enabled;
static volatile bool s_power_enabled;
static bool s_power_fault;
static bool s_voltage_lost;
ATTR_PLACE_AT_NONCACHEABLE_BSS_WITH_ALIGNMENT(ADC_SOC_DMA_ADDR_ALIGNMENT)
static volatile uint32_t s_voltage_words[2];
static volatile bool s_swd_parked;
static uint32_t s_swd_park_started;

typedef struct {
    uint8_t pad;
    uint8_t port;
    uint8_t pin;
    uint8_t level;
} debug_pad_t;

static const debug_pad_t s_debug_pads[] = {
    {PROBER_JTAG_TCK_PAD, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, 0U},
    {PROBER_JTAG_TMS_PAD, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, 1U},
    {PROBER_JTAG_TDI_PAD, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN, 1U},
    {PROBER_JTAG_TDO_PAD, PROBER_JTAG_TDO_PORT, PROBER_JTAG_TDO_PIN, 0U},
    {PROBER_JTAG_TRST_PAD, PROBER_JTAG_TRST_PORT, PROBER_JTAG_TRST_PIN, 1U},
    {HSLINK_SRST_PAD, GPIO_DO_GPIOB, HSLINK_SRST_PIN, 0U},
    {IOC_PAD_PA30, GPIO_DO_GPIOA, HSLINK_SWDIO_DIR_PIN, 0U},
};

static void gpio_route(uint8_t port, uint8_t pin, gpiom_gpio_t controller)
{
    gpiom_set_pin_controller(HPM_GPIOM, port, pin, controller);
    gpiom_enable_pin_visibility(HPM_GPIOM, port, pin, controller);
}

static void control_output_init(uint32_t pad, bool high)
{
    if (pad == HSLINK_PIN_NONE)
        return;
    const uint8_t port = GPIO_GET_PORT_INDEX(pad);
    const uint8_t pin = GPIO_GET_PIN_INDEX(pad);
    gpio_route(port, pin, gpiom_soc_gpio0);
    gpio_write_pin(HPM_GPIO0, port, pin, high);
    HPM_IOC->PAD[pad].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    gpio_set_pin_output(HPM_GPIO0, port, pin);
}

static void control_pins_init(void)
{
    control_output_init(s_revision->power_en_pin, false);
    if (s_revision->power_en_pin == IOC_PAD_PY00)
        HPM_PIOC->PAD[IOC_PAD_PY00].FUNC_CTL = PIOC_PY00_FUNC_CTL_SOC_GPIO_Y_00;
    control_output_init(s_revision->port_en_pin, false);
    control_output_init(s_revision->uart_en_pin, false); /* UART_EN# */
    control_output_init(s_revision->uart_rts_pin, true);
    control_output_init(IOC_PAD_PA06, true); /* DTR inactive */
}

void __real_init_usb0_pins(void);

void __wrap_init_usb0_pins(void)
{
    if (s_revision->power_en_pin != IOC_PAD_PY00) {
        __real_init_usb0_pins();
        return;
    }
    /* The EVK mux would take PY00 (P_EN) for USB0_ID. Device mode
     * needs only D+ and D- on HSLink Pro 1.3.x. */
    HPM_IOC->PAD[IOC_PAD_PA24].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
    HPM_IOC->PAD[IOC_PAD_PA25].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
}

static void set_power(bool enabled)
{
    if (s_revision->pwm_mv == NULL)
        return;
    if (enabled && !s_revision->tvcc_out_adc)
        return;
    if (s_power_enabled == enabled)
        return;
    const uint16_t pad = s_revision->power_en_pin;
    if (pad != HSLINK_PIN_NONE)
        gpio_write_pin(HPM_GPIO0, GPIO_GET_PORT_INDEX(pad), GPIO_GET_PIN_INDEX(pad), enabled);
    s_power_enabled = enabled;
}

static void set_port(bool enabled)
{
    if (s_revision->pwm_mv == NULL)
        return;
    if (s_port_enabled == enabled)
        return;
    if (enabled)
        s_port_started = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    /* v1.0 still observes voltage qualification and the settle delay. */
    const uint16_t pad = s_revision->port_en_pin;
    if (pad != HSLINK_PIN_NONE)
        gpio_write_pin(HPM_GPIO0, GPIO_GET_PORT_INDEX(pad), GPIO_GET_PIN_INDEX(pad), enabled);
    s_port_enabled = enabled;
}

static void debug_route_init(void)
{
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i)
        gpio_route(s_debug_pads[i].port, s_debug_pads[i].pin, PROBER_JTAG_GPIOM_CONTROLLER);
}

static void debug_pinmux_init(void)
{
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        HPM_IOC->PAD[pad->pad].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
        uint32_t pad_ctl = IOC_PAD_PAD_CTL_HYS_SET(1U);
        if (pad->pad == PROBER_JTAG_TCK_PAD || pad->pad == PROBER_JTAG_TDI_PAD ||
            pad->pad == PROBER_JTAG_TMS_PAD || pad->pad == IOC_PAD_PA30) {
            pad_ctl |= IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) |
                IOC_PAD_PAD_CTL_DS_SET(5U);
        } else if (pad->pad == PROBER_JTAG_TDO_PAD) {
            pad_ctl |= IOC_PAD_PAD_CTL_SPD_SET(3U);
        }
        HPM_IOC->PAD[pad->pad].PAD_CTL = pad_ctl;
    }
    /* The GPIO path uses PA29/PB11. Keep the parallel pins undriven. */
    gpio_set_pin_input(HPM_GPIO0, GPIO_DI_GPIOA, 28U);
    gpio_set_pin_input(HPM_GPIO0, GPIO_DI_GPIOA, 27U);
    gpio_route(GPIO_DO_GPIOA, 28U, gpiom_soc_gpio0);
    gpio_route(GPIO_DO_GPIOA, 27U, gpiom_soc_gpio0);
    HPM_IOC->PAD[IOC_PAD_PA28].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    HPM_IOC->PAD[IOC_PAD_PA27].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
}

PROBER_DEBUG_RAMFUNC
void hslink_swdio_drive(bool drive)
{
    hslink_swdio_direction(drive);
}

static void setpoint(uint16_t mv)
{
    const uint32_t pwm_mv = s_revision->pwm_mv(mv);
    const uint32_t full_scale = HSLINK_PWM_FULL_SCALE_MV;
    uint32_t high_ticks = (s_pwm_period * pwm_mv + full_scale / 2U) / full_scale;
    /* Keep the compare edge before reload, even if rounding gives a full period. */
    if (high_ticks >= s_pwm_period)
        high_ticks = s_pwm_period - 1U;
    gptmr_update_cmp(HPM_GPTMR0, pwm_channel, 0U, high_ticks);
    s_setpoint_mv = mv;
}

static inline bool srst_level(bool asserted)
{
    return asserted != s_revision->srst_active_low;
}

static void debug_pins_init(void)
{
    debug_route_init();
    debug_pinmux_init();
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        const uint8_t level = pad->pad == HSLINK_SRST_PAD ? srst_level(false) : pad->level;
        gpio_write_pin(HPM_FGPIO, pad->port, pad->pin, level);
        if (pad->pad == PROBER_JTAG_TDO_PAD || pad->pad == PROBER_JTAG_TMS_PAD)
            gpio_set_pin_input(HPM_FGPIO, pad->port, pad->pin);
        else
            gpio_set_pin_output(HPM_FGPIO, pad->port, pad->pin);
    }
}

static void voltage_init(void)
{
    clock_add_to_group(clock_gptmr0, 0U);
    s_pwm_period = clock_get_frequency(clock_gptmr0) / pwm_frequency_hz;
    if (s_pwm_period < 2U)
        return;
    gptmr_channel_config_t pwm;
    gptmr_channel_get_default_config(HPM_GPTMR0, &pwm);
    pwm.reload = s_pwm_period;
    pwm.cmp_initial_polarity_high = true;
    gptmr_channel_config(HPM_GPTMR0, pwm_channel, &pwm, false);
    setpoint(PROBER_BOARD_VTREF_MIN_MV);
    gptmr_channel_reset_count(HPM_GPTMR0, pwm_channel);
    gptmr_start_counter(HPM_GPTMR0, pwm_channel);
    HPM_IOC->PAD[IOC_PAD_PA10].FUNC_CTL = IOC_PA10_FUNC_CTL_GPTMR0_COMP_2;

    HPM_IOC->PAD[IOC_PAD_PB08].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
    HPM_IOC->PAD[IOC_PAD_PB09].FUNC_CTL = IOC_PAD_FUNC_CTL_ANALOG_MASK;
    clock_set_adc_source(clock_adc0, clk_adc_src_ahb0);
    clock_add_to_group(clock_adc0, 0U);
    adc16_config_t adc;
    adc16_get_default_config(&adc);
    adc.res = adc16_res_16_bits;
    adc.conv_mode = adc16_conv_mode_sequence;
    adc.adc_clk_div = adc16_clock_divider_4;
    adc.sel_sync_ahb = true;
    adc.adc_ahb_en = true;
    if (adc16_init(HPM_ADC0, &adc) != status_success)
        return;
    adc16_channel_config_t channel;
    adc16_get_channel_default_config(&channel);
    channel.sample_cycle = 500U; /* 100k/100k divider (~50k source Z) needs a long S&H window. */
    channel.ch = vref_channel;
    adc16_init_channel(HPM_ADC0, &channel);
    channel.ch = io_channel;
    adc16_init_channel(HPM_ADC0, &channel);
    adc16_seq_config_t sequence = {
        .seq_len = ARRAY_SIZE(s_voltage_words),
        .cont_en = true,
        .sw_trig_en = true,
        .queue = { {.ch = vref_channel}, {.ch = io_channel} },
    };
    adc16_dma_config_t dma = {
        .start_addr = (uint32_t *)core_local_mem_to_sys_address(HPM_CORE0, (uint32_t)s_voltage_words),
        .buff_len_in_4bytes = ARRAY_SIZE(s_voltage_words),
    };
    s_adc_ready = s_poll_ticks != 0U &&
        adc16_set_seq_config(HPM_ADC0, &sequence) == status_success &&
        adc16_init_seq_dma(HPM_ADC0, &dma) == status_success;
}

void hslink_io_init(void)
{
    s_revision = hslink_revision();
    s_poll_ticks = clock_get_frequency(clock_mchtmr0) / 1000U;
    control_pins_init();
    debug_pins_init();
    if (s_revision->pwm_mv != NULL)
        voltage_init();
}

static uint16_t adc_to_mv(uint16_t raw)
{
    return (uint16_t)(((uint32_t)raw * 6600U + 32767U) / 65535U);
}

static unsigned difference(uint16_t a, uint16_t b)
{
    return a > b ? (unsigned)(a - b) : (unsigned)(b - a);
}

static bool voltage_in_range(probex_voltage_preset_t preset, uint16_t mv)
{
    return mv >= s_voltage_presets[preset].min_mv && mv <= s_voltage_presets[preset].max_mv;
}

static bool assume_fixed_vref(bool automatic)
{
#ifdef PROBEX_HSLINK_FIXED_VTREF_MV
    return !automatic && s_setpoint_mv == PROBEX_HSLINK_FIXED_VTREF_MV;
#else
    (void)automatic;
    return false;
#endif
}

static __attribute__((noinline)) void commit_voltage_sample(bool automatic, bool samples, uint16_t vref, uint16_t io)
{
    /* Auto uses the nominal 3.3 V setpoint for targets in that window. */
    const probex_voltage_preset_t effective_preset = automatic && voltage_in_range(PROBEX_VOLTAGE_3V3, vref)
        ? PROBEX_VOLTAGE_3V3 : s_voltage_preset;
    const uint16_t reference = effective_preset == PROBEX_VOLTAGE_AUTO
        ? vref : s_voltage_presets[effective_preset].nominal_mv;
    s_voltage.vref_mv = vref;
    s_voltage.io_mv = io;
    s_voltage.valid = samples && voltage_in_range(effective_preset, vref);
    const bool retune = automatic && s_voltage.valid && difference(reference, s_setpoint_mv) >= voltage_retune_mv;
    if (s_revision->tvcc_out_adc) {
        if (retune) {
            set_power(false);
            s_power_settle = power_settle_samples;
        } else if (probex_usb_protocol_reset_pending() || s_power_fault) {
            set_power(false);
        } else if (automatic) {
            if (!s_voltage.valid) {
                set_power(false);
                s_power_settle = 0U;
            } else if (s_power_settle > 0U) {
                --s_power_settle;
            } else {
                set_power(true);
            }
        } else if (s_power_settle > 0U) {
            --s_power_settle;
        } else {
            set_power(true);
        }
    }
    const bool io_matches = effective_preset == PROBEX_VOLTAGE_AUTO
        ? difference(vref, io) <= voltage_match_mv : voltage_in_range(effective_preset, io);
    if (!s_voltage.valid || retune || !io_matches) {
        if (retune) {
            s_voltage.matched = false;
            s_stable_samples = 0U;
            s_loss_samples = 0U;
            setpoint(reference);
        } else if (s_voltage.matched) {
            if (s_loss_samples < voltage_loss_samples) {
                ++s_loss_samples;
            }
            /* A single ADC sample can be invalid while high-rate SWD/RTT
             * traffic shares the probe's sensitive front end. Debounce before
             * declaring target voltage lost; sustained loss still disables the
             * port. */
            if (s_loss_samples >= voltage_loss_samples) {
                s_voltage.matched = false;
                s_stable_samples = 0U;
                s_loss_samples = 0U;
                if (s_port_enabled) {
                    s_voltage_lost = true;
                    if (!automatic)
                        s_power_fault = true;
                    hslink_io_emergency_disable();
                }
            }
        } else {
            s_stable_samples = 0U;
            s_loss_samples = 0U;
        }
        if (!s_voltage.matched && s_unmatched_samples < voltage_error_samples) {
            ++s_unmatched_samples;
        }
    } else {
        s_loss_samples = 0U;
        if (!s_voltage.matched && s_stable_samples < voltage_stable_samples) {
            s_voltage.matched = ++s_stable_samples == voltage_stable_samples;
        }
    }

    /* A missing reference leaves the LED in the waiting state. */
    if (s_voltage.matched || (samples && vref < s_voltage_presets[PROBEX_VOLTAGE_1V8].min_mv)) {
        s_unmatched_samples = 0U;
    }
}

static PROBER_DEBUG_RAMFUNC void sample_voltage(void)
{
    if (!s_adc_ready)
        return;

    const uint32_t complete = adc16_event_seq_full_complete;
    const uint32_t faults = adc16_event_seq_dma_abort | adc16_event_seq_sw_conflict;
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    uint16_t vref = 0U;
    uint16_t io = 0U;
    bool valid = false;
    if (s_adc_state == voltage_idle) {
        if (now - s_last_sample < s_poll_ticks)
            return;
        s_last_sample = now;
        s_voltage_words[0] = UINT32_MAX;
        s_voltage_words[1] = UINT32_MAX;
        __asm volatile("fence iorw, iorw" ::: "memory");
        adc16_clear_status_flags(HPM_ADC0, complete | faults);
        /* Keep the trigger in RAM with the active debug voltage poll. The
         * SDK helper performs this same conflict check and register write. */
        if ((adc16_get_status_flags(HPM_ADC0) & adc16_event_seq_sw_conflict) == 0U) {
            HPM_ADC0->SEQ_CFG0 |= ADC16_SEQ_CFG0_SW_TRIG_MASK;
            s_adc_started = now;
            s_adc_state = voltage_pending;
            return;
        }
    } else {
        const uint32_t status = adc16_get_status_flags(HPM_ADC0);
        if ((status & faults) == 0U && (status & complete) != 0U) {
            const uint32_t vref_word = s_voltage_words[0];
            const uint32_t io_word = s_voltage_words[1];
            valid = vref_word != UINT32_MAX && io_word != UINT32_MAX;
            if (valid) {
                vref = adc_to_mv((uint16_t)vref_word);
                io = adc_to_mv((uint16_t)io_word);
            }
        }
        if (!valid && (status & faults) == 0U && now - s_adc_started < s_poll_ticks / 4U)
            return;
        const bool discard = s_adc_state == voltage_discard;
        s_adc_state = voltage_idle;
        if (discard)
            return;
    }
    const bool automatic = s_voltage_preset == PROBEX_VOLTAGE_AUTO;
    if (assume_fixed_vref(automatic))
        vref = s_setpoint_mv;
    commit_voltage_sample(automatic, valid, vref, io);
}

PROBER_DEBUG_RAMFUNC
bool hslink_io_poll(bool cdc_open)
{
    s_cdc_open = cdc_open;
    sample_voltage();
    /* Deferred USB only publishes events. The endpoint callbacks that share
     * the port state run in this same foreground context. */
    const bool deferred = probex_pal_usb_irq_deferred();
    const uint32_t irq = deferred ? 0U : probex_pal_usb_irq_lock();
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    if (s_swd_parked && now - s_swd_park_started >= swd_park_ms * s_poll_ticks)
        s_swd_parked = false;
    set_port(s_voltage.matched && !probex_usb_protocol_reset_pending() &&
             (s_debug || s_reset || s_cdc_open || s_swd_parked));
    if (!deferred)
        probex_pal_usb_irq_unlock(irq);
    const bool lost = s_voltage_lost;
    s_voltage_lost = false;
    return lost;
}

bool hslink_port_ready(void)
{
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    return s_port_enabled && now - s_port_started >= s_poll_ticks;
}

bool probex_board_get_voltage_status(probex_board_voltage_status_t *out)
{
    if (!out)
        return false;
    *out = s_voltage;
    out->port_enabled = s_port_enabled;
    return true;
}

probex_status_led_state_t hslink_get_status_led_state(void)
{
    if (!probex_usb_is_configured())
        return PROBEX_STATUS_LED_OFF;
    if (s_voltage.matched)
        return PROBEX_STATUS_LED_READY;
    if (!s_adc_ready || s_unmatched_samples >= voltage_error_samples)
        return PROBEX_STATUS_LED_ERROR;
    return PROBEX_STATUS_LED_WAIT_TARGET;
}

probex_voltage_preset_t probex_board_get_voltage_preset(void)
{
    return s_voltage_preset;
}

probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    if (preset > PROBEX_VOLTAGE_AUTO)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if ((PROBER_BOARD_VTREF_PRESET_MASK & (1U << preset)) == 0U || !s_adc_ready)
        return PROBER_STATUS_UNAVAILABLE;

    *reconnect = false;
    if (preset == s_voltage_preset && !s_power_fault)
        return PROBER_STATUS_OK;

    const uint32_t irq = probex_pal_usb_irq_lock();
    if (probex_usb_protocol_reset_pending()) {
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_CANCELLED;
    }
    *reconnect = s_port_enabled;
    hslink_io_emergency_disable();
    s_voltage.matched = false;
    s_stable_samples = 0U;
    s_unmatched_samples = 0U;
    s_loss_samples = 0U;
    s_power_fault = false;
    s_power_settle = s_revision->tvcc_out_adc ? power_settle_samples : 0U;
    if (s_adc_state == voltage_pending)
        s_adc_state = voltage_discard;
    s_last_sample = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    s_voltage_preset = preset;
    if (preset != PROBEX_VOLTAGE_AUTO)
        setpoint(s_voltage_presets[preset].nominal_mv);
    else if (s_voltage.valid)
        setpoint(s_voltage.vref_mv);
    probex_pal_usb_irq_unlock(irq);
    return PROBER_STATUS_OK;
}

bool hslink_debug_enable(void)
{
    if (!s_voltage.matched || probex_usb_protocol_reset_pending())
        return false;
    s_swd_parked = false;
    s_debug = true;
    set_port(true);
    return true;
}

PROBER_DEBUG_RAMFUNC
bool hslink_debug_active(void)
{
    return s_debug;
}

PROBER_DEBUG_RAMFUNC
bool hslink_debug_check_voltage(void)
{
    sample_voltage();
    return s_debug;
}

void hslink_debug_release(void)
{
    s_debug = false;
    hslink_swdio_drive(false);
    hslink_swd_clear_park();
}

void hslink_swd_park(void)
{
    s_debug = false;
    hslink_swdio_drive(false);
    s_swd_park_started = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    s_swd_parked = true;
}

void hslink_swd_clear_park(void)
{
    s_swd_parked = false;
    if (!s_debug && !s_reset && !s_cdc_open)
        set_port(false);
}

void hslink_io_emergency_disable(void)
{
    s_debug = false;
    set_port(false);
    set_power(false);
    s_reset = false;
    gpio_write_pin(HPM_FGPIO, GPIO_DO_GPIOB, HSLINK_SRST_PIN, srst_level(false));
    hslink_debug_release();
}

bool hslink_target_reset(uint8_t operation, bool *asserted)
{
    if (operation == 1U && (!s_voltage.matched || probex_usb_protocol_reset_pending()))
        return false;
    if (operation != 0U) {
        s_reset = operation == 1U;
        gpio_write_pin(HPM_FGPIO, GPIO_DO_GPIOB, HSLINK_SRST_PIN, srst_level(s_reset));
        set_port(s_voltage.matched && !probex_usb_protocol_reset_pending() &&
                 (s_debug || s_reset || s_cdc_open || s_swd_parked));
    }
    *asserted = s_reset;
    return true;
}

/* Verified against the published HSLink Pro 2.4.0 Bootloader image. */
__attribute__((section(".hslink_boot_state"), used))
static volatile struct {
    uint32_t magic;
    uint8_t flags;
    uint8_t version[6];
} s_boot_state;

bool hslink_uf2_boot_available(void)
{
    return s_boot_state.magic == UINT32_C(0xB7B7B7B7);
}

void hslink_mark_boot_success(void)
{
    if (hslink_uf2_boot_available()) {
        s_boot_state.flags &= (uint8_t)~0x0eU;
        l1c_dc_writeback((uint32_t)(uintptr_t)&s_boot_state, HPM_L1C_CACHELINE_SIZE);
    }
}

_Noreturn void hslink_reset_to_uf2(void)
{
    api_boot_arg_t boot_arg = { .U = 0U };
    boot_arg.tag = API_BOOT_TAG;
    boot_arg.src = API_BOOT_SRC_PRIMARY;
    boot_arg.peripheral = API_BOOT_PERIPH_AUTO;

    disable_global_irq(CSR_MSTATUS_MIE_MASK | CSR_MSTATUS_UIE_MASK);
    hslink_io_emergency_disable();
    /* The loader reads keep_bootloader from retained SRAM after primary boot. */
    s_boot_state.flags |= 1U;
    l1c_dc_writeback((uint32_t)(uintptr_t)&s_boot_state, HPM_L1C_CACHELINE_SIZE);
    l1c_dc_invalidate_all();
    l1c_dc_disable();
    fencei();
    (void)rom_enter_bootloader(&boot_arg);

    ppor_sw_reset(HPM_PPOR, 1000U);
    for (;;) {
        __asm__ volatile("wfi");
    }
}
