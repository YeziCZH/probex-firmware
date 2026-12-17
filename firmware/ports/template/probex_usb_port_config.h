/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_TEMPLATE_USB_PORT_CONFIG_H
#define PROBEX_TEMPLATE_USB_PORT_CONFIG_H

/* Set CONFIG_USB_HS if the target MCU has a High-Speed 480 Mbps controller. */
#define CONFIG_USB_DEVICE_FS
#define CONFIG_USB_ALIGN_SIZE            4
#define CONFIG_USBDEV_EP_NUM             8
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN 512

#define USB_NOCACHE_RAM_SECTION
#define CONFIG_USB_PRINTF(...) ((void)0)
#define CONFIG_USB_DBG_LEVEL    0
#define CONFIG_USBDEV_MAX_BUS   1

#endif /* PROBEX_TEMPLATE_USB_PORT_CONFIG_H */
