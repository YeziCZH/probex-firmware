/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_USB_DEVICE_ILM_H
#define PROBEX_HPM_USB_DEVICE_ILM_H

#include "hpm_usb_device.h"

/* Included before the SDK C source so only endpoint submission moves to ILM. */
bool usb_device_edpt_xfer(usb_device_handle_t *handle, uint8_t ep_addr, uint8_t *buffer, uint32_t total_bytes)
    __attribute__((section(".fast.usb_device_edpt_xfer")));

#endif
