/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_CORTEX_M7_USB_PORT_CONFIG_H
#define PROBEX_CORTEX_M7_USB_PORT_CONFIG_H

#include "probex_pal.h"

/*
 * CherryUSB Device configuration for MIMXRT1011 USB_OTG1 High-Speed (480 Mbps).
 * Bulk DMA descriptors and endpoint staging buffers live in MPU Non-Cacheable
 * OCRAM (PROBER_NONCACHEABLE_BSS(32)); EP0 / descriptor buffers remain covered
 * by CherryUSB D-Cache clean/invalidate calls.
 */
#define CONFIG_USB_HS
#define CONFIG_USB_DCACHE_ENABLE
#define CONFIG_USB_ALIGN_SIZE            32
#define CONFIG_USBDEV_EP_NUM             8
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN 512

#define USB_NOCACHE_RAM_SECTION PROBER_NONCACHEABLE_BSS(32)
#define CONFIG_USB_PRINTF(...)  ((void)0)
#define CONFIG_USB_DBG_LEVEL    0

#ifndef CONFIG_USBDEV_MAX_BUS
#define CONFIG_USBDEV_MAX_BUS 1
#endif

#ifndef CONFIG_USBDEV_EP0_PRIO
#define CONFIG_USBDEV_EP0_PRIO 4
#endif

#ifndef CONFIG_USBDEV_EP0_STACKSIZE
#define CONFIG_USBDEV_EP0_STACKSIZE 2048
#endif

#endif /* PROBEX_CORTEX_M7_USB_PORT_CONFIG_H */
