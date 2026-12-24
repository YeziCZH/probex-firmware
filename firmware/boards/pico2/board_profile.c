// SPDX-License-Identifier: BSD-3-Clause
#include "board_hal.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "pico/bootrom.h"
#include "probex_build_info.h"
#include "probex_usb.h"
#ifdef PROBEX_ARM_WORKER
#include "arm_worker.h"
#endif

enum { RESET_PIN = 6 };
#define SCAN_MHZ_BITMAP (0x1fffU | (1U << 15) | (1U << 20) | (1U << 25) | (1U << 30))
static const probex_board_info_t info = {
    .cpu_clock_hz = 150000000,
    .jtag_max_clock_hz = PROBER_FIRMWARE_JTAG_MAX_HZ,
    .cjtag_max_clock_hz = PROBER_FIRMWARE_CJTAG_MAX_HZ,
    .cjtag_supported = true,
    .wch_transports_supported = true,
    .cjtag_dmi_41_variable_idle = true,
    .arm_jtag_max_clock_hz = PROBER_FIRMWARE_JTAG_MAX_HZ,
    .swd_max_clock_hz = 30000000,
    .swd_clock_bitmap_word0 = SCAN_MHZ_BITMAP,
    .arm_jtag_clock_bitmap_word0 = SCAN_MHZ_BITMAP,
    .swd_clock_bitmap_word3 = (1U << 5) | (1U << 11),
    .arm_jtag_clock_bitmap_word3 = (1U << 5) | (1U << 11),
    .target_reset_supported = true,
    .dmi_41_variable_idle = true,
    .arm_core_banked_reads = true,
    .swd_burst_irq_safe = true,
};

const probex_board_info_t *probex_board_info(void) { return &info; }

void probex_board_init(void)
{
    hard_assert(clock_get_hz(clk_sys) == info.cpu_clock_hz);
    gpio_init(RESET_PIN);
    gpio_disable_pulls(RESET_PIN);
    probex_board_debug_pins_release();
#ifdef PROBEX_ARM_WORKER
    arm_worker_init();
#endif
}

bool probex_board_target_reset(uint8_t op, bool *asserted)
{
    if (!asserted || op > 2 || (op == 1 && probex_usb_protocol_reset_pending()))
        return false;
    /* SIO latch stays low. The target supplies its own pull-up. */
    if (op) gpio_set_dir(RESET_PIN, op == 1);
    *asserted = gpio_is_dir_out(RESET_PIN);
    return true;
}

void probex_board_target_reset_release(void) { gpio_set_dir(RESET_PIN, GPIO_IN); }

probex_status_t probex_board_bootloader_status(probex_bootloader_t dest)
{
    return dest == PROBEX_BOOTLOADER_UF2 ? PROBER_STATUS_OK : PROBER_STATUS_UNAVAILABLE;
}

probex_status_t probex_board_enter_bootloader(probex_bootloader_t dest)
{
    if (dest != PROBEX_BOOTLOADER_UF2) return PROBER_STATUS_UNAVAILABLE;
    probex_board_debug_pins_emergency_disable();
    reset_usb_boot(0, 0);
    return PROBER_STATUS_IO_FAULT;
}

void probex_status_led_init(void)
{
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
}

void probex_status_led_poll(void) { gpio_put(PICO_DEFAULT_LED_PIN, probex_usb_is_configured()); }
void probex_board_debug_log(const char *text) { (void)text; }
void probex_board_mark_boot_success(void) {}
bool probex_board_poll(bool open) { (void)open; return false; }
bool probex_board_cdc_tx_ready(bool open) { return open; }
bool probex_board_debug_gpio_available(void) { return true; }
bool probex_board_voltage_matched_for_debug(void) { return true; }
bool probex_board_get_voltage_status(probex_board_voltage_status_t *out) { (void)out; return false; }
probex_voltage_preset_t probex_board_get_voltage_preset(void) { return PROBEX_VOLTAGE_3V3; }
probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    (void)preset;
    if (reconnect) *reconnect = false;
    return PROBER_STATUS_UNAVAILABLE;
}
