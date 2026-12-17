// SPDX-License-Identifier: BSD-3-Clause
#include "port.h"
#include "board.h"

/* The SDK's EVK console and button share pins with J103. Leave them idle. */
void __wrap_uf2_board_init(void)
{
    board_init_usb_dp_dm_pins();
    board_init_clock();
    board_init_pmp();
}

bool uf2_boot_ota_requested(void)
{
    /* PA09 is TDO and the PA10 DFU strap is unpopulated. */
    return false;
}

void uf2_boot_init_usb(void)
{
    board_init_usb(HPM_USB0);
}

/* TinyUF2 logs every sector via printf. There is no console on this board. */
int __wrap_printf(const char *format, ...)
{
    (void)format;
    return 0;
}
