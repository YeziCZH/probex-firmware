// SPDX-License-Identifier: BSD-3-Clause
#include "probex_usb.h"
#include "usbd_core.h"
#include <string.h>

/* Full-size packets dominate the IRQ path. Give the compiler a constant
 * size for aligned DPRAM copies, and never overread short USB packets. */
static inline void *packet_copy(void *dst, const void *src, size_t len)
{
    if (len == 64U && (((uintptr_t)dst | (uintptr_t)src) & 3U) == 0U)
        return __builtin_memcpy(__builtin_assume_aligned(dst, 4), __builtin_assume_aligned(src, 4), 64U);
    return memcpy(dst, src, len);
}

static void bus_reset(uint8_t bus);
static void setup_received(uint8_t bus, uint8_t *setup);

/* Keep controller-private endpoint state local to this adapter. The RP DCD
 * leaves DATA toggles intact on reopen and has no endpoint shutdown hook. */
#define usbd_event_reset_handler bus_reset
#define usbd_event_ep0_setup_complete_handler setup_received
#define usbd_ep_start_read rp_start_read
#define memcpy packet_copy
#include "usb_dc_rp2040.c"
#undef memcpy
#undef usbd_ep_start_read
#undef usbd_event_ep0_setup_complete_handler
#undef usbd_event_reset_handler

static void quiesce(void)
{
    for (unsigned i = 1; i < USB_NUM_ENDPOINTS; ++i) {
        usb_dpram->ep_ctrl[i - 1].in = 0;
        usb_dpram->ep_ctrl[i - 1].out = 0;
        usb_dpram->ep_buf_ctrl[i].in = 0;
        usb_dpram->ep_buf_ctrl[i].out = 0;
        g_rp2040_udc.in_ep[i].next_pid = 0;
        g_rp2040_udc.out_ep[i].next_pid = 0;
        g_rp2040_udc.in_ep[i].ep_enable = false;
        g_rp2040_udc.out_ep[i].ep_enable = false;
    }
    usb_hw_clear->buf_status = ~3u;
    probex_usb_on_hw_bus_reset();
}

static void bus_reset(uint8_t bus)
{
    usbd_event_reset_handler(bus);
    quiesce();
}

static void setup_received(uint8_t bus, uint8_t *setup)
{
    bool stop = false;
    if (!probex_usb_on_ep0_setup_precheck(bus, setup, &stop)) return;
    if (stop) quiesce();
    usbd_event_ep0_setup_complete_handler(bus, setup);
}

int usbd_ep_start_read(uint8_t bus, uint8_t ep, uint8_t *data, uint32_t length)
{
    /* Deliver full 64-byte OUT packets immediately, even without a host ZLP.
     * The shared parser reassembles frames spanning multiple USB packets. */
    if ((ep == PROBER_USB_VENDOR_OUT_EP || ep == PROBER_USB_CDC_OUT_EP) &&
        length > PROBEX_USB_OUT_PACKET_BYTES)
        length = PROBEX_USB_OUT_PACKET_BYTES;
    return rp_start_read(bus, ep, data, length);
}
