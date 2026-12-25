/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Clean ChipIdea USB0 DCD integration for AG32 (zero CherryUSB source patching).
 */
#include "alta.h"
#include "probex_usb.h"
#include "usbd_core.h"

void usb_dc_low_level_init(uint8_t busid)
{
    (void)busid;
    SYS_EnableAHBClock(AHB_MASK_USB0);
    INT_EnableIRQ(USB0_IRQn, PLIC_MAX_PRIORITY);
}

void usb_dc_low_level_deinit(uint8_t busid)
{
    (void)busid;
    INT_DisableIRQ(USB0_IRQn);
}

void USB0_isr(void)
{
    /* USBSTS bit 6 (URI) = ChipIdea USB Bus Reset Received. */
    const bool bus_reset = ((USB0->USBSTS & (1UL << 6)) != 0U);
    USBD_IRQHandler(0);
    if (bus_reset) {
        /* ChipIdea IRQ handler has flushed all endpoints; notify ProbeX USB core. */
        probex_usb_on_hw_bus_reset();
    }
}
