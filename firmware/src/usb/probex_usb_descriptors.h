/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBER_USB_DESCRIPTORS_H
#define PROBER_USB_DESCRIPTORS_H

#include "usbd_core.h"

/*
 * Complete descriptor set for the Prober WinUSB + CDC-ACM composite device.
 * VID, PID, strings, interfaces, and endpoint layout are defined in the
 * corresponding C file so enumeration policy stays separate from USB I/O.
 */
extern const struct usb_descriptor probex_usb_descriptor;
void probex_usb_init_identity(void);

#endif
