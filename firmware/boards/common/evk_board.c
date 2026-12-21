/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_common.h"
#include "board_pins_evk.h"
#include "debug_transport.h"
#include "lite_debug_clocks.h"
#include "spi0_dma.h"

#include "board.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_pllctlv2_drv.h"

extern const probex_paced_stream_t probex_lite_paced_stream;

static const probex_board_info_t s_board_info = {
    .cpu_clock_hz = PROBER_BOARD_CPU_CLOCK_HZ,
    .jtag_max_clock_hz = PROBER_BOARD_JTAG_MAX_CLOCK_HZ,
    .arm_jtag_max_clock_hz = PROBEX_ARM_JTAG_MAX_HZ,
    .swd_max_clock_hz = PROBEX_SWD_BURST_MAX_HZ,
    .cjtag_max_clock_hz = PROBER_BOARD_CJTAG_MAX_CLOCK_HZ,
    .swd_clock_bitmap_word0 = LITE_DEBUG_CLOCK_BITMAP,
    .swd_clock_bitmap_word1 = 0U,
    .swd_clock_bitmap_word2 = 0U,
    .swd_clock_bitmap_word3 = ARM_DEBUG_SUB_MHZ_BITMAP_WORD3,
    .arm_jtag_clock_bitmap_word0 = LITE_DEBUG_CLOCK_BITMAP,
    .arm_jtag_clock_bitmap_word1 = 0U,
    .arm_jtag_clock_bitmap_word2 = 0U,
    .arm_jtag_clock_bitmap_word3 = ARM_DEBUG_SUB_MHZ_BITMAP_WORD3,
    .vtref_default_preset = PROBEX_VOLTAGE_3V3,
    .vtref_preset_mask = (1U << PROBEX_VOLTAGE_3V3),
    .vtref_min_mv = 3000U,
    .vtref_max_mv = 3600U,
    .evk_jtag_acceleration = true,
    .status_led_supported = false,
    .vtref_measurement_supported = false,
    .vtref_loss_detection_supported = false,
    .vtref_status_supported = false,
    .vtref_config_supported = false,
    .target_reset_supported = false,
    .target_reset_owns_all_debug_pins = false,
    .cjtag_supported = true,
    .wch_transports_supported = true,
    .arm_core_banked_reads = true,
    .swd_burst_irq_safe = true,
    .paced_word_stream_short = true,
    .paced_stream = &probex_lite_paced_stream,
};

const probex_board_info_t *probex_board_info(void)
{
    return &s_board_info;
}

static void evk_cdc_uart_init_pins_and_clock(void)
{
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_TX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_TX_FUNC;
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_RX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_RX_FUNC;
#ifdef PROBEX_EVK_EXTERNAL_QSPI
    clock_add_to_group(PROBER_BOARD_CDC_UART_CLOCK, 0U);
#else
    (void)board_init_uart_clock(PROBER_BOARD_CDC_UART_BASE);
#endif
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
    .init_pins_and_clock = evk_cdc_uart_init_pins_and_clock,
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

void evk_board_common_init(bool reclock_pll0_720m)
{
    board_init_usb_dp_dm_pins();
    board_init_clock();
    if (reclock_pll0_720m) {
        /* Switch CPU0 away from PLL0 before matching HPM5301EVK's 720 MHz PLL0. */
        sysctl_config_cpu0_domain_clock(HPM_SYSCTL, clock_source_osc0_clk0, 1, 1);
        pllctlv2_init_pll_with_freq(HPM_PLLCTLV2, pllctlv2_pll0, 720000000U);
    }
    /* Match 360 MHz CPU / 180 MHz AHB required by FGPIO/cJTAG/WCH cycle kernels. */
    sysctl_config_cpu0_domain_clock(HPM_SYSCTL, clock_source_pll0_clk0, 2, 2);
    clock_update_core_clock();
    board_init_pmp();
}

bool probex_board_poll(bool cdc_open)
{
    (void)cdc_open;
    probex_spi_poll();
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

#if PROBEX_ENABLE_ARM
bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    if (select & 2U) {
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, (output >> 1U) & 1U);
        if (!jtag)
            gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN);
    }
    if (select & 4U)
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN, (output >> 2U) & 1U);
    if (select & 1U) {
        if ((output & 1U) && (select & 6U))
            board_delay_us(1U);
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, output & 1U);
        board_delay_us(1U);
    }
    *sample = gpio_read_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN) |
        (gpio_read_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN) << 1U);
    if (jtag) {
        *sample |= (gpio_read_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN) << 2U) |
            (gpio_read_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDO_PORT, PROBER_JTAG_TDO_PIN) << 3U);
    }
    return true;
}
#endif

bool probex_board_debug_pins_acquire(uint32_t clock_hz)
{
    (void)clock_hz;

    PROBER_BOARD_DEBUG_GPIO_ROUTE_INIT();
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, 0U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, 1U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN, 1U);

    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDO_PORT, PROBER_JTAG_TDO_PIN);
    PROBER_BOARD_DEBUG_PINMUX_INIT();

    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL = PROBER_BOARD_JTAG_TCK_PAD_CTL_ACTIVE;
    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_ACTIVE;
    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_ACTIVE;

    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN);
    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
    return true;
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
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
}

void probex_board_debug_pins_release(void)
{
    if (probex_wire_arm_jtag_active()) {
        probex_wire_arm_jtag_stop();
        return;
    }
    probex_board_debug_pins_park();
    probex_board_debug_pins_emergency_disable();

    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL = PROBER_BOARD_JTAG_TCK_PAD_CTL_IDLE;
    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TMS_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_IDLE;
    PROBER_BOARD_JTAG_PAD_CONTROLLER->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_IDLE;
}

bool probex_board_arm_jtag_rate_supported(uint32_t hz)
{
    return hz <= PROBEX_ARM_JTAG_MAX_HZ && probex_swd_rate_supported(hz);
}
