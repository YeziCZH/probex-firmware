/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_AG32_USB_PORT_CONFIG_H
#define PROBEX_AG32_USB_PORT_CONFIG_H

#ifndef PROBER_USB_MANUFACTURER
#define PROBER_USB_MANUFACTURER  "ProbeX"
#endif

#ifndef PROBER_USB_PRODUCT
#define PROBER_USB_PRODUCT       "ProbeX AG32 FPGA"
#endif

#ifndef PROBER_USB_SERIAL_PREFIX
#define PROBER_USB_SERIAL_PREFIX "PXAG-"
#endif

/* AG32 USB0 is a ChipIdea Full-Speed (12 Mbps) controller with 4 bidirectional
 * hardware endpoints (EP0..EP3) and 16 KiB single-qTD DMA. Pack all 5 ProbeX +
 * CDC-ACM endpoints into EP1..EP3 without altering Vendor EP 0x81 / 0x02:
 *   EP1 IN  (0x81): ProbeX WinUSB Bulk IN
 *   EP2 OUT (0x02): ProbeX WinUSB Bulk OUT
 *   EP2 IN  (0x82): CDC-ACM Interrupt IN
 *   EP3 IN  (0x83): CDC-ACM Bulk IN
 *   EP3 OUT (0x03): CDC-ACM Bulk OUT
 */
#define PROBER_USB_VENDOR_IN_EP          0x81U
#define PROBER_USB_VENDOR_OUT_EP         0x02U
#define PROBER_USB_CDC_INT_EP            0x82U
#define PROBER_USB_CDC_IN_EP             0x83U
#define PROBER_USB_CDC_OUT_EP            0x03U

#define CONFIG_USB_DEVICE_FS
#define CONFIG_USB_ALIGN_SIZE            4
#define CONFIG_USBDEV_EP_NUM             4
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN 512
#define CONFIG_USBDEV_MAX_BUS            1
#define CONFIG_USBDEV_ADVANCE_DESC

/* Keep USB DMA descriptors and packet buffers 4-byte aligned in internal SRAM. */
#define USB_NOCACHE_RAM_SECTION
#define CONFIG_USB_PRINTF(...)           ((void)0)
#define CONFIG_USB_DBG_LEVEL             0

#endif /* PROBEX_AG32_USB_PORT_CONFIG_H */
