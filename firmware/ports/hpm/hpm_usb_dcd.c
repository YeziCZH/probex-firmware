/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_pal.h"
#include "probex_usb.h"
#include "hpm_board_hw.h"
#include "probex_stream.h"
#include "usbd_core.h"

#ifdef PROBEX_HPM_SDK_USB_DEVICE
#include "hpm_usb_device_ilm.h"
#include PROBEX_HPM_SDK_USB_DEVICE
#endif

PROBER_DEBUG_RAMFUNC int usbd_ep_start_read(uint8_t busid, uint8_t ep, uint8_t *data, uint32_t data_len);
PROBER_DEBUG_RAMFUNC int usbd_ep_start_write(uint8_t busid, uint8_t ep, const uint8_t *data, uint32_t data_len);

/* Reuse the SDK's queue heads, transfer submission, and endpoint state in the
 * same translation unit. ProbeX owns the vector and selects the service mode.
 */
void probex_hpm_sdk_usb_irq(uint8_t busid);
#define USBD_IRQHandler probex_hpm_sdk_usb_irq
#include PROBEX_HPM_SDK_USB_DCD
#undef USBD_IRQHandler

#define HPM_USB_LINK_LOST (UINT32_C(1) << 31U)
#define HPM_USB_SESSION_EVENTS (intr_reset | HPM_USB_LINK_LOST)
#define HPM_USB_EP0_COMPLETIONS ((UINT32_C(1) << 16U) | UINT32_C(1))

#if defined(PROBEX_OB_FGPIO_PACED) || \
    (defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) && defined(PROBEX_ENABLE_ARM_STRICT_DUMP))
#define PROBEX_HPM_FAST_USB_COMPLETION 1
#endif

static volatile uint32_t s_irq_events;
volatile bool g_probex_hpm_usb_link_event;
volatile bool g_probex_hpm_usb_irq_deferred;
static bool s_defer_requested;
static uint32_t s_polled_irq_priority;
static bool s_poll_controller;
static uint32_t s_pending_events;
static uint8_t s_next_endpoint;
static struct {
    uint32_t length;
    uint8_t address;
    bool pending;
} s_completion;

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static volatile bool s_sdk_irq_active;
static volatile bool s_cdc_out_resume_pending;

void probex_hpm_usb_resume_cdc_out(void)
{
    const uint32_t irq = probex_pal_irq_lock();
    if (s_sdk_irq_active) {
        s_cdc_out_resume_pending = true;
    } else {
        probex_usb_cdc_out_resume(true);
    }
    probex_pal_irq_unlock(irq);
}
#endif

void probex_hpm_usb_set_deferred(bool deferred)
{
    s_defer_requested = deferred;
    if (deferred) {
        g_probex_hpm_usb_irq_deferred = true;
        /* During word-paced capture the foreground already handles every
         * completion. Poll USBSTS there too, so a short CDC packet cannot
         * put an IRQ entry/exit across the GPTMR deadline. */
        if (probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT && !s_poll_controller) {
            s_polled_irq_priority = probex_hpm_mask_irq(CONFIG_HPM_USBD_IRQn);
            s_poll_controller = true;
        }
    }
}

void probex_pal_usb_defer_callbacks(bool deferred)
{
    probex_hpm_usb_set_deferred(deferred);
}

/** Acknowledge and publish short-period events, or service the normal IRQ. */
PROBER_DEBUG_RAMFUNC
void probex_hpm_usb_irq(void)
{
    if (!probex_pal_usb_irq_deferred()) {
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        s_sdk_irq_active = true;
#endif
        probex_hpm_sdk_usb_irq(PROBER_USB_BUS_ID);
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        const uint32_t irq = probex_pal_irq_lock();
        s_sdk_irq_active = false;
        /* A higher-priority DMA IRQ may free TX ring space during USB dispatch. */
        if (s_cdc_out_resume_pending) {
            s_cdc_out_resume_pending = false;
            probex_usb_cdc_out_resume(true);
        }
        probex_pal_irq_unlock(irq);
#endif
        return;
    }
    USB_Type *const regs = (USB_Type *)CONFIG_HPM_USBD_BASE;
    const uint32_t status = regs->USBSTS & regs->USBINTR;
    uint32_t events = status & (intr_usb | intr_reset | intr_port_change | intr_suspend);
#ifdef PROBEX_SCHED_AUDIT
    const uint32_t vendor_in = UINT32_C(1) << (16U + (PROBER_USB_VENDOR_IN_EP & 15U));
    if ((events & intr_usb) != 0U && (regs->ENDPTCOMPLETE & vendor_in) != 0U)
        probex_stream_audit_usb_irq();
#endif
#ifdef CONFIG_USBDEV_SOF_ENABLE
    events |= status & intr_sof;
#endif
    if ((status & intr_port_change) != 0U && (regs->PORTSC1 & USB_PORTSC1_CCS_MASK) == 0U)
        events |= HPM_USB_LINK_LOST;
    if ((events & HPM_USB_SESSION_EVENTS) != 0U)
        g_probex_hpm_usb_link_event = true;
    s_irq_events |= events;
    regs->USBSTS = status;
}

static void finish_deferred_mode(void)
{
    if (!s_defer_requested && s_pending_events == 0U && !s_completion.pending) {
        const uint32_t irq = probex_pal_irq_lock();
        if (s_irq_events == 0U) {
            g_probex_hpm_usb_irq_deferred = false;
            if (s_poll_controller) {
                s_poll_controller = false;
                intc_set_irq_priority(CONFIG_HPM_USBD_IRQn, s_polled_irq_priority);
            }
        }
        probex_pal_irq_unlock(irq);
    }
}

static void finish_link_event(void)
{
    const uint32_t irq = probex_pal_irq_lock();
    g_probex_hpm_usb_link_event = ((s_irq_events | s_pending_events) & HPM_USB_SESSION_EVENTS) != 0U;
    probex_pal_irq_unlock(irq);
}

static __attribute__((noinline)) void service_bus_reset(uint8_t bus)
{
    struct hpm_udc *const udc = &g_hpm_udc[bus];
    s_completion.pending = false;
    s_pending_events &= ~(intr_reset | intr_usb | intr_suspend);
    udc->is_suspend = false;
    memset(udc->in_ep, 0, sizeof(udc->in_ep));
    memset(udc->out_ep, 0, sizeof(udc->out_ep));
    usbd_event_reset_handler(bus);
    usb_device_bus_reset(udc->handle, udc->in_ep[0].ep_mps);
    finish_link_event();
}

static __attribute__((noinline)) void service_port_change(uint8_t bus)
{
    struct hpm_udc *const udc = &g_hpm_udc[bus];
    const bool detached = (s_pending_events & HPM_USB_LINK_LOST) != 0U;
    s_pending_events &= ~(intr_port_change | HPM_USB_LINK_LOST);
    if (detached || !usb_device_get_port_ccs(udc->handle)) {
        s_completion.pending = false;
        usbd_event_disconnect_handler(bus);
    } else {
        if (udc->is_suspend) {
            udc->is_suspend = false;
            usbd_event_resume_handler(bus);
        }
        usbd_event_connect_handler(bus);
    }
    finish_link_event();
}

static __attribute__((noinline)) void service_setup(uint8_t bus, uint32_t status)
{
    usb_device_handle_t *const handle = g_hpm_udc[bus].handle;
    dcd_qhd_t *const qhd = usb_device_qhd_get(handle, 0U);
    usb_device_clear_setup_status(handle, status);
    do {
        const volatile uint8_t *const setup = (const volatile uint8_t *)&qhd->setup_request;
        usb_dcd_set_sutw(handle->regs, true);
        for (size_t offset = 0U; offset < sizeof(_setup_data); ++offset)
            _setup_data[offset] = setup[offset];
    } while (!usb_dcd_get_sutw(handle->regs));
    usb_dcd_set_sutw(handle->regs, false);
    usbd_event_ep0_setup_complete_handler(bus, _setup_data);
}

#ifdef PROBEX_HPM_FAST_USB_COMPLETION
PROBER_DEBUG_RAMFUNC
#endif
static void read_completion(uint8_t bus, uint8_t bit)
{
    struct hpm_udc *const udc = &g_hpm_udc[bus];
    usb_device_handle_t *const handle = udc->handle;
    const uint8_t number = bit & 15U;
    const bool in = bit >= 16U;
    const uint8_t index = 2U * number + (uint8_t)in;
    struct hpm_ep_state *const ep = in ? &udc->in_ep[number] : &udc->out_ep[number];
#ifdef PROBEX_HPM_FAST_USB_COMPLETION
    dcd_qtd_t *qtd = handle->dcd_data->qhd[index].attached_qtd;
#else
    dcd_qtd_t *qtd = usb_device_qhd_get(handle, index)->attached_qtd;
#endif
    uint32_t length = 0U;

    /* Each endpoint remains owned by this completion until its callback. */
#ifdef PROBEX_HPM_FAST_USB_COMPLETION
    usb_dcd_clear_edpt_complete_status(handle->regs, UINT32_C(1) << bit);
#else
    usb_device_clear_edpt_complete_status(handle, UINT32_C(1) << bit);
#endif
    for (uint32_t descriptor = 0U; descriptor < USB_SOC_DCD_QTD_COUNT_EACH_ENDPOINT; ++descriptor) {
        if (qtd == NULL || qtd->halted || qtd->xact_err || qtd->buffer_err || qtd->active)
            return;
        length += qtd->expected_bytes - qtd->total_bytes;
        ep->actual_xfer_len = length;
        qtd->in_use = false;
        if (qtd->next == USB_SOC_DCD_QTD_NEXT_INVALID) {
            s_completion.address = number | (in ? 0x80U : 0U);
            s_completion.length = length;
            s_completion.pending = true;
            return;
        }
        qtd = (dcd_qtd_t *)qtd->next;
    }
}

PROBER_DEBUG_RAMFUNC
bool probex_pal_usb_poll(void)
{
    if (!probex_pal_usb_irq_deferred())
        return false;
    const uint8_t bus = PROBER_USB_BUS_ID;
    if (s_poll_controller) {
        probex_hpm_usb_irq();
        s_pending_events |= s_irq_events;
        s_irq_events = 0U;
    } else
    if (s_irq_events != 0U) {
        const uint32_t irq = probex_pal_irq_lock();
        s_pending_events |= s_irq_events;
        s_irq_events = 0U;
        probex_pal_irq_unlock(irq);
    }
    if ((s_pending_events & intr_reset) != 0U) {
        service_bus_reset(bus);
        return true;
    }
    if ((s_pending_events & (intr_port_change | HPM_USB_LINK_LOST)) != 0U) {
        service_port_change(bus);
        return true;
    }
    if (probex_pal_usb_link_event_pending())
        return false;
#ifdef CONFIG_USBDEV_SOF_ENABLE
    if ((s_pending_events & intr_sof) != 0U) {
        s_pending_events &= ~intr_sof;
        usbd_event_sof_handler(bus);
        return true;
    }
#endif
    if ((s_pending_events & intr_suspend) != 0U) {
        struct hpm_udc *const udc = &g_hpm_udc[bus];
        s_pending_events &= ~intr_suspend;
        if (usb_device_get_suspend_status(udc->handle) && usb_device_get_address(udc->handle)) {
            udc->is_suspend = true;
            usbd_event_suspend_handler(bus);
        }
        return true;
    }
    if (s_completion.pending) {
        const uint8_t address = s_completion.address;
        const uint32_t length = s_completion.length;
        s_completion.pending = false;
        if ((address & 0x80U) != 0U) {
            usbd_event_ep_in_complete_handler(bus, address, length);
        } else {
            usb_dcache_invalidate((uintptr_t)g_hpm_udc[bus].out_ep[address].xfer_buf, USB_ALIGN_UP(length, CONFIG_USB_ALIGN_SIZE));
            usbd_event_ep_out_complete_handler(bus, address, length);
        }
        return true;
    }
    if ((s_pending_events & intr_usb) == 0U && !s_poll_controller) {
        finish_deferred_mode();
        return false;
    }

    usb_device_handle_t *const handle = g_hpm_udc[bus].handle;
    /* Poll endpoint status itself while the controller IRQ is masked. Its
     * sticky completion bits are independent of the USBSTS event summary. */
    const uint32_t completed = usb_dcd_get_edpt_complete_status(handle->regs);
    const uint32_t control_completed = completed & HPM_USB_EP0_COMPLETIONS;
    if (control_completed != 0U) {
        read_completion(bus, (uint8_t)__builtin_ctz(control_completed));
        return true;
    }
    const uint32_t setup = usb_dcd_get_edpt_setup_status(handle->regs);
    if (setup != 0U) {
        service_setup(bus, setup);
        return true;
    }
    if (completed != 0U) {
        const uint32_t sample_in = UINT32_C(1) << (16U + (PROBER_USB_VENDOR_IN_EP & 15U));
        if ((completed & sample_in) != 0U && probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT) {
            read_completion(bus, (uint8_t)__builtin_ctz(sample_in));
            return true;
        }
        const uint32_t after_cursor = completed & (UINT32_MAX << s_next_endpoint);
        const uint8_t bit = (uint8_t)__builtin_ctz(after_cursor != 0U ? after_cursor : completed);
        s_next_endpoint = (bit + 1U) & 31U;
        read_completion(bus, bit);
        return true;
    }
    /* The hardware completion bits are sticky until consumed above. */
    s_pending_events &= ~intr_usb;
    finish_deferred_mode();
    return false;
}
