/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "port.h"

#include "board_api.h"

bool uf2_boot_ota_requested(void)
{
    /* The EVKs use PA09 low to request DFU. The SDK vote reports boot-high. */
    return !uf2_board_enter_bootloader();
}

void uf2_boot_init_usb(void)
{
    board_init_usb(HPM_USB0);
}
