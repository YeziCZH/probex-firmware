/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_USB_CONFIG_H
#define PROBEX_USB_CONFIG_H

#ifdef PROBEX_USB_IRQ_IN_ILM
#include <stdint.h>

/* The declaration also places the SDK's definition, including its inline
 * endpoint copies, in the port's executable ILM section. */
void USBD_IRQHandler(uint8_t busid) __attribute__((section(".fast")));
#endif

/* Keep the SDK or port CherryUSB defaults, while forcing silent product logging. */
#ifdef PROBEX_USB_PORT_CONFIG_HEADER
#include PROBEX_USB_PORT_CONFIG_HEADER
#else
#include_next "usb_config.h"
#endif

#undef CONFIG_USB_PRINTF
#define CONFIG_USB_PRINTF(...) ((void)0)

#undef CONFIG_USB_DBG_LEVEL
#define CONFIG_USB_DBG_LEVEL 0

#endif /* PROBEX_USB_CONFIG_H */
