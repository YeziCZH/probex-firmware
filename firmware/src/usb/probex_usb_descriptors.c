/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_usb_descriptors.h"

#include <stddef.h>
#include <stdint.h>

#include "probex_memory.h"
#include "probex_pal.h"
#include "probex_usb.h"
#include "usbd_cdc_acm.h"

#define PROBER_WINUSB_VENDOR_CODE 0x17U
#define PROBER_USB_TYPE_OB        1U
#define PROBER_USB_TYPE_LITE      2U

#ifndef PROBER_USB_TYPE
#define PROBER_USB_TYPE           PROBER_USB_TYPE_LITE
#endif

#if PROBER_USB_TYPE == PROBER_USB_TYPE_OB
#define PROBER_USB_DEFAULT_PRODUCT       "ProbeX OB"
#define PROBER_USB_DEFAULT_SERIAL_PREFIX "PXOB-"
#elif PROBER_USB_TYPE == PROBER_USB_TYPE_LITE
#define PROBER_USB_DEFAULT_PRODUCT       "ProbeX Lite"
#define PROBER_USB_DEFAULT_SERIAL_PREFIX "PXLITE-"
#else
#error "Unsupported PROBER_USB_TYPE; expected OB or LITE"
#endif

#ifndef PROBER_USB_VID
#define PROBER_USB_VID            0x34B7U /* HPMicro; prototype use only */
#endif
#ifndef PROBER_USB_PID
#define PROBER_USB_PID            0x8003U
#endif
#ifndef PROBER_USB_MAX_POWER_MA
#define PROBER_USB_MAX_POWER_MA   200U
#endif
#ifndef PROBER_USB_MANUFACTURER
#define PROBER_USB_MANUFACTURER   "HPMicro"
#endif
#ifndef PROBER_USB_PRODUCT
#define PROBER_USB_PRODUCT        PROBER_USB_DEFAULT_PRODUCT
#endif
#ifndef PROBER_USB_SERIAL_PREFIX
#define PROBER_USB_SERIAL_PREFIX  PROBER_USB_DEFAULT_SERIAL_PREFIX
#endif
#ifndef PROBER_USB_VENDOR_INTERFACE_NAME
#define PROBER_USB_VENDOR_INTERFACE_NAME "ProbeX WinUSB Tunnel"
#endif
#ifndef PROBER_USB_CDC_INTERFACE_NAME
#define PROBER_USB_CDC_INTERFACE_NAME    "ProbeX Target UART"
#endif
#define PROBER_USB_INTERFACE_NUM  3U
#define PROBER_USB_CONFIG_SIZE    (9U + 9U + 7U + 7U + CDC_ACM_DESCRIPTOR_LEN)
#define PROBER_USB_PACKET_SIZE_HS 512U
#define PROBER_USB_PACKET_SIZE_FS 64U

static const uint8_t s_ms_os_20_descriptor[] = {
    USB_MSOSV2_COMP_ID_SET_HEADER_DESCRIPTOR_INIT(WINUSB_DESCRIPTOR_SET_HEADER_SIZE + USB_MSOSV2_COMP_ID_FUNCTION_WINUSB_MULTI_DESCRIPTOR_LEN),
    USB_MSOSV2_COMP_ID_FUNCTION_WINUSB_MULTI_DESCRIPTOR_INIT(0x00),
};

static const uint8_t s_bos_descriptor_data[] = {
    USB_BOS_HEADER_DESCRIPTOR_INIT(5 + USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_LEN, 1),
    USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_INIT(PROBER_WINUSB_VENDOR_CODE, sizeof(s_ms_os_20_descriptor)),
};

static const struct usb_msosv2_descriptor s_msosv2_descriptor = {
    .vendor_code = PROBER_WINUSB_VENDOR_CODE,
    .compat_id = s_ms_os_20_descriptor,
    .compat_id_len = sizeof(s_ms_os_20_descriptor),
};

static const struct usb_bos_descriptor s_bos_descriptor = {
    .string = s_bos_descriptor_data,
    .string_len = sizeof(s_bos_descriptor_data),
};

static const uint8_t s_device_descriptor_template[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0xEF, 0x02, 0x01, PROBER_USB_VID, PROBER_USB_PID, 0x0001, 0x01),
};
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX static uint8_t s_device_descriptor[sizeof(s_device_descriptor_template)];

static const uint8_t s_config_descriptor_hs[] = {
    USB_CONFIG_DESCRIPTOR_INIT(PROBER_USB_CONFIG_SIZE, PROBER_USB_INTERFACE_NUM, 0x01, USB_CONFIG_BUS_POWERED, PROBER_USB_MAX_POWER_MA),
    USB_INTERFACE_DESCRIPTOR_INIT(0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x04),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_OUT_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_HS, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_IN_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_HS, 0x00),
    CDC_ACM_DESCRIPTOR_INIT(0x01, PROBER_USB_CDC_INT_EP, PROBER_USB_CDC_OUT_EP, PROBER_USB_CDC_IN_EP, PROBER_USB_PACKET_SIZE_HS, 0x05),
};

static const uint8_t s_config_descriptor_fs[] = {
    USB_CONFIG_DESCRIPTOR_INIT(PROBER_USB_CONFIG_SIZE, PROBER_USB_INTERFACE_NUM, 0x01, USB_CONFIG_BUS_POWERED, PROBER_USB_MAX_POWER_MA),
    USB_INTERFACE_DESCRIPTOR_INIT(0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x04),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_OUT_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_FS, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_IN_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_FS, 0x00),
    CDC_ACM_DESCRIPTOR_INIT(0x01, PROBER_USB_CDC_INT_EP, PROBER_USB_CDC_OUT_EP, PROBER_USB_CDC_IN_EP, PROBER_USB_PACKET_SIZE_FS, 0x05),
};

static const uint8_t s_device_qualifier_descriptor[] = {
    USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_0, 0xEF, 0x02, 0x01, 0x01),
};

static const uint8_t s_other_speed_descriptor_hs[] = {
    USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT(PROBER_USB_CONFIG_SIZE, PROBER_USB_INTERFACE_NUM, 0x01, USB_CONFIG_BUS_POWERED, PROBER_USB_MAX_POWER_MA),
    USB_INTERFACE_DESCRIPTOR_INIT(0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x04),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_OUT_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_FS, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_IN_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_FS, 0x00),
    CDC_ACM_DESCRIPTOR_INIT(0x01, PROBER_USB_CDC_INT_EP, PROBER_USB_CDC_OUT_EP, PROBER_USB_CDC_IN_EP, PROBER_USB_PACKET_SIZE_FS, 0x05),
};

static const uint8_t s_other_speed_descriptor_fs[] = {
    USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT(PROBER_USB_CONFIG_SIZE, PROBER_USB_INTERFACE_NUM, 0x01, USB_CONFIG_BUS_POWERED, PROBER_USB_MAX_POWER_MA),
    USB_INTERFACE_DESCRIPTOR_INIT(0x00, 0x00, 0x02, 0xFF, 0x00, 0x00, 0x04),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_OUT_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_HS, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(PROBER_USB_VENDOR_IN_EP, USB_ENDPOINT_TYPE_BULK, PROBER_USB_PACKET_SIZE_HS, 0x00),
    CDC_ACM_DESCRIPTOR_INIT(0x01, PROBER_USB_CDC_INT_EP, PROBER_USB_CDC_OUT_EP, PROBER_USB_CDC_IN_EP, PROBER_USB_PACKET_SIZE_HS, 0x05),
};

#define UID_MAX_WORDS 4U
static const char s_serial_prefix[] = PROBER_USB_SERIAL_PREFIX;
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX static char s_serial[sizeof(s_serial_prefix) + 8U];

static uint32_t serial_crc32(const uint32_t *words, size_t count)
{
    /* CRC-32/ISO-HDLC over UID words in read order, MSB first in each word. */
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0U; i < count; ++i) {
        for (unsigned shift = 32U; shift != 0U; shift -= 8U) {
            crc ^= (words[i] >> (shift - 8U)) & 0xFFU;
            for (unsigned bit = 0U; bit < 8U; ++bit) {
                crc = (crc >> 1U) ^ (0xEDB88320U & (0U - (crc & 1U)));
            }
        }
    }
    return crc ^ UINT32_MAX;
}

static bool format_serial_identity(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t words[UID_MAX_WORDS];
    const size_t count = probex_pal_read_uid_words(words, UID_MAX_WORDS);
    char *out = s_serial + sizeof(s_serial_prefix) - 1U;
    if ((count == 0U) || (count > UID_MAX_WORDS)) {
        return false;
    }
    uint32_t checksum = serial_crc32(words, count);
    for (unsigned nibble = 0U; nibble < 8U; ++nibble) {
        *out++ = hex[checksum >> 28U];
        checksum <<= 4U;
    }
    *out = '\0';
    return true;
}

void probex_usb_init_identity(void)
{
    probex_memcpy(s_device_descriptor, s_device_descriptor_template, sizeof(s_device_descriptor_template));
    probex_memcpy(s_serial, s_serial_prefix, sizeof(s_serial_prefix));
    const bool valid = format_serial_identity();
    s_device_descriptor[offsetof(struct usb_device_descriptor, iSerialNumber)] =
        valid ? USB_STRING_SERIAL_INDEX : 0U;
}

static const char *const s_string_descriptors[] = {
    (const char[]){ 0x09, 0x04 },
    PROBER_USB_MANUFACTURER,
    PROBER_USB_PRODUCT,
    s_serial,
    PROBER_USB_VENDOR_INTERFACE_NAME,
    PROBER_USB_CDC_INTERFACE_NAME,
};

static const uint8_t *device_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return s_device_descriptor;
}

static const uint8_t *config_descriptor_callback(uint8_t speed)
{
    return (speed == USB_SPEED_HIGH) ? s_config_descriptor_hs : s_config_descriptor_fs;
}

static const uint8_t *device_qualifier_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return s_device_qualifier_descriptor;
}

static const uint8_t *other_speed_descriptor_callback(uint8_t speed)
{
    return (speed == USB_SPEED_HIGH) ? s_other_speed_descriptor_hs : s_other_speed_descriptor_fs;
}

static const char *string_descriptor_callback(uint8_t speed, uint8_t index)
{
    (void)speed;
    if (index >= (sizeof(s_string_descriptors) / sizeof(s_string_descriptors[0]))) {
        return NULL;
    }
    return s_string_descriptors[index];
}

const struct usb_descriptor probex_usb_descriptor = {
    .device_descriptor_callback = device_descriptor_callback,
    .config_descriptor_callback = config_descriptor_callback,
    .device_quality_descriptor_callback = device_qualifier_descriptor_callback,
    .other_speed_descriptor_callback = other_speed_descriptor_callback,
    .string_descriptor_callback = string_descriptor_callback,
    .msosv2_descriptor = &s_msosv2_descriptor,
    .bos_descriptor = &s_bos_descriptor,
};
