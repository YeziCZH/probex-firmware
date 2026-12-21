/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_common.h"
#include "board_io.h"
#include "vtref.h"
#include "board_pins.h"

#include "board.h"
#include "hpm_clock_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "hpm_uart_clock.h"

static const probex_board_info_t s_board_info = {
    .cpu_clock_hz = PROBER_BOARD_CPU_CLOCK_HZ,
    .jtag_max_clock_hz = PROBER_BOARD_JTAG_MAX_CLOCK_HZ,
    .arm_jtag_max_clock_hz = HSLINK_JTAG_MAX_HZ,
    .swd_max_clock_hz = HSLINK_SWD_MAX_HZ,
    .cjtag_max_clock_hz = PROBER_BOARD_CJTAG_MAX_CLOCK_HZ,
    .swd_clock_bitmap_word0 = HSLINK_SWD_CLOCK_BITMAP,
    .swd_clock_bitmap_word1 = 0U,
    .swd_clock_bitmap_word2 = 0U,
    .swd_clock_bitmap_word3 = HSLINK_JTAG_SUB_MHZ_BITMAP_WORD3,
    .arm_jtag_clock_bitmap_word0 = HSLINK_JTAG_CLOCK_BITMAP,
    .arm_jtag_clock_bitmap_word1 = 0U,
    .arm_jtag_clock_bitmap_word2 = 0U,
    .arm_jtag_clock_bitmap_word3 = HSLINK_JTAG_SUB_MHZ_BITMAP_WORD3,
    /* J103.1 powers the target side directly. Auto is read-only. */
    .vtref_default_preset = PROBEX_VOLTAGE_AUTO,
    .vtref_preset_mask = (1U << PROBEX_VOLTAGE_AUTO),
    .vtref_min_mv = AKALINK_VTREF_MIN_MV,
    .vtref_max_mv = AKALINK_VTREF_MAX_MV,
    .evk_jtag_acceleration = false,
    .status_led_supported = true,
    .get_status_led_state = akalink_io_led_state,
    .vtref_measurement_supported = true,
    .vtref_loss_detection_supported = true,
    .vtref_status_supported = true,
    .vtref_config_supported = false,
    .target_reset_supported = true,
    .target_reset_owns_all_debug_pins = false,
    .jtag_trst_supported = false,
    .cjtag_supported = PROBEX_ENABLE_CJTAG != 0,
    .wch_transports_supported = true,
    .swd_burst_irq_safe = true,
    .arm_core_banked_reads = true,
    .finish_swd_memory = hslink_swd_finish_memory,
    .paced_jtag_word_batch = true,
    .paced_stream = &hslink_paced_stream,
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

static void akalink_cdc_uart_init_pins_and_clock(void)
{
    akalink_io_cdc_uart_init_pins_and_clock();
}

static hpm_stat_t akalink_cdc_uart_set_baud_clock(uint32_t baudrate)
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
    .init_pins_and_clock = akalink_cdc_uart_init_pins_and_clock,
    .set_baud_clock = akalink_cdc_uart_set_baud_clock,
};

const probex_board_info_t *probex_board_info(void)
{
    return &s_board_info;
}

void probex_board_init(void)
{
    board_init_usb_dp_dm_pins();
    board_init_clock();
    sysctl_config_cpu0_domain_clock(HPM_SYSCTL, clock_source_pll0_clk0, 2U, 2U);
    clock_update_core_clock();
    board_init_pmp();
    akalink_io_init();
}

bool probex_board_poll(bool cdc_open)
{
    return akalink_io_poll(cdc_open);
}

const probex_board_uart_t *probex_board_cdc_uart(void)
{
    return &s_cdc_uart;
}

bool probex_board_cdc_tx_ready(bool cdc_open)
{
    return cdc_open && akalink_io_uart_available();
}

const probex_board_jtag_t *probex_board_jtag(void)
{
    return &s_jtag;
}

bool probex_board_get_voltage_status(probex_board_voltage_status_t *out)
{
    return akalink_io_get_voltage_status(out);
}

probex_voltage_preset_t probex_board_get_voltage_preset(void)
{
    return PROBEX_VOLTAGE_AUTO;
}

probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    return akalink_io_set_voltage_preset(preset, reconnect);
}

bool probex_board_voltage_matched_for_debug(void)
{
    return akalink_io_voltage_matched();
}

bool probex_board_target_reset(uint8_t operation, bool *asserted)
{
    return akalink_io_target_reset(operation, asserted);
}

void probex_board_target_reset_release(void)
{
    akalink_io_target_reset_release();
}

bool probex_board_status_led_init(void)
{
    return akalink_io_led_init();
}

void probex_board_status_led_poll(probex_status_led_state_t state)
{
    akalink_io_led_poll(state);
}
