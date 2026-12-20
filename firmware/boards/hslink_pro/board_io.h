/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HSLINK_BOARD_IO_H
#define PROBEX_HSLINK_BOARD_IO_H

#include <stdbool.h>
#include <stdint.h>

#include "board_hal.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "scan_clocks.h"
#include "revision.h"

/** Change the SWDIO/TMS converter direction without overlapping local drivers.
 * @param[in] drive True to drive the target, false to sample it.
 */
static inline __attribute__((always_inline)) void hslink_swdio_direction(bool drive)
{
    const uint32_t data = 1UL << HSLINK_TMS_PIN;
    const uint32_t direction = 1UL << HSLINK_SWDIO_DIR_PIN;
    if (drive) {
        HPM_FGPIO->DO[GPIO_DO_GPIOA].SET = direction;
        const uint32_t start = read_csr(CSR_MCYCLE);
        while (read_csr(CSR_MCYCLE) - start < 4U) {
        }
        HPM_FGPIO->OE[GPIO_DO_GPIOA].SET = data;
    } else {
        HPM_FGPIO->OE[GPIO_DO_GPIOA].CLEAR = data;
        HPM_FGPIO->DO[GPIO_DO_GPIOA].CLEAR = direction;
    }
}

void hslink_detect_hardware(void);
const hslink_revision_t *hslink_revision(void);
void hslink_io_init(void);
bool hslink_io_poll(bool cdc_open);
void hslink_mark_boot_success(void);
uint32_t hslink_hardware_version(void);
uint8_t hslink_get_status_led_brightness(void);
void hslink_set_status_led_brightness(uint8_t percent);
probex_status_led_state_t hslink_get_status_led_state(void);
bool hslink_uf2_boot_available(void);
_Noreturn void hslink_reset_to_uf2(void);
void hslink_swdio_drive(bool drive);
bool hslink_debug_enable(void);
bool hslink_debug_pins_acquire(bool drive_swdio);
bool hslink_wch_pins_acquire(bool clocked);
void hslink_debug_release(void);
void hslink_swd_park(void);
void hslink_swd_clear_park(void);
void hslink_io_emergency_disable(void);
bool hslink_target_reset(uint8_t operation, bool *asserted);
bool hslink_debug_active(void);
bool hslink_debug_check_voltage(void);
bool hslink_port_ready(void);

#endif
