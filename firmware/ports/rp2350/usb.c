// SPDX-License-Identifier: BSD-3-Clause
#include "probex_usb.h"
#include "usbd_core.h"
#include <string.h>
#include "pico.h"

/* Full-size packets dominate the IRQ path. Give the compiler a constant
 * size for aligned DPRAM copies, and never overread short USB packets. */
static inline void *packet_copy(void *dst, const void *src, size_t len)
{
    if (len == 64U && (((uintptr_t)dst | (uintptr_t)src) & 3U) == 0U)
        return __builtin_memcpy(__builtin_assume_aligned(dst, 4), __builtin_assume_aligned(src, 4), 64U);
    return memcpy(dst, src, len);
}

static bool vendor_buffer_irq(uint32_t bit);
static void bus_reset(uint8_t bus);
static void setup_received(uint8_t bus, uint8_t *setup);

/* Keep controller-private endpoint state local to this adapter. The RP DCD
 * leaves DATA toggles intact on reopen and has no endpoint shutdown hook. */
#define usbd_event_reset_handler bus_reset
#define usbd_event_ep0_setup_complete_handler setup_received
#define usbd_ep_start_read rp_start_read
#define usbd_ep_start_write rp_start_write
#define usbd_ep_open rp_open
#define usbd_ep_clear_stall rp_clear_stall
#undef memcpy
#define memcpy packet_copy
#include "rp_dcd.inc"
#undef usbd_ep_clear_stall
#undef usbd_ep_open
#undef usbd_ep_start_write
#undef memcpy
#undef usbd_ep_start_read
#undef usbd_event_ep0_setup_complete_handler
#undef usbd_event_reset_handler

enum { IN_EP = PROBER_USB_VENDOR_IN_EP & 15U, OUT_EP = PROBER_USB_VENDOR_OUT_EP,
       IN_BIT = 1U << (2 * IN_EP), OUT_BIT = 2U << (2 * OUT_EP), MPS = 64U };
_Static_assert(IN_EP == 1 && OUT_EP == 2, "Check DCD DPRAM reservation");

static struct {
    uint8_t *sink;
    uint8_t next;
    uint8_t ready;
    bool started;
} rx;

static struct {
    const uint8_t *src;
    uint32_t total, remaining;
    unsigned pending;
} tx;

static void quiesce(void)
{
    memset(&tx, 0, sizeof(tx));
    memset(&rx, 0, sizeof(rx));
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

/* EP1 IN owns the first 1024 bytes in CherryUSB's RP layout. Put EP2
 * OUT at +128 so neither second bank overlaps a CDC endpoint. */
int usbd_ep_open(uint8_t bus, const struct usb_endpoint_descriptor *desc)
{
    if (desc->bEndpointAddress == PROBER_USB_VENDOR_OUT_EP) {
        memset(&rx, 0, sizeof(rx));
        g_rp2040_udc.out_ep[OUT_EP].data_buffer = &usb_dpram->epx_data[2 * MPS];
    } else if (desc->bEndpointAddress == PROBER_USB_VENDOR_IN_EP) {
        memset(&tx, 0, sizeof(tx));
    }
    return rp_open(bus, desc);
}

/* RP2350 USB DPRAM permits halfword writes. Never read-modify-write the
 * controller-owned sibling. Publish AVAILABLE after the metadata settles. */
static void publish(volatile uint16_t *bank, uint16_t ctrl)
{
    *bank = ctrl;
    busy_wait_at_least_cycles(12);
    *bank = ctrl | USB_BUF_CTRL_AVAIL;
}

static void arm_rx(unsigned bank, bool reset)
{
    struct rp2040_ep_state *ep = &g_rp2040_udc.out_ep[OUT_EP];
    publish((volatile uint16_t *)ep->buffer_control + bank,
            MPS | (bank ? USB_BUF_CTRL_DATA1_PID : 0) | (reset ? USB_BUF_CTRL_SEL : 0));
}

static void deliver_rx(void)
{
    /* Short OUT packets can be followed immediately by the next frame.
     * Leave completed packets in DPRAM if the software ring is full. */
    unsigned bank = rx.next;
    if (!rx.sink || !(rx.ready & (1U << bank)))
        return;
    struct rp2040_ep_state *ep = &g_rp2040_udc.out_ep[OUT_EP];
    uint16_t ctrl = ((volatile uint16_t *)ep->buffer_control)[bank];
    unsigned bytes = ctrl & USB_BUF_CTRL_LEN_MASK;
    if (!(ctrl & USB_BUF_CTRL_FULL) || bytes > MPS)
        return;
    packet_copy(rx.sink, ep->data_buffer + bank * MPS, bytes);
    rx.sink = NULL;
    rx.ready &= ~(1U << bank);
    rx.next ^= 1U;
    arm_rx(bank, false);
    usbd_event_ep_out_complete_handler(0, PROBER_USB_VENDOR_OUT_EP, bytes);
}

int usbd_ep_start_read(uint8_t bus, uint8_t addr, uint8_t *data, uint32_t length)
{
    if (addr != PROBER_USB_VENDOR_OUT_EP) {
        if (addr == PROBER_USB_CDC_OUT_EP && length > MPS)
            length = MPS;
        return rp_start_read(bus, addr, data, length);
    }
    struct rp2040_ep_state *ep = &g_rp2040_udc.out_ep[OUT_EP];
    if (!ep->ep_enable || !data || length < MPS || rx.sink)
        return -1;
    rx.sink = data;
    if (!rx.started) {
        rx.started = true;
        *ep->endpoint_control |= EP_CTRL_DOUBLE_BUFFERED_BITS;
        arm_rx(0, true);
        arm_rx(1, false);
    } else {
        deliver_rx();
    }
    return 0;
}

static void fill_tx(unsigned bank, bool reset)
{
    struct rp2040_ep_state *ep = &g_rp2040_udc.in_ep[IN_EP];
    unsigned bytes = MIN(tx.remaining, MPS);
    if (bytes) {
        packet_copy(ep->data_buffer + bank * MPS, tx.src, bytes);
        tx.src += bytes;
        tx.remaining -= bytes;
    }
    uint16_t ctrl = USB_BUF_CTRL_FULL | bytes | (reset ? USB_BUF_CTRL_SEL : 0) |
        (ep->next_pid ? USB_BUF_CTRL_DATA1_PID : 0) | (tx.remaining ? 0 : USB_BUF_CTRL_LAST);
    ep->next_pid ^= 1U;
    tx.pending++;
    publish((volatile uint16_t *)ep->buffer_control + bank, ctrl);
}

int usbd_ep_start_write(uint8_t bus, uint8_t addr, const uint8_t *data, uint32_t length)
{
    if (addr != PROBER_USB_VENDOR_IN_EP)
        return rp_start_write(bus, addr, data, length);
    struct rp2040_ep_state *ep = &g_rp2040_udc.in_ep[IN_EP];
    if (!ep->ep_enable || (!data && length) || tx.pending)
        return -1;
    tx.src = data;
    tx.total = tx.remaining = length;
    *ep->endpoint_control |= EP_CTRL_DOUBLE_BUFFERED_BITS;
    fill_tx(0, true);
    if (tx.remaining)
        fill_tx(1, false);
    return 0;
}

static bool vendor_buffer_irq(uint32_t bit)
{
    if (bit != IN_BIT && bit != OUT_BIT)
        return false;
    /* The controller can reassert the interrupt on W1C for the other
     * bank. Sample the bank index before acknowledging each completion. */
    while (usb_hw->buf_status & bit) {
        unsigned bank = (usb_hw->buf_cpu_should_handle & bit) != 0;
        usb_hw_clear->buf_status = bit;
        if (bit == OUT_BIT) {
            rx.ready |= 1U << bank;
            deliver_rx();
        } else if (tx.pending) {
            tx.pending--;
            if (tx.remaining)
                fill_tx(bank, false);
            else if (!tx.pending)
                usbd_event_ep_in_complete_handler(0, PROBER_USB_VENDOR_IN_EP, tx.total);
        }
    }
    return true;
}

int usbd_ep_clear_stall(uint8_t bus, uint8_t addr)
{
    if (addr == PROBER_USB_VENDOR_OUT_EP) {
        uint8_t *sink = rx.sink;
        memset(&rx, 0, sizeof(rx));
        usb_hw_clear->buf_status = OUT_BIT;
        usb_dpram->ep_buf_ctrl[OUT_EP].out = 0;
        return sink ? usbd_ep_start_read(bus, addr, sink, MPS) : 0;
    }
    if (addr == PROBER_USB_VENDOR_IN_EP) {
        usb_hw_clear->buf_status = IN_BIT;
        usb_dpram->ep_buf_ctrl[IN_EP].in = 0;
        g_rp2040_udc.in_ep[IN_EP].next_pid = 0;
        if (tx.pending) {
            memset(&tx, 0, sizeof(tx));
            probex_usb_vendor_in_aborted();
        }
        return 0;
    }
    return rp_clear_stall(bus, addr);
}
