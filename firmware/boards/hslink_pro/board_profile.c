/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_common.h"
#include "board_io.h"
#include "board_pins.h"
#include "scan.h"
#ifdef PROBEX_ENABLE_SPI0_DMA
#include "spi0_dma.h"
#endif

#include "board.h"
#include "hpm_clock_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_interrupt.h"
#include "probex_pal.h"
#include "probex_usb.h"
#include "scan_overlay.h"
#include "wch_clocks.h"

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
    .vtref_default_preset = PROBER_BOARD_VTREF_DEFAULT_PRESET,
    .vtref_preset_mask = PROBER_BOARD_VTREF_PRESET_MASK,
    .vtref_min_mv = PROBER_BOARD_VTREF_MIN_MV,
    .vtref_max_mv = PROBER_BOARD_VTREF_MAX_MV,
    .evk_jtag_acceleration = false,
    .status_led_supported = true,
    .vtref_measurement_supported = true,
    .vtref_loss_detection_supported = true,
    .vtref_status_supported = true,
    .vtref_config_supported = true,
    .target_reset_supported = true,
    .target_reset_owns_all_debug_pins = true,
    .cjtag_supported = true,
    .wch_transports_supported = true,
    .arm_core_banked_reads = true,
    .swd_burst_irq_safe = true,
    .finish_swd_memory = hslink_swd_finish_memory,
    .paced_jtag_word_batch = true,
    .paced_stream = &hslink_paced_stream,
    .hardware_version = hslink_hardware_version,
    .get_status_led_brightness = hslink_get_status_led_brightness,
    .set_status_led_brightness = hslink_set_status_led_brightness,
    .get_status_led_state = hslink_get_status_led_state,
};

static void hslink_cdc_uart_init_pins_and_clock(void)
{
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_TX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_TX_FUNC;
    HPM_IOC->PAD[PROBER_BOARD_CDC_UART_RX_PAD].FUNC_CTL = PROBER_BOARD_CDC_UART_RX_FUNC;
    clock_set_source_divider(clock_uart2, clk_src_pll1_clk0, 8U);
    clock_add_to_group(clock_uart2, 0U);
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
    .init_pins_and_clock = hslink_cdc_uart_init_pins_and_clock,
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

const probex_board_info_t *probex_board_info(void)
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
    hslink_detect_hardware();
    hslink_io_init();
}

void probex_board_mark_boot_success(void)
{
    hslink_mark_boot_success();
}

PROBER_DEBUG_RAMFUNC
bool probex_board_poll(bool cdc_open)
{
    if (hslink_io_poll(cdc_open))
        return true; /* Let session reset cancel the transfer on VTref loss. */
#ifdef PROBEX_ENABLE_SPI0_DMA
    probex_spi_poll();
#endif
    return false;
}

probex_status_t probex_board_bootloader_status(probex_bootloader_t destination)
{
    switch (destination) {
    case PROBEX_BOOTLOADER_ROM_ISP:
        return PROBER_STATUS_OK;
    case PROBEX_BOOTLOADER_UF2:
        return hslink_uf2_boot_available() ? PROBER_STATUS_OK : PROBER_STATUS_UNAVAILABLE;
    default:
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
}

probex_status_t probex_board_enter_bootloader(probex_bootloader_t destination)
{
    const probex_status_t status = probex_board_bootloader_status(destination);
    if (status != PROBER_STATUS_OK) {
        return status;
    }

    switch (destination) {
    case PROBEX_BOOTLOADER_ROM_ISP:
        probex_board_reset_to_rom_isp();
    case PROBEX_BOOTLOADER_UF2:
        hslink_reset_to_uf2();
    default:
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
}

const probex_board_uart_t *probex_board_cdc_uart(void)
{
    return &s_cdc_uart;
}

bool probex_board_cdc_tx_ready(bool cdc_open)
{
    return cdc_open && hslink_port_ready();
}

const probex_board_jtag_t *probex_board_jtag(void)
{
    return &s_jtag;
}

bool probex_board_voltage_matched_for_debug(void)
{
    probex_board_voltage_status_t status;
    return probex_board_get_voltage_status(&status) && status.matched;
}

bool probex_board_target_reset(uint8_t operation, bool *asserted)
{
    return hslink_target_reset(operation, asserted);
}

void probex_board_target_reset_release(void)
{
    bool asserted = false;
    (void)hslink_target_reset(2U, &asserted);
}

bool probex_board_debug_gpio_available(void)
{
    return true;
}

#if PROBEX_ENABLE_ARM
bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    if (!hslink_debug_active())
        return false;
    if (select & 2U) {
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, (output >> 1U) & 1U);
        if (!jtag)
            hslink_swdio_drive(true);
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

static bool hslink_enable_debug_pads(uint32_t irq)
{
    const bool enabled = hslink_debug_enable();
    if (!enabled)
        hslink_swdio_drive(false);
    probex_pal_usb_irq_unlock(irq);
    if (enabled && !hslink_port_ready())
        board_delay_us(1000U);
    return enabled && hslink_debug_check_voltage() && !probex_usb_protocol_reset_pending();
}

bool hslink_debug_pins_acquire(bool drive_swdio)
{
    const uint32_t irq = probex_pal_usb_irq_lock();
    if (!drive_swdio) {
        hslink_swdio_drive(false);
    }
    probex_board_debug_pins_park();
    /* SDI and cJTAG can leave clock or TDI configured as an input. */
    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
    gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TRST_PORT, PROBER_JTAG_TRST_PIN);
    if (drive_swdio) {
        hslink_swdio_drive(true);
    }
    return hslink_enable_debug_pads(irq);
}

bool hslink_wch_pins_acquire(bool clocked)
{
    const uint32_t irq = probex_pal_usb_irq_lock();
    hslink_swdio_drive(false);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TRST_PORT, PROBER_JTAG_TRST_PIN);
    /* SDI only uses SWIO. For RVSWD, set both latches to idle before driving. */
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, clocked);
    if (clocked)
        gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, 1U);
    return hslink_enable_debug_pads(irq);
}

void probex_board_debug_pins_park(void)
{
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TCK_PORT, PROBER_JTAG_TCK_PIN, 0U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_PIN, 1U);
    gpio_write_pin(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN, 1U);
}

void probex_board_debug_pins_clear_park(void)
{
    hslink_swd_clear_park();
}

PROBER_DEBUG_RAMFUNC
void probex_board_debug_pins_emergency_disable(void)
{
    hslink_io_emergency_disable();
    probex_wire_emergency_disable();
    probex_board_debug_pins_park();
}

void probex_board_debug_pins_release(void)
{
    probex_wire_arm_jtag_stop();
    probex_board_debug_pins_park();
    hslink_debug_release();
}
