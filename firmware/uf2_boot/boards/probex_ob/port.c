/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "port.h"

#include "board.h"
#include "hpm_gpio_drv.h"

bool uf2_boot_ota_requested(void)
{
    HPM_IOC->PAD[IOC_PAD_PA10].FUNC_CTL = IOC_PA10_FUNC_CTL_GPIO_A_10;
    gpio_set_pin_input(HPM_GPIO0, GPIO_DI_GPIOA, 10U);

    /* Preserve the factory PA10 vote. More than six low samples allow
     * an application boot, and holding OTA selects the loader. */
    unsigned low_samples = 0U;
    for (unsigned i = 0U; i < 10U; ++i) {
        low_samples += gpio_read_pin(HPM_GPIO0, GPIO_DI_GPIOA, 10U) == 0U;
        board_delay_ms(10U);
    }
    return low_samples <= 6U;
}

void uf2_boot_init_usb(void)
{
    board_init_usb(HPM_USB0);
}
