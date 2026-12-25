/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "port.h"

#include "board_api.h"

bool uf2_boot_ota_requested(void)
{
    /* The SDK votes for high. Lite requests DFU high, HPM5300EVK low. */
    return uf2_board_enter_bootloader() == (BOARD_BUTTON_PRESSED_VALUE != 0);
}

void uf2_boot_init_usb(void)
{
    board_init_usb(HPM_USB0);
}
