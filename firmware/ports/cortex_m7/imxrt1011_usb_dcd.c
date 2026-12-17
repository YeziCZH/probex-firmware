/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/*
 * MIMXRT1011 USB_OTG1 High-Speed (480 Mbps, 512 B bulk MPS) CherryUSB DCD.
 * Implements the ChipIdea / FSL EHCI Device Controller register & dQH/dTD ring
 * model with non-cacheable OCRAM descriptor placement and bus-reset quiescing.
 */
#include "imxrt1011_regs.h"
#include "probex_pal.h"
#include "probex_usb.h"
#include "probex_watchdog.h"
#include "usbd_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CI_REG(base, offset) IMXRT_REG32((base) + (offset))

/* ChipIdea / i.MX RT1011 USB_OTG1 operational register offsets. */
#define CI_USBCMD_OFF         0x0140UL
#define CI_USBSTS_OFF         0x0144UL
#define CI_USBINTR_OFF        0x0148UL
#define CI_DEVICEADDR_OFF     0x0154UL
#define CI_ENDPTLISTADDR_OFF  0x0158UL
#define CI_PORTSC1_OFF        0x0184UL
#define CI_USBMODE_OFF        0x01A8UL
#define CI_ENDPTSETUPSTAT_OFF 0x01ACUL
#define CI_ENDPTPRIME_OFF     0x01B0UL
#define CI_ENDPTFLUSH_OFF     0x01B4UL
#define CI_ENDPTSTAT_OFF      0x01B8UL
#define CI_ENDPTCOMPLETE_OFF  0x01BCUL
#define CI_ENDPTCTRL0_OFF     0x01C0UL

#define CI_USBCMD_RS          (1UL << 0)
#define CI_USBCMD_RST         (1UL << 1)
#define CI_USBCMD_SUTW        (1UL << 13)
#define CI_USBSTS_UI          (1UL << 0)
#define CI_USBSTS_PCI         (1UL << 2)
#define CI_USBSTS_URI         (1UL << 6)
#define CI_PORTSC1_FPR        (1UL << 6)
#define CI_PORTSC1_PSPD_MASK  (3UL << 26)
#define CI_PORTSC1_PSPD_HS    (2UL << 26)
#define CI_USBMODE_CM_DEVICE  (2UL << 0)
#define CI_USBMODE_SLOM       (1UL << 3)

#define CI_EP_COUNT           8U
#define CI_DQH_IOS            (1UL << 15)
#define CI_DQH_ZLT            (1UL << 29)
#define CI_DTD_TERMINATE      (1UL << 0)
#define CI_DTD_ACTIVE         (1UL << 7)
#define CI_DTD_IOC            (1UL << 15)

typedef struct __attribute__((aligned(64))) {
    volatile uint32_t cap;
    volatile uint32_t curr_dtd;
    volatile uint32_t next_dtd;
    volatile uint32_t token;
    volatile uint32_t buf_ptr[5];
    volatile uint32_t reserved;
    volatile uint32_t setup[2];
    uint32_t pad[4];
} ci_dqh_t;

typedef struct __attribute__((aligned(32))) {
    volatile uint32_t next_dtd;
    volatile uint32_t token;
    volatile uint32_t buf_ptr[5];
    uint32_t reserved;
} ci_dtd_t;

typedef struct {
    uint16_t mps;
    uint32_t req_len;
    bool in_flight;
} ci_ep_track_t;

/* Queue heads must sit on a 2048-byte boundary in Non-Cacheable OCRAM. */
PROBER_NONCACHEABLE_BSS(2048) static ci_dqh_t s_dqh[CI_EP_COUNT * 2U];
PROBER_NONCACHEABLE_BSS(32) static ci_dtd_t s_dtd[CI_EP_COUNT * 2U];
static ci_ep_track_t s_ep_track[CI_EP_COUNT * 2U];

static inline uintptr_t ci_base(uint8_t busid)
{
    return g_usbdev_bus[busid].reg_base;
}

static inline uint32_t ci_ep_bitmask(uint8_t ep_addr)
{
    const uint8_t idx = USB_EP_GET_IDX(ep_addr);
    return USB_EP_DIR_IS_IN(ep_addr) ? (1UL << (16U + idx)) : (1UL << idx);
}

static inline uint8_t ci_slot(uint8_t ep_addr)
{
    const uint8_t idx = USB_EP_GET_IDX(ep_addr);
    return (uint8_t)((idx * 2U) + (USB_EP_DIR_IS_IN(ep_addr) ? 1U : 0U));
}

static void ci_disable_noncontrol_endpoints(uintptr_t base)
{
    for (uint8_t idx = 1U; idx < CI_EP_COUNT; ++idx) {
        CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) = (2UL << 18) | (2UL << 2);
    }
}

static void ci_quiesce_endpoints(uintptr_t base, uint32_t mask)
{
    const uint64_t deadline = probex_pal_timer_ticks() + (probex_pal_timer_hz() / 1000U);
    while ((CI_REG(base, CI_ENDPTPRIME_OFF) & mask) != 0U) {
        if (probex_pal_timer_ticks() >= deadline) {
            probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, CI_REG(base, CI_ENDPTPRIME_OFF) & mask);
        }
    }
    do {
        if (probex_pal_timer_ticks() >= deadline) {
            probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, CI_REG(base, CI_ENDPTSTAT_OFF) & mask);
        }
        CI_REG(base, CI_ENDPTFLUSH_OFF) = mask;
        while ((CI_REG(base, CI_ENDPTFLUSH_OFF) & mask) != 0U) {
            if (probex_pal_timer_ticks() >= deadline) {
                probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, CI_REG(base, CI_ENDPTFLUSH_OFF) & mask);
            }
        }
    } while ((CI_REG(base, CI_ENDPTSTAT_OFF) & mask) != 0U);
    CI_REG(base, CI_ENDPTCOMPLETE_OFF) = mask;
}

int usb_dc_init(uint8_t busid)
{
    const uintptr_t base = ci_base(busid);
    if (base == 0U) {
        return -1;
    }

    CI_REG(base, CI_USBCMD_OFF) &= ~CI_USBCMD_RS;
    CI_REG(base, CI_USBCMD_OFF) |= CI_USBCMD_RST;
    while ((CI_REG(base, CI_USBCMD_OFF) & CI_USBCMD_RST) != 0U) {
    }

    for (uint8_t i = 0U; i < (CI_EP_COUNT * 2U); ++i) {
        s_dqh[i] = (ci_dqh_t){ .next_dtd = CI_DTD_TERMINATE };
        s_dtd[i] = (ci_dtd_t){ .next_dtd = CI_DTD_TERMINATE };
        s_ep_track[i] = (ci_ep_track_t){0};
    }

    s_dqh[0].cap = (64UL << 16) | CI_DQH_ZLT | CI_DQH_IOS;
    s_dqh[1].cap = (64UL << 16) | CI_DQH_ZLT;

    CI_REG(base, CI_USBMODE_OFF) = CI_USBMODE_CM_DEVICE | CI_USBMODE_SLOM;
    CI_REG(base, CI_ENDPTLISTADDR_OFF) = (uint32_t)(uintptr_t)s_dqh;
    CI_REG(base, CI_USBSTS_OFF) = CI_REG(base, CI_USBSTS_OFF);
    CI_REG(base, CI_USBINTR_OFF) = CI_USBSTS_UI | CI_USBSTS_PCI | CI_USBSTS_URI;
    CI_REG(base, CI_USBCMD_OFF) |= CI_USBCMD_RS;
    return 0;
}

int usb_dc_deinit(uint8_t busid)
{
    const uintptr_t base = ci_base(busid);
    if (base == 0U) {
        return -1;
    }
    CI_REG(base, CI_USBCMD_OFF) &= ~CI_USBCMD_RS;
    CI_REG(base, CI_USBINTR_OFF) = 0U;
    return 0;
}

int usbd_set_address(uint8_t busid, const uint8_t addr)
{
    const uintptr_t base = ci_base(busid);
    CI_REG(base, CI_DEVICEADDR_OFF) = ((uint32_t)(addr & 0x7FU) << 25) | (1UL << 24);
    return 0;
}

int usbd_set_remote_wakeup(uint8_t busid)
{
    const uintptr_t base = ci_base(busid);
    CI_REG(base, CI_PORTSC1_OFF) |= CI_PORTSC1_FPR;
    return 0;
}

uint8_t usbd_get_port_speed(uint8_t busid)
{
    const uintptr_t base = ci_base(busid);
    if ((CI_REG(base, CI_PORTSC1_OFF) & CI_PORTSC1_PSPD_MASK) == CI_PORTSC1_PSPD_HS) {
        return USB_SPEED_HIGH;
    }
    return USB_SPEED_FULL;
}

int usbd_ep_open(uint8_t busid, const struct usb_endpoint_descriptor *ep)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t ep_addr = ep->bEndpointAddress;
    const uint8_t idx = USB_EP_GET_IDX(ep_addr);
    if (idx >= CI_EP_COUNT) {
        return -1;
    }

    const uint16_t mps = USB_GET_MAXPACKETSIZE(ep->wMaxPacketSize);
    const uint8_t slot = ci_slot(ep_addr);
    const uint32_t type = (uint32_t)(ep->bmAttributes & 0x03U);
    s_ep_track[slot].mps = mps;
    s_ep_track[slot].in_flight = false;
    s_dqh[slot].cap = ((uint32_t)mps << 16) | CI_DQH_ZLT | (slot == 0U ? CI_DQH_IOS : 0U);

    if (idx > 0U) {
        const uint32_t shift = USB_EP_DIR_IS_IN(ep_addr) ? 16U : 0U;
        uint32_t ctrl = CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL));
        ctrl &= ~(0xFFFFUL << shift);
        ctrl |= (((type << 2) | (1UL << 6) | (1UL << 7)) << shift);
        CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) = ctrl;
    }
    return 0;
}

int usbd_ep_close(uint8_t busid, const uint8_t ep)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t idx = USB_EP_GET_IDX(ep);
    if (idx >= CI_EP_COUNT) {
        return -1;
    }
    ci_quiesce_endpoints(base, ci_ep_bitmask(ep));
    if (idx > 0U) {
        const uint32_t shift = USB_EP_DIR_IS_IN(ep) ? 16U : 0U;
        CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) &= ~(0xFFFFUL << shift);
    }
    s_ep_track[ci_slot(ep)].in_flight = false;
    return 0;
}

int usbd_ep_set_stall(uint8_t busid, const uint8_t ep)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t idx = USB_EP_GET_IDX(ep);
    if (idx >= CI_EP_COUNT) {
        return -1;
    }
    const uint32_t bit = USB_EP_DIR_IS_IN(ep) ? (1UL << 16) : (1UL << 0);
    CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) |= bit;
    return 0;
}

int usbd_ep_clear_stall(uint8_t busid, const uint8_t ep)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t idx = USB_EP_GET_IDX(ep);
    if (idx >= CI_EP_COUNT) {
        return -1;
    }
    const uint32_t shift = USB_EP_DIR_IS_IN(ep) ? 16U : 0U;
    uint32_t ctrl = CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL));
    ctrl = (ctrl & ~(1UL << shift)) | (1UL << (shift + 6U)); /* Reset PID toggle */
    CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) = ctrl;
    return 0;
}

int usbd_ep_is_stalled(uint8_t busid, const uint8_t ep, uint8_t *stalled)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t idx = USB_EP_GET_IDX(ep);
    if ((idx >= CI_EP_COUNT) || (stalled == NULL)) {
        return -1;
    }
    const uint32_t bit = USB_EP_DIR_IS_IN(ep) ? (1UL << 16) : (1UL << 0);
    *stalled = ((CI_REG(base, CI_ENDPTCTRL0_OFF + (idx * 4UL)) & bit) != 0U) ? 1U : 0U;
    return 0;
}

static int ci_prime_transfer(uint8_t busid, uint8_t ep, uintptr_t buf, uint32_t len, bool clean_dcache)
{
    const uintptr_t base = ci_base(busid);
    const uint8_t idx = USB_EP_GET_IDX(ep);
    if ((idx >= CI_EP_COUNT) || ((buf == 0U) && (len > 0U))) {
        return -1;
    }
    const uint8_t slot = ci_slot(ep);
    if (clean_dcache && (len > 0U)) {
        probex_cm7_dcache_clean_invalidate(buf, len);
    }

    ci_dtd_t *const dtd = &s_dtd[slot];
    dtd->next_dtd = CI_DTD_TERMINATE;
    dtd->token = ((len & 0x7FFFUL) << 16) | CI_DTD_IOC | CI_DTD_ACTIVE;
    uintptr_t page = buf;
    for (uint32_t i = 0U; i < 5U; ++i) {
        dtd->buf_ptr[i] = (i == 0U) ? (uint32_t)page : (uint32_t)((page & ~0xFFFUL) + (i * 0x1000UL));
    }

    s_ep_track[slot].req_len = len;
    s_ep_track[slot].in_flight = true;
    s_dqh[slot].next_dtd = (uint32_t)(uintptr_t)dtd;
    s_dqh[slot].token &= ~0xFFUL;
    __asm__ volatile("dsb" ::: "memory");
    CI_REG(base, CI_ENDPTPRIME_OFF) = ci_ep_bitmask(ep);
    return 0;
}

int usbd_ep_start_write(uint8_t busid, const uint8_t ep, const uint8_t *data, uint32_t data_len)
{
    return ci_prime_transfer(busid, ep, (uintptr_t)data, data_len, true);
}

int usbd_ep_start_read(uint8_t busid, const uint8_t ep, uint8_t *data, uint32_t data_len)
{
    return ci_prime_transfer(busid, ep, (uintptr_t)data, data_len, false);
}

void USB_OTG1_IRQHandler(void)
{
    const uintptr_t base = ci_base(0U);
    const uint32_t sts = CI_REG(base, CI_USBSTS_OFF);
    CI_REG(base, CI_USBSTS_OFF) = sts;

    if ((sts & CI_USBSTS_URI) != 0U) {
        ci_disable_noncontrol_endpoints(base);
        ci_quiesce_endpoints(base, UINT32_MAX);
        usbd_event_reset_handler(0U);
        probex_usb_on_hw_bus_reset();
    }

    if ((CI_REG(base, CI_ENDPTSETUPSTAT_OFF) & 0x01UL) != 0U) {
        uint8_t setup[8];
        do {
            CI_REG(base, CI_USBCMD_OFF) |= CI_USBCMD_SUTW;
            const uint32_t s0 = s_dqh[0].setup[0];
            const uint32_t s1 = s_dqh[0].setup[1];
            setup[0] = (uint8_t)s0;
            setup[1] = (uint8_t)(s0 >> 8);
            setup[2] = (uint8_t)(s0 >> 16);
            setup[3] = (uint8_t)(s0 >> 24);
            setup[4] = (uint8_t)s1;
            setup[5] = (uint8_t)(s1 >> 8);
            setup[6] = (uint8_t)(s1 >> 16);
            setup[7] = (uint8_t)(s1 >> 24);
        } while ((CI_REG(base, CI_USBCMD_OFF) & CI_USBCMD_SUTW) == 0U);
        CI_REG(base, CI_USBCMD_OFF) &= ~CI_USBCMD_SUTW;
        CI_REG(base, CI_ENDPTSETUPSTAT_OFF) = 0x01UL;

        bool need_quiesce = false;
        if (probex_usb_on_ep0_setup_precheck(0U, setup, &need_quiesce)) {
            if (need_quiesce) {
                const uint32_t noncontrol = UINT32_MAX & ~((1UL << 16) | 1UL);
                ci_disable_noncontrol_endpoints(base);
                ci_quiesce_endpoints(base, noncontrol);
                probex_usb_on_hw_bus_reset();
            }
            usbd_event_ep0_setup_complete_handler(0U, setup);
        }
    }

    const uint32_t complete = CI_REG(base, CI_ENDPTCOMPLETE_OFF);
    if (complete != 0U) {
        CI_REG(base, CI_ENDPTCOMPLETE_OFF) = complete;
        for (uint8_t idx = 0U; idx < CI_EP_COUNT; ++idx) {
            if ((complete & (1UL << idx)) != 0U) {
                const uint8_t slot = (uint8_t)(idx * 2U);
                const uint32_t remaining = (s_dtd[slot].token >> 16) & 0x7FFFUL;
                const uint32_t nbytes = (s_ep_track[slot].req_len >= remaining)
                                            ? (s_ep_track[slot].req_len - remaining)
                                            : 0U;
                s_ep_track[slot].in_flight = false;
                usbd_event_ep_out_complete_handler(0U, idx, nbytes);
            }
            if ((complete & (1UL << (16U + idx))) != 0U) {
                const uint8_t slot = (uint8_t)((idx * 2U) + 1U);
                const uint32_t remaining = (s_dtd[slot].token >> 16) & 0x7FFFUL;
                const uint32_t nbytes = (s_ep_track[slot].req_len >= remaining)
                                            ? (s_ep_track[slot].req_len - remaining)
                                            : 0U;
                s_ep_track[slot].in_flight = false;
                usbd_event_ep_in_complete_handler(0U, (uint8_t)(idx | USB_EP_DIR_IN), nbytes);
            }
        }
    }
}
