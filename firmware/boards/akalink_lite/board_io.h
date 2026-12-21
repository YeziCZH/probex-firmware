/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_AKALINK_LITE_BOARD_IO_H
#define PROBEX_AKALINK_LITE_BOARD_IO_H

#include <stdbool.h>
#include <stdint.h>

#include "board_hal.h"
#include "board_pins.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"

#define AKALINK_GPIO_A_DO (HPM_FGPIO->DO[GPIO_DO_GPIOA])
#define AKALINK_GPIO_A_OE (HPM_FGPIO->OE[GPIO_DO_GPIOA])
#define AKALINK_GPIO_A_DI (HPM_FGPIO->DI[GPIO_DI_GPIOA])

#define AKALINK_TMS_MASK (1UL << PROBER_JTAG_TMS_PIN)
#define AKALINK_SWDIO_DIR_MASK (1UL << 30U)

static inline __attribute__((always_inline)) void akalink_wait_cycles(uint32_t cycles)
{
    const uint32_t start = read_csr(CSR_MCYCLE);
    while ((uint32_t)(read_csr(CSR_MCYCLE) - start) < cycles) {
    }
}

static inline __attribute__((always_inline)) void akalink_pa28_set(bool high)
{
    if (high) {
        AKALINK_GPIO_A_DO.SET = AKALINK_TMS_MASK;
    } else {
        AKALINK_GPIO_A_DO.CLEAR = AKALINK_TMS_MASK;
    }
}

/* PA30 drives the SN74LVC1T45 direction pin for PA28: high = A->B. */
static inline __attribute__((always_inline)) void akalink_pa28_enable(void)
{
    AKALINK_GPIO_A_DO.SET = AKALINK_SWDIO_DIR_MASK;
    akalink_wait_cycles(4U);
    AKALINK_GPIO_A_OE.SET = AKALINK_TMS_MASK;
}

static inline __attribute__((always_inline)) void akalink_pa28_disable(void)
{
    AKALINK_GPIO_A_OE.CLEAR = AKALINK_TMS_MASK;
    AKALINK_GPIO_A_DO.CLEAR = AKALINK_SWDIO_DIR_MASK;
}

static inline __attribute__((always_inline)) void akalink_pa28_drive(bool drive, bool high)
{
    if (drive) {
        akalink_pa28_set(high);
        akalink_pa28_enable();
    } else {
        akalink_pa28_disable();
    }
}

void akalink_io_init(void);
bool akalink_io_poll(bool cdc_open);
bool akalink_io_voltage_matched(void);
bool akalink_io_get_voltage_status(probex_board_voltage_status_t *out);
probex_status_t akalink_io_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect);
bool akalink_io_target_reset(uint8_t operation, bool *asserted);
void akalink_io_target_reset_release(void);
bool akalink_io_led_init(void);
/** @return Current USB and target voltage state for the status LEDs. */
probex_status_led_state_t akalink_io_led_state(void);
void akalink_io_led_poll(probex_status_led_state_t state);
void akalink_io_cdc_uart_init_pins_and_clock(void);
bool akalink_io_uart_available(void);
bool akalink_io_debug_acquire(bool drive_bus, bool two_wire);
bool akalink_io_debug_active(void);
void akalink_io_debug_park(void);
void akalink_io_swd_park(void);
void akalink_io_clear_park(void);
void akalink_io_debug_emergency_disable(void);
void akalink_io_debug_release(void);
bool akalink_io_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample);

#endif
