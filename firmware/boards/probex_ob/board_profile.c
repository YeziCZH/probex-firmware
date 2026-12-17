/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_common.h"
#include "board_pins.h"
#include "jtag_scan.h"

#include "board.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "hpm_uart_clock.h"
#include "probex_usb.h"

_Static_assert(PROBER_BOARD_JTAG_MAX_CLOCK_HZ == 30000000U,
               "ProbeX OB must expose the qualified 30 MHz JTAG ceiling");
_Static_assert(PROBER_BOARD_CJTAG_MAX_CLOCK_HZ == 25000000U,
               "ProbeX OB cJTAG remains qualified at 25 MHz, not 30 MHz");

static const probex_board_info_t s_board_info = {
    .cpu_clock_hz = PROBER_BOARD_CPU_CLOCK_HZ,
    .jtag_max_clock_hz = PROBER_BOARD_JTAG_MAX_CLOCK_HZ,
    .arm_jtag_max_clock_hz = 0U,
    .swd_max_clock_hz = 0U,
    .cjtag_max_clock_hz = PROBER_BOARD_CJTAG_MAX_CLOCK_HZ,
    .swd_clock_bitmap_word0 = 0U,
    .swd_clock_bitmap_word1 = 0U,
    .swd_clock_bitmap_word2 = 0U,
    .swd_clock_bitmap_word3 = 0U,
    .arm_jtag_clock_bitmap_word0 = 0U,
    .arm_jtag_clock_bitmap_word1 = 0U,
    .arm_jtag_clock_bitmap_word2 = 0U,
    .vtref_default_preset = PROBER_BOARD_VTREF_DEFAULT_PRESET,
    .vtref_preset_mask = PROBER_BOARD_VTREF_PRESET_MASK,
    .vtref_min_mv = PROBER_BOARD_VTREF_MIN_MV,
    .vtref_max_mv = PROBER_BOARD_VTREF_MAX_MV,
    .evk_jtag_acceleration = false,
    .status_led_supported = false,
    .vtref_measurement_supported = false,
    .vtref_loss_detection_supported = false,
    .vtref_status_supported = false,
    .vtref_config_supported = false,
    .target_reset_supported = false,
    .target_reset_owns_all_debug_pins = false,
    .cjtag_supported = true,
    .wch_transports_supported = false,
    .swd_burst_irq_safe = false,
#ifdef PROBEX_OB_FGPIO_PACED
    .dmi_41_variable_idle = true,
    .cjtag_dmi_41_variable_idle = true,
    .paced_jtag_word_batch = true,
#endif
    .paced_word_stream_short = true,
    .paced_stream = &probex_ob_paced_stream,
};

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
};

static const debug_pad_t s_unused_debug_straps[] = {
    /* PB10 is cross-tied to PA26 on net PB10_CS.
     * PA27 (R84), PA28 (R85), PB14 (R96), PB15 (R87) are DNP on U12. */
    {IOC_PAD_PA26, GPIO_DI_GPIOA, 26U, 0U},
    {IOC_PAD_PA27, GPIO_DI_GPIOA, 27U, 0U},
    {IOC_PAD_PA28, GPIO_DI_GPIOA, 28U, 0U},
    {IOC_PAD_PB10, GPIO_DI_GPIOB, 10U, 0U},
    {IOC_PAD_PB14, GPIO_DI_GPIOB, 14U, 0U},
    {IOC_PAD_PB15, GPIO_DI_GPIOB, 15U, 0U},
};

static void gpio_route(uint8_t port, uint8_t pin, gpiom_gpio_t controller)
{
    gpiom_set_pin_controller(HPM_GPIOM, port, pin, controller);
    gpiom_enable_pin_visibility(HPM_GPIOM, port, pin, controller);
}

static uint32_t debug_pad_idle_ctl(uint8_t pad)
{
    uint32_t ctl = IOC_PAD_PAD_CTL_SR_SET(1U) | IOC_PAD_PAD_CTL_SPD_SET(3U) |
                   IOC_PAD_PAD_CTL_HYS_SET(1U);
    if (pad != PROBER_JTAG_TDO_PAD) {
        ctl |= IOC_PAD_PAD_CTL_PE_SET(1U);
        if (pad != PROBER_JTAG_TCK_PAD) {
            ctl |= IOC_PAD_PAD_CTL_PS_SET(1U);
        }
    }
    return ctl;
}

static uint32_t debug_pad_active_ctl(uint8_t pad)
{
    uint32_t ctl = debug_pad_idle_ctl(pad);
    if (pad != PROBER_JTAG_TDO_PAD) {
        ctl |= IOC_PAD_PAD_CTL_DS_SET(5U);
    }
    return ctl;
}

static void debug_pins_init(void)
{
    for (unsigned i = 0U; i < ARRAY_SIZE(s_unused_debug_straps); ++i) {
        const debug_pad_t *strap = &s_unused_debug_straps[i];
        gpio_set_pin_input(HPM_GPIO0, strap->port, strap->pin);
        gpio_route(strap->port, strap->pin, gpiom_soc_gpio0);
        HPM_IOC->PAD[strap->pad].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
    }

    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        gpio_route(pad->port, pad->pin, PROBER_JTAG_GPIOM_CONTROLLER);
        gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, pad->port, pad->pin);
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, pad->port, pad->pin, pad->level);
        HPM_IOC->PAD[pad->pad].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
        HPM_IOC->PAD[pad->pad].PAD_CTL = debug_pad_idle_ctl(pad->pad);
    }
}

static void ob_cdc_uart_init_pins_and_clock(void)
{
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_TX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_TX_FUNC;
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_RX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_RX_FUNC;
    clock_add_to_group(clock_uart2, 0U);
}

static hpm_stat_t ob_cdc_uart_set_baud_clock(uint32_t baudrate)
{
    static const clk_src_t sources[] = {
        clk_src_pll0_clk0, clk_src_pll0_clk1, clk_src_pll0_clk2, clk_src_osc24m,
    };
    return probex_hpm_select_uart_clock(clock_uart2, sources, sizeof(sources) / sizeof(sources[0]), baudrate);
}

static const probex_board_uart_t s_cdc_uart = {
    .instance_name = PROBER_BOARD_CDC_UART_INSTANCE_NAME,
    .base = PROBER_BOARD_CDC_UART_BASE,
    .clock_name = PROBER_BOARD_CDC_UART_CLOCK,
    .uart_irq = PROBER_BOARD_CDC_UART_IRQ,
    .tx = {
        .soc_pad_name = PROBER_BOARD_CDC_UART_TX_PAD_NAME,
        .signal_name = PROBER_BOARD_CDC_UART_TX_SIGNAL_NAME,
        .connector_name = PROBER_BOARD_CDC_UART_TX_CONNECTOR_NAME,
        .connector_pin = PROBER_BOARD_CDC_UART_TX_CONNECTOR_PIN,
    },
    .rx = {
        .soc_pad_name = PROBER_BOARD_CDC_UART_RX_PAD_NAME,
        .signal_name = PROBER_BOARD_CDC_UART_RX_SIGNAL_NAME,
        .connector_name = PROBER_BOARD_CDC_UART_RX_CONNECTOR_NAME,
        .connector_pin = PROBER_BOARD_CDC_UART_RX_CONNECTOR_PIN,
    },
    .rts_available = PROBER_BOARD_CDC_UART_RTS_AVAILABLE != 0,
    .dma = PROBER_BOARD_CDC_UART_DMA_CONTROLLER,
    .dmamux = PROBER_BOARD_CDC_UART_DMAMUX_CONTROLLER,
    .dma_irq = PROBER_BOARD_CDC_UART_DMA_IRQ,
    .dma_irq_priority = PROBER_BOARD_CDC_UART_DMA_IRQ_PRIORITY,
    .rx_dma_channel = PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL,
    .tx_dma_channel = PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL,
    .rx_dmamux_channel = PROBER_BOARD_CDC_UART_RX_DMAMUX_CHANNEL,
    .tx_dmamux_channel = PROBER_BOARD_CDC_UART_TX_DMAMUX_CHANNEL,
    .rx_dma_request = PROBER_BOARD_CDC_UART_RX_DMA_REQUEST,
    .tx_dma_request = PROBER_BOARD_CDC_UART_TX_DMA_REQUEST,
    .init_pins_and_clock = ob_cdc_uart_init_pins_and_clock,
    .set_baud_clock = ob_cdc_uart_set_baud_clock,
};

static const probex_board_jtag_t s_jtag = {
    .pad_group_name = PROBER_BOARD_JTAG_PAD_GROUP_NAME,
    .gpio_controller_name = PROBER_JTAG_GPIO_CTRL_NAME,
    .gpio = PROBER_JTAG_GPIO_CTRL,
    .tck = {
        .soc_pad_name = PROBER_JTAG_TCK_PAD_NAME,
        .native_signal_name = PROBER_JTAG_TCK_NATIVE_SIGNAL_NAME,
        .gpio_port = PROBER_JTAG_TCK_PORT,
        .gpio_pin = PROBER_JTAG_TCK_PIN,
        .direction = PROBER_BOARD_PIN_OUTPUT,
    },
    .tms = {
        .soc_pad_name = PROBER_JTAG_TMS_PAD_NAME,
        .native_signal_name = PROBER_JTAG_TMS_NATIVE_SIGNAL_NAME,
        .gpio_port = PROBER_JTAG_TMS_PORT,
        .gpio_pin = PROBER_JTAG_TMS_PIN,
        .direction = PROBER_BOARD_PIN_OUTPUT,
    },
    .tdi = {
        .soc_pad_name = PROBER_JTAG_TDI_PAD_NAME,
        .native_signal_name = PROBER_JTAG_TDI_NATIVE_SIGNAL_NAME,
        .gpio_port = PROBER_JTAG_TDI_PORT,
        .gpio_pin = PROBER_JTAG_TDI_PIN,
        .direction = PROBER_BOARD_PIN_OUTPUT,
    },
    .tdo = {
        .soc_pad_name = PROBER_JTAG_TDO_PAD_NAME,
        .native_signal_name = PROBER_JTAG_TDO_NATIVE_SIGNAL_NAME,
        .gpio_port = PROBER_JTAG_TDO_PORT,
        .gpio_pin = PROBER_JTAG_TDO_PIN,
        .direction = PROBER_BOARD_PIN_INPUT,
    },
    .trst = {
        .soc_pad_name = PROBER_JTAG_TRST_PAD_NAME,
        .native_signal_name = PROBER_JTAG_TRST_NATIVE_SIGNAL_NAME,
        .gpio_port = PROBER_JTAG_TRST_PORT,
        .gpio_pin = PROBER_JTAG_TRST_PIN,
        .direction = PROBER_BOARD_PIN_RESERVED,
    },
    .trst_implemented = false,
    .requires_external_isolation = PROBER_BOARD_JTAG_REQUIRES_ISOLATION != 0,
};

PROBER_DEBUG_RAMFUNC const probex_board_info_t *probex_board_info(void)
{
    return &s_board_info;
}

void probex_board_init(void)
{
    board_init_usb_dp_dm_pins();
    board_init_clock();
    sysctl_config_cpu0_domain_clock(HPM_SYSCTL, clock_source_pll0_clk0, 2, 2);
    clock_update_core_clock();
    board_init_pmp();
    debug_pins_init();
}

bool probex_board_poll(bool cdc_open)
{
    (void)cdc_open;
    return false;
}

const probex_board_uart_t *probex_board_cdc_uart(void)
{
    return &s_cdc_uart;
}

bool probex_board_cdc_tx_ready(bool cdc_open)
{
    (void)cdc_open;
    return true;
}

const probex_board_jtag_t *probex_board_jtag(void)
{
    return &s_jtag;
}

bool probex_board_get_voltage_status(probex_board_voltage_status_t *out)
{
    (void)out;
    return false;
}

probex_voltage_preset_t probex_board_get_voltage_preset(void)
{
    return probex_board_info()->vtref_default_preset;
}

probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    (void)preset;
    (void)reconnect;
    return PROBER_STATUS_UNAVAILABLE;
}

bool probex_board_voltage_matched_for_debug(void)
{
    return true;
}

bool probex_board_target_reset(uint8_t operation, bool *asserted)
{
    (void)operation;
    (void)asserted;
    return false;
}

void probex_board_target_reset_release(void) {}

bool probex_board_status_led_init(void)
{
    return false;
}

void probex_board_status_led_poll(probex_status_led_state_t state)
{
    (void)state;
}

bool probex_board_debug_gpio_available(void)
{
    return true;
}

bool probex_board_debug_pins_acquire(uint32_t clock_hz)
{
    (void)clock_hz;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    probex_board_debug_pins_park();
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        HPM_IOC->PAD[pad->pad].PAD_CTL = debug_pad_active_ctl(pad->pad);
        if (pad->pad == PROBER_JTAG_TDO_PAD) {
            gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, pad->port, pad->pin);
        } else {
            gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, pad->port, pad->pin);
        }
    }
    const bool ok = !probex_usb_protocol_reset_pending();
    probex_ob_scan_set_active(ok);
    restore_global_irq(irq);
    return ok;
}

void probex_board_debug_pins_park(void)
{
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, 0U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, 1U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN, 1U);
}

void probex_board_debug_pins_clear_park(void) {}

PROBER_DEBUG_RAMFUNC
void probex_board_debug_pins_emergency_disable(void)
{
    probex_wire_emergency_disable();
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, pad->port, pad->pin);
    }
}

void probex_board_debug_pins_release(void)
{
    probex_board_debug_pins_emergency_disable();
    for (unsigned i = 0U; i < ARRAY_SIZE(s_debug_pads); ++i) {
        const debug_pad_t *pad = &s_debug_pads[i];
        HPM_IOC->PAD[pad->pad].PAD_CTL = debug_pad_idle_ctl(pad->pad);
    }
}

bool probex_board_jtag_clock_supported(uint32_t hz)
{
    return probex_ob_jtag_rate_supported(hz);
}

void probex_board_jtag_get_supported_frequency_bitmap(uint32_t words[4])
{
    words[1] = 0U;
    words[2] = 0U;
    words[0] = PROBEX_OB_JTAG_CLOCK_BITMAP;
    words[3] = PROBEX_OB_JTAG_SUB_MHZ_BITMAP;
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_repeat(bool tms, bool tdi, size_t count, uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    (void)clock_hz;
    return probex_ob_jtag_repeat(tms, tdi, count);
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
    return probex_ob_jtag_dmi_full(tdi, tdo, additional_idle_cycles);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_bind_dmi_stream_backend(uint32_t clock_hz, jtag_dmi_stream_backend_t *backend)
{
    (void)clock_hz;
    if (backend == NULL) {
        return false;
    }
    *backend = (jtag_dmi_stream_backend_t){ 0 };
    return probex_ob_jtag_bind_dmi(backend);
}
