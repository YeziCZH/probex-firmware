/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_board_hw.h"
#include "board_io.h"

#include "hpm_clock_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_spi_drv.h"
#include "probex_pal_port.h"
#include "probex_protocol.h"

enum {
    rgb_pin = 7U,
    rgb_legacy_pin = 2U,
    rgb_spi_hz = 8000000U,
    rgb_frame_bytes = 32U,
};

static uint32_t s_grb_colors[PROBEX_STATUS_LED_ERROR + 1U];
static uint32_t s_rgb_color = UINT32_MAX;
static uint8_t s_rgb_brightness;
static bool s_rgb_transmitting;
static bool s_rgb_legacy;
static uint32_t s_rgb_zero_high;
static uint32_t s_rgb_one_high;
static uint32_t s_rgb_bit_cycles;

uint8_t hslink_get_status_led_brightness(void)
{
    return s_rgb_brightness;
}

void hslink_set_status_led_brightness(uint8_t percent)
{
    const uint32_t full = (255U * percent + 50U) / 100U;
    s_grb_colors[PROBEX_STATUS_LED_WAIT_TARGET] = (((full + 1U) / 2U) << 16U) | (full << 8U);
    s_grb_colors[PROBEX_STATUS_LED_READY] = full << 16U;
    s_grb_colors[PROBEX_STATUS_LED_ERROR] = full << 8U;
    s_rgb_brightness = percent;
}

static inline ATTR_ALWAYS_INLINE void rgb_wait_until(uint32_t deadline)
{
    while ((int32_t)(probex_pal_cycles32_now() - deadline) < 0) {
    }
}

static PROBER_DEBUG_RAMFUNC __attribute__((noinline)) void rgb_send_gpio(uint32_t grb)
{
    /* Legacy WS2812 bit-banging is the intentional exception: 1.25 us bit
     * cells require all interrupts off. v1.2+ uses SPI with no global lock. */
    const uint32_t irq = probex_pal_irq_lock();
    uint32_t edge = probex_pal_cycles32_now();
    for (uint32_t mask = 1U << 23U; mask != 0U; mask >>= 1U) {
        const uint32_t high = (grb & mask) != 0U ? s_rgb_one_high : s_rgb_zero_high;
        rgb_wait_until(edge);
        gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, rgb_legacy_pin, 1U);
        rgb_wait_until(edge + high);
        gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, rgb_legacy_pin, 0U);
        edge += s_rgb_bit_cycles;
    }
    probex_pal_irq_unlock(irq);
}

bool probex_board_status_led_init(void)
{
    /* CherryDAP uses PA02 for v1.0/v1.1 and PA07 for v1.2/v1.3. */
    const uint32_t revision = hslink_hardware_version() >> 8U;
    s_rgb_legacy = revision == 0x0100U || revision == 0x0101U;
    hslink_set_status_led_brightness(s_rgb_legacy ? 5U : 3U);
    if (s_rgb_legacy) {
        const uint32_t cpu_mhz = clock_get_frequency(clock_cpu0) / 1000000U;
        /* WS2812 bit cell: 1.25 us, with 340 ns or 870 ns high time. */
        s_rgb_zero_high = cpu_mhz * 340U / 1000U;
        s_rgb_one_high = cpu_mhz * 870U / 1000U;
        s_rgb_bit_cycles = cpu_mhz * 1250U / 1000U;
        gpiom_set_pin_controller(HPM_GPIOM, GPIO_DO_GPIOA, rgb_legacy_pin, gpiom_soc_gpio0);
        gpiom_enable_pin_visibility(HPM_GPIOM, GPIO_DO_GPIOA, rgb_legacy_pin, gpiom_soc_gpio0);
        gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, rgb_legacy_pin, 0U);
        HPM_IOC->PAD[IOC_PAD_PA02].FUNC_CTL = IOC_PA02_FUNC_CTL_GPIO_A_02;
        gpio_set_pin_output(HPM_GPIO0, GPIO_DO_GPIOA, rgb_legacy_pin);
        return true;
    }

    gpiom_set_pin_controller(HPM_GPIOM, GPIO_DO_GPIOA, rgb_pin, gpiom_soc_gpio0);
    gpiom_enable_pin_visibility(HPM_GPIOM, GPIO_DO_GPIOA, rgb_pin, gpiom_soc_gpio0);
    gpio_write_pin(HPM_GPIO0, GPIO_DO_GPIOA, rgb_pin, 0U);
    HPM_IOC->PAD[IOC_PAD_PA07].FUNC_CTL = IOC_PA07_FUNC_CTL_GPIO_A_07;
    gpio_set_pin_output(HPM_GPIO0, GPIO_DO_GPIOA, rgb_pin);
    HPM_IOC->PAD[IOC_PAD_PA07].PAD_CTL =
        (HPM_IOC->PAD[IOC_PAD_PA07].PAD_CTL & ~IOC_PAD_PAD_CTL_PS_MASK) | IOC_PAD_PAD_CTL_PE_MASK;

    clock_add_to_group(clock_spi0, 0U);
    if (clock_set_source_divider(clock_spi0, clk_src_pll0_clk0, 15U) != status_success)
        return false;

    spi_format_config_t format;
    spi_master_get_default_format_config(&format);
    format.common_config.data_len_in_bits = 8U;
    format.common_config.data_merge = true;
    format.common_config.cpol = spi_sclk_low_idle;
    format.common_config.cpha = spi_sclk_sampling_odd_clk_edges;
    spi_format_init(HPM_SPI0, &format);

    spi_timing_config_t timing;
    spi_master_get_default_timing_config(&timing);
    timing.master_config.clk_src_freq_in_hz = clock_get_frequency(clock_spi0);
    timing.master_config.sclk_freq_in_hz = rgb_spi_hz;
    if (timing.master_config.clk_src_freq_in_hz != 6U * rgb_spi_hz ||
        spi_master_timing_init(HPM_SPI0, &timing) != status_success ||
        spi_get_tx_fifo_size(HPM_SPI0) < rgb_frame_bytes / sizeof(uint32_t))
        return false;

    spi_control_config_t control = {0};
    spi_master_get_default_control_config(&control);
    return spi_control_init(HPM_SPI0, &control, rgb_frame_bytes, 0U) == status_success;
}

static void rgb_encode_frame(uint32_t grb, uint8_t frame[rgb_frame_bytes])
{
    uint32_t symbols = 0U;
    unsigned bits = 0U;
    unsigned byte = 1U;
    frame[0] = 0U;
    for (uint32_t mask = 1U << 23U; mask != 0U; mask >>= 1U) {
        /* At 8 MHz, send a 1.25 us cell high for 375 ns or 875 ns. */
        symbols = (symbols << 10U) | ((grb & mask) != 0U ? 0x3f8U : 0x380U);
        bits += 10U;
        while (bits >= 8U) {
            bits -= 8U;
            frame[byte++] = (uint8_t)(symbols >> bits);
        }
    }
    frame[byte] = 0U;
}

void probex_board_status_led_poll(probex_status_led_state_t state)
{
    if (s_rgb_transmitting) {
        if (!spi_is_active(HPM_SPI0)) {
            /* Hold DIN low until at least the next 1 ms poll. */
            HPM_IOC->PAD[IOC_PAD_PA07].FUNC_CTL = IOC_PA07_FUNC_CTL_GPIO_A_07;
            s_rgb_transmitting = false;
        }
        return;
    }

    const uint32_t color = s_grb_colors[state];
    if (color == s_rgb_color)
        return;

    if (s_rgb_legacy) {
        rgb_send_gpio(color);
        s_rgb_color = color;
        return;
    }

    uint8_t frame[rgb_frame_bytes];
    rgb_encode_frame(color, frame);
    /* The entire frame fits in the FIFO in 8-bit Data Merge mode. */
    for (unsigned i = 0U; i < sizeof(frame); i += sizeof(uint32_t))
        HPM_SPI0->DATA = probex_load_le32(frame + i);
    HPM_IOC->PAD[IOC_PAD_PA07].FUNC_CTL = IOC_PA07_FUNC_CTL_SPI0_MOSI;
    HPM_SPI0->CMD = 0xffU; /* Start write-only transfer with no command phase. */
    s_rgb_transmitting = true;
    s_rgb_color = color;
}
