/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_usb.h"
#ifdef PROBEX_ARM_WORKER
#include "arm_worker.h"
#endif
#include "probex_usb_latency.h"
#include "board_hal.h"
#include "paced_trace.h"

#include "cdc_uart_bridge.h"
#include "debug_transport.h"
#include "probex_layout.h"
#include "probex_memory.h"
#include "probex_pal.h"
#include "probex_protocol.h"
#include "probex_usb_descriptors.h"
#include "probex_usb_rx_queue.h"
#include "probex_vendor_tx_slots.h"
#include "probex_watchdog.h"
#include "probex_stream.h"
#include "usbd_cdc_acm.h"
#include "usbd_core.h"

#define CDC_OUT_BUFFER_SIZE       512U
#define USB_EP_RETRY_INTERVAL_MS  1U
#define USB_TX_WATCHDOG_MS        2000U
#define VENDOR_OUT_ACTIVE_INVALID 0xFFU

_Static_assert(PROBER_USB_VENDOR_OUT_BUFFER_SIZE * PROBER_USB_RX_QUEUE_BUFFER_COUNT >= PROBER_MAX_FRAME_SIZE,
               "vendor OUT queue must hold one maximum tunnel frame");
_Static_assert((PROBER_USB_VENDOR_OUT_BUFFER_SIZE % 4U) == 0U, "vendor OUT buffers must preserve word alignment for DMA");

/* Keep several DMA-visible buffers in flight by ownership, rather than
 * copying every completed transfer into a second CPU ring. The parser borrows
 * each READY buffer until probex_usb_vendor_rx_consume() releases it. */
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX static uint8_t s_vendor_out_buffers[PROBER_USB_RX_QUEUE_BUFFER_COUNT][PROBER_USB_VENDOR_OUT_BUFFER_SIZE];
#ifndef PROBEX_CDC_TX_ZERO_COPY
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX static uint8_t s_cdc_out_buffer[CDC_OUT_BUFFER_SIZE];
#endif
#ifdef PROBEX_CDC_RX_ZERO_COPY
static const uint8_t *s_cdc_in_data;
static void (*s_cdc_in_release)(uint16_t);
#else
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX static uint8_t s_cdc_in_buffer[PROBER_USB_CDC_IN_BATCH_BYTES];
#endif

static uint8_t *s_vendor_out_buffer_ptrs[PROBER_USB_RX_QUEUE_BUFFER_COUNT];
/* Foreground wrappers exclude USB callbacks during queue and endpoint
 * publication. On HPM a GPTMR sampler can still preempt USB work. */
static probex_usb_rx_queue_t s_vendor_rx_queue;
static volatile uint8_t s_vendor_out_active_index = VENDOR_OUT_ACTIVE_INVALID;
static volatile bool s_vendor_rx_overflow;
/* Lifecycle IRQs must not rearm a buffer still borrowed by foreground dispatch.
 * The next USB poll is a foreground safe point, after that borrow is returned. */
static volatile bool s_vendor_rx_reset_pending;
/* The controller configuration and foreground readiness are separate. */
typedef enum {
    USB_SESSION_UNCONFIGURED,
    USB_SESSION_CONFIGURED,
    USB_SESSION_QUARANTINED,
} usb_session_state_t;
static volatile usb_session_state_t s_usb_session;
static volatile bool s_vendor_out_start_failed;
static volatile bool s_vendor_tx_busy;
static volatile bool s_vendor_tx_faulted;
/* Transfer phase is durable; taking the event must not alter DMA ownership. */
static volatile bool s_vendor_tx_timed_out;
static volatile bool s_vendor_tx_abandoned;
static probex_vendor_tx_slot_t *volatile s_vendor_tx_slot;
#ifdef PROBEX_ARM_WORKER
/* One lookahead transfer, owned by USB until completion or reset. */
static probex_vendor_tx_slot_t *volatile s_vendor_next_slot;
static probex_vendor_tx_usb_transfer_t s_vendor_next_transfer;
static bool start_vendor_in_transfer(probex_vendor_tx_usb_transfer_t transfer);

static void drop_vendor_next(void)
{
    if (s_vendor_next_slot) {
        (void)probex_vendor_tx_slot_release_usb_hw(s_vendor_next_slot);
        s_vendor_next_slot = NULL;
    }
}
#endif
static volatile bool s_vendor_out_arm_pending;
static volatile bool s_vendor_zlp_pending;
static volatile uint32_t s_vendor_tx_deadline;
static volatile bool s_cdc_tx_busy;
static volatile bool s_cdc_out_deferred;
static volatile bool s_cdc_out_new_packet;
static volatile bool s_cdc_out_arm_pending;
static uint8_t *volatile s_cdc_out_active_buffer;
static volatile bool s_cdc_zlp_pending;
static uint32_t s_cdc_out_deferred_length;
static volatile uint32_t s_cdc_tx_deadline;
static uint32_t s_cdc_in_retry_deadline;
#if defined(PROBEX_PAL_DEFERRED_USB)
static probex_vendor_tx_usb_transfer_t s_vendor_in_pending;
static volatile bool s_cdc_in_pending;
static uint16_t s_cdc_in_pending_length;
static uint8_t s_endpoint_retry_turn;
static bool start_vendor_in_transfer(probex_vendor_tx_usb_transfer_t transfer);
static bool start_cdc_in_transfer(uint16_t length);
#endif
static volatile uint32_t s_ep_retry_deadline;
static uint32_t s_timer_ticks_per_ms;
static probex_usb_diagnostics_t s_diagnostics;

/* Read the reset reason once, at the first poll, and clear it.
 *
 * **Before anything else can reset the part again.** `RESET_FLAG` is
 * write-one-to-clear and holds the reason for the last hard reset; reading it
 * here means the answer describes the boot this firmware is running in, and
 * clearing it means the next boot's answer is the next reset alone. A reset that
 * landed in the Boot ROM is included, because nothing on the probe clears the
 * bit until a firmware boot does. */
static void note_reset_cause(void)
{
    static bool taken;

    if (taken) {
        return;
    }
    taken = true;
    s_diagnostics.reset_flags = probex_pal_take_reset_flags();
}
static volatile bool s_configured;
static volatile bool s_protocol_reset_requested;
static volatile probex_bootloader_t s_reboot_after_vendor_tx;
static volatile probex_bootloader_t s_reboot_requested;

/* During short-period HPM capture, foreground owns these queues and all
 * completion callbacks. Other modes still synchronize with the USB ISR.
 */
#define USB_STATE_FOREGROUND (UINT32_C(1) << 30U)

#if defined(PROBEX_PAL_DEFERRED_USB)
static PROBER_DEBUG_RAMFUNC __attribute__((noinline)) uint32_t usb_state_lock(void)
#else
static inline uint32_t usb_state_lock(void)
#endif
{
    return probex_pal_usb_irq_deferred() ? USB_STATE_FOREGROUND : probex_pal_usb_irq_lock();
}

#if defined(PROBEX_PAL_DEFERRED_USB)
static PROBER_DEBUG_RAMFUNC __attribute__((noinline)) void usb_state_unlock(uint32_t state)
#else
static inline void usb_state_unlock(uint32_t state)
#endif
{
    if (state != USB_STATE_FOREGROUND)
        probex_pal_usb_irq_unlock(state);
}

static uint32_t usb_now(void)
{
    return probex_pal_timer_low();
}

/* Accumulate elapsed ticks so the 32-bit hardware timebase can wrap. */
static uint32_t s_ticks_since_ms;

/* **The one reading that separates a lost link from a lost chip.** Updated
 * before the configured check, so an unconfigured device still counts. */
static void note_uptime(uint32_t now)
{
    static uint32_t last;

    s_ticks_since_ms += now - last;
    last = now;
    if (s_timer_ticks_per_ms != 0U) {
        uint32_t whole = s_ticks_since_ms / s_timer_ticks_per_ms;
        s_ticks_since_ms -= whole * s_timer_ticks_per_ms;
        s_diagnostics.uptime_ms += whole;
    }
}

static uint32_t usb_deadline_after_ms(uint32_t milliseconds)
{
    uint32_t ticks = (milliseconds > (0x7FFFFFFFU / s_timer_ticks_per_ms)) ? 0x7FFFFFFFU : (s_timer_ticks_per_ms * milliseconds);
    uint32_t deadline = usb_now() + ticks;

    return (deadline == 0U) ? 1U : deadline;
}

static bool usb_deadline_expired(uint32_t now, uint32_t deadline)
{
    return (deadline != 0U) && ((int32_t)(now - deadline) >= 0);
}

static void schedule_endpoint_retry(void)
{
    s_ep_retry_deadline = usb_deadline_after_ms(USB_EP_RETRY_INTERVAL_MS);
}

/* Bulk endpoint maximum packet sizes are powers of two on the supported USB
 * speeds. Keep the ZLP decision in the interrupt hot path to a mask instead
 * of emitting a division/remainder sequence. An invalid or unavailable MPS
 * is treated conservatively: do not inject a ZLP. */
static __attribute__((always_inline)) inline bool usb_transfer_requires_zlp(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    uint32_t mps = usbd_get_ep_mps(busid, ep);

    return (nbytes != 0U) && (mps != 0U) && ((mps & (mps - 1U)) == 0U) && ((nbytes & (mps - 1U)) == 0U);
}


PROBER_DEBUG_RAMFUNC
static bool arm_vendor_out(uint8_t busid)
{
    uint8_t index;
    uint8_t *buffer;

    if (!probex_usb_rx_queue_acquire_usb(&s_vendor_rx_queue, &index, &buffer)) {
        /* The parser still owns every completed buffer. Retry from the
         * cooperative poll after it consumes one; do not copy or overwrite
         * a borrowed payload merely to keep the endpoint armed. */
        s_vendor_out_arm_pending = true;
        return false;
    }

    /* Publish ownership before calling the USB driver. A controller that
     * completes synchronously must be able to identify this buffer. */
    s_vendor_out_active_index = index;
    s_vendor_out_arm_pending = false;
    s_vendor_out_start_failed = false;
    if (usbd_ep_start_read(busid, PROBER_USB_VENDOR_OUT_EP, buffer, PROBER_USB_VENDOR_OUT_BUFFER_SIZE) < 0) {
        if (s_vendor_out_active_index == index) {
            probex_usb_rx_queue_cancel_usb(&s_vendor_rx_queue, index);
            s_vendor_out_active_index = VENDOR_OUT_ACTIVE_INVALID;
        }
        s_vendor_out_arm_pending = true;
        s_vendor_out_start_failed = true;
        s_protocol_reset_requested = true;
        ++s_diagnostics.vendor_out_retries;
        schedule_endpoint_retry();
        return false;
    }
    return true;
}

#ifdef PROBEX_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static bool arm_cdc_out(uint8_t busid)
{
#ifdef PROBEX_CDC_TX_ZERO_COPY
    uint8_t *const buffer = cdc_uart_bridge_usb_out_slot();
    if (buffer == NULL) {
        s_cdc_out_arm_pending = true;
        return false;
    }
#else
    uint8_t *const buffer = s_cdc_out_buffer;
#endif
    s_cdc_out_active_buffer = buffer;
    s_cdc_out_arm_pending = false;
    if (usbd_ep_start_read(busid, PROBER_USB_CDC_OUT_EP, buffer, CDC_OUT_BUFFER_SIZE) < 0) {
        s_cdc_out_arm_pending = true;
        ++s_diagnostics.cdc_out_retries;
        schedule_endpoint_retry();
        return false;
    }
    return true;
}

PROBER_DEBUG_RAMFUNC
static void vendor_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    uint8_t index = s_vendor_out_active_index;
    bool truncated = false;

    (void)ep;
    if (!s_configured || s_vendor_rx_reset_pending) {
        return;
    }
#ifdef PROBEX_USB_LATENCY_TRACE
    if (index < PROBER_USB_RX_QUEUE_BUFFER_COUNT && nbytes >= PROBER_FRAME_HEADER_SIZE) {
        probex_usb_latency_mark(PROBEX_USB_OUT, s_vendor_out_buffers[index]);
    }
#endif
    s_vendor_out_active_index = VENDOR_OUT_ACTIVE_INVALID;
    if ((index >= PROBER_USB_RX_QUEUE_BUFFER_COUNT) || !probex_usb_rx_queue_complete_usb(&s_vendor_rx_queue, index, nbytes, &truncated) || truncated) {
        s_vendor_rx_overflow = true;
    }
    /* Re-arm with a different FREE buffer. If all buffers are currently
     * READY/borrowed, poll() will retry after the parser releases one. */
    if (probex_pal_usb_irq_deferred())
        s_vendor_out_arm_pending = true;
    else
        (void)arm_vendor_out(busid);
    probex_usb_latency_mark(PROBEX_USB_REARM, NULL);
}

PROBER_DEBUG_RAMFUNC
static void vendor_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    if (!s_configured || !s_vendor_tx_busy) {
        return;
    }
    probex_usb_latency_mark(PROBEX_USB_COMPLETE, NULL);
    if (usb_transfer_requires_zlp(busid, ep, nbytes)) {
        if (probex_pal_usb_irq_deferred()) {
            s_vendor_zlp_pending = true;
            return;
        }
        /* Publish before calling a driver that may complete synchronously. */
        s_vendor_zlp_pending = false;
        s_vendor_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
        if (usbd_ep_start_write(busid, ep, NULL, 0U) < 0) {
            s_vendor_zlp_pending = true;
            s_protocol_reset_requested = true;
            ++s_diagnostics.vendor_zlp_retries;
            schedule_endpoint_retry();
        }
    } else {
        if (s_vendor_tx_slot != NULL) {
            paced_trace_event(PACED_TRACE_USB_DONE, (uint16_t)nbytes);
#ifdef PROBEX_SCHED_AUDIT
            probex_stream_audit_usb_release();
#endif
            (void)probex_vendor_tx_slot_release_usb_hw(s_vendor_tx_slot);
            s_vendor_tx_slot = NULL;
        }
#ifdef PROBEX_ARM_WORKER
        if (s_vendor_next_slot) {
            if (!s_vendor_tx_timed_out && !s_protocol_reset_requested && !probex_pal_usb_link_event_pending()) {
                s_vendor_tx_slot = s_vendor_next_slot;
                s_vendor_next_slot = NULL;
                s_vendor_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
                (void)start_vendor_in_transfer(s_vendor_next_transfer);
                return;
            }
            drop_vendor_next();
        }
#endif
        s_vendor_tx_busy = false;
        s_vendor_tx_timed_out = false;
        s_vendor_zlp_pending = false;
        s_vendor_tx_deadline = 0U;
        if (s_reboot_after_vendor_tx != PROBEX_BOOTLOADER_NONE) {
            s_reboot_requested = s_reboot_after_vendor_tx;
            s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
        }
    }
}

#ifdef PROBEX_USB_POLL_RAMFUNC
PROBER_DEBUG_RAMFUNC
#endif
static void cdc_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)ep;
    /* Ignore old completions while waiting for the controller to drain. */
    if (!s_configured) {
        return;
    }
    const bool deferred = probex_pal_usb_irq_deferred();
    if (deferred && probex_stream_profile() != PROBEX_STREAM_PROFILE_TIMER_PREEMPT) {
        s_cdc_out_deferred_length = nbytes;
        s_cdc_out_deferred = true;
        s_cdc_out_new_packet = true;
        return;
    }
    if (cdc_uart_bridge_usb_out(s_cdc_out_active_buffer, nbytes)) {
        if (deferred) {
            /* The callback is already in foreground. Publish the packet now,
             * and let endpoint service give pending sample IN the first turn. */
            s_cdc_out_arm_pending = true;
        } else {
            (void)arm_cdc_out(busid);
        }
    } else {
        /* Keep ownership of this USB DMA buffer until bridge space is free. */
        s_cdc_out_deferred_length = nbytes;
        s_cdc_out_deferred = true;
    }
}

#ifdef PROBEX_CDC_RX_ZERO_COPY
#ifdef PROBEX_CDC_SHARED_TDI_TDO
PROBER_DEBUG_RAMFUNC
#endif
static void release_cdc_in(uint16_t sent)
{
    void (*const release)(uint16_t) = s_cdc_in_release;
    s_cdc_in_release = NULL;
    s_cdc_in_data = NULL;
    if (release != NULL)
        release(sent);
}
#endif

static void cdc_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    if (!s_configured || !s_cdc_tx_busy) {
        return;
    }
#ifdef PROBEX_CDC_RX_ZERO_COPY
    release_cdc_in((uint16_t)nbytes);
#endif
    if (usb_transfer_requires_zlp(busid, ep, nbytes)) {
        if (probex_pal_usb_irq_deferred()) {
            s_cdc_zlp_pending = true;
            return;
        }
        /* Publish before calling a driver that may complete synchronously. */
        s_cdc_zlp_pending = false;
        s_cdc_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
        if (usbd_ep_start_write(busid, ep, NULL, 0U) < 0) {
            s_cdc_zlp_pending = true;
            ++s_diagnostics.cdc_zlp_retries;
            schedule_endpoint_retry();
        }
    } else {
        s_cdc_tx_busy = false;
        s_cdc_zlp_pending = false;
        s_cdc_tx_deadline = 0U;
    }
}

static struct usbd_endpoint s_vendor_out_ep = {
    .ep_addr = PROBER_USB_VENDOR_OUT_EP,
    .ep_cb = vendor_out_callback,
};
static struct usbd_endpoint s_vendor_in_ep = {
    .ep_addr = PROBER_USB_VENDOR_IN_EP,
    .ep_cb = vendor_in_callback,
};
static struct usbd_endpoint s_cdc_out_ep = {
    .ep_addr = PROBER_USB_CDC_OUT_EP,
    .ep_cb = cdc_out_callback,
};
static struct usbd_endpoint s_cdc_in_ep = {
    .ep_addr = PROBER_USB_CDC_IN_EP,
    .ep_cb = cdc_in_callback,
};

static struct usbd_interface s_vendor_interface;
static struct usbd_interface s_cdc_control_interface;
static struct usbd_interface s_cdc_data_interface;

void usbd_cdc_acm_set_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *line_coding)
{
    (void)busid;
    (void)intf;
    if (s_usb_session == USB_SESSION_CONFIGURED) {
        cdc_uart_bridge_set_line_coding(line_coding);
    }
}

void usbd_cdc_acm_get_line_coding(uint8_t busid, uint8_t intf, struct cdc_line_coding *line_coding)
{
    (void)busid;
    (void)intf;
    cdc_uart_bridge_get_line_coding(line_coding);
}

void usbd_cdc_acm_set_dtr(uint8_t busid, uint8_t intf, bool dtr)
{
    (void)busid;
    (void)intf;
    if (s_usb_session == USB_SESSION_CONFIGURED) {
        cdc_uart_bridge_set_dtr(dtr);
    }
}

void usbd_cdc_acm_set_rts(uint8_t busid, uint8_t intf, bool rts)
{
    (void)busid;
    (void)intf;
    if (s_usb_session == USB_SESSION_CONFIGURED) {
        cdc_uart_bridge_set_rts(rts);
    }
}

static void invalidate_usb_session(void)
{
    s_configured = false;
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    /* A debug session reset preserves DTR. A USB session reset must not. */
    cdc_uart_bridge_set_dtr(false);
#endif
    s_vendor_rx_reset_pending = true;
    s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
    /* A completed reboot ACK still belongs to the main loop. */
    /* Park the pins now. The engine releases the old session in the foreground. */
    s_protocol_reset_requested = true;
#ifdef PROBEX_ARM_WORKER
    if (!arm_worker_abort())
#endif
        debug_transport_emergency_disable();
    cdc_uart_bridge_reset();
}

void probex_usb_vendor_in_aborted(void)
{
#ifdef PROBEX_ARM_WORKER
    drop_vendor_next();
#endif
    /* The port has retired both IN banks, but an aborted reply must
     * neither count as successful delivery nor trigger a reboot. */
    if (s_vendor_tx_slot)
        (void)probex_vendor_tx_slot_release_usb_hw(s_vendor_tx_slot);
    s_vendor_tx_slot = NULL;
    s_vendor_tx_busy = false;
    s_vendor_tx_deadline = 0U;
    s_vendor_zlp_pending = false;
    s_vendor_tx_timed_out = false;
    s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
    s_protocol_reset_requested = true;
}

void probex_usb_on_hw_bus_reset(void)
{
    s_usb_session = USB_SESSION_UNCONFIGURED;
}

bool probex_usb_on_ep0_setup_precheck(uint8_t busid, const uint8_t *setup, bool *need_quiesce)
{
    if (need_quiesce != NULL) {
        *need_quiesce = false;
    }
    const bool set_configuration =
        (setup[0] & (USB_REQUEST_TYPE_MASK | USB_REQUEST_RECIPIENT_MASK)) ==
            (USB_REQUEST_STANDARD | USB_REQUEST_RECIPIENT_DEVICE) &&
        setup[1] == USB_REQUEST_SET_CONFIGURATION;
    if (set_configuration && (setup[0] != 0U || probex_load_le16(&setup[2]) > 1U ||
                             probex_load_le16(&setup[4]) != 0U ||
                             probex_load_le16(&setup[6]) != 0U)) {
        /* An invalid nonzero length can schedule an OUT data stage. */
        usbd_ep_set_stall(busid, USB_CONTROL_OUT_EP0);
        usbd_ep_set_stall(busid, USB_CONTROL_IN_EP0);
        return false;
    }

    /* Both deconfiguration and reselecting configuration 1 end the old
     * session. Drain its DMA before CherryUSB can reopen the endpoints. */
    if (set_configuration && s_usb_session != USB_SESSION_UNCONFIGURED) {
        s_usb_session = USB_SESSION_QUARANTINED;
        invalidate_usb_session();
        if (need_quiesce != NULL) {
            *need_quiesce = true;
        }
    }
    return true;
}

static void usb_event_handler(uint8_t busid, uint8_t event)
{
    (void)busid;
    switch (event) {
    case USBD_EVENT_RESET:
#ifdef PROBEX_BOOT_DEBUG
        probex_board_debug_log("USB RESET\n");
#endif
        ++s_diagnostics.usb_resets;
        s_usb_session = USB_SESSION_QUARANTINED;
        invalidate_usb_session();
        break;
    case USBD_EVENT_DISCONNECTED:
        ++s_diagnostics.usb_disconnects;
        s_vendor_out_start_failed = false;
        if (s_usb_session == USB_SESSION_CONFIGURED) {
            s_usb_session = USB_SESSION_QUARANTINED;
        }
        invalidate_usb_session();
        break;
    case USBD_EVENT_CONFIGURED:
#ifdef PROBEX_BOOT_DEBUG
        probex_board_debug_log("USB CONFIGURED\n");
#endif
        if (s_usb_session == USB_SESSION_UNCONFIGURED) {
            s_usb_session = USB_SESSION_CONFIGURED;
            s_vendor_rx_reset_pending = true;
            s_protocol_reset_requested = true;
        } else {
            /* Reconfiguration alone gives no proof of DMA quiescence. */
            s_usb_session = USB_SESSION_QUARANTINED;
            s_vendor_out_start_failed = true;
            invalidate_usb_session();
        }
        break;
    default:
        break;
    }
}


/* Call with no foreground RX borrow and with the controller idle. */
static void reset_usb_transfers(void)
{
#ifdef PROBEX_ARM_WORKER
    drop_vendor_next();
#endif
    probex_usb_rx_queue_reset(&s_vendor_rx_queue);
    s_vendor_out_active_index = VENDOR_OUT_ACTIVE_INVALID;
    if (s_vendor_tx_slot != NULL) {
        (void)probex_vendor_tx_slot_release_usb_hw(s_vendor_tx_slot);
        s_vendor_tx_slot = NULL;
    }
    s_vendor_tx_busy = false;
    s_vendor_tx_faulted = false;
    s_vendor_tx_abandoned = false;
    s_vendor_tx_timed_out = false;
    s_vendor_out_start_failed = false;
    s_vendor_out_arm_pending = false;
    s_vendor_zlp_pending = false;
    s_vendor_tx_deadline = 0U;
#ifdef PROBEX_CDC_RX_ZERO_COPY
    release_cdc_in(0U);
#endif
    s_cdc_tx_busy = false;
    s_cdc_out_deferred = false;
    s_cdc_out_new_packet = false;
    s_cdc_out_arm_pending = false;
    s_cdc_out_active_buffer = NULL;
    s_cdc_zlp_pending = false;
    s_cdc_out_deferred_length = 0U;
    s_cdc_tx_deadline = 0U;
    s_cdc_in_retry_deadline = 0U;
#if defined(PROBEX_PAL_DEFERRED_USB)
    s_vendor_in_pending.frame = NULL;
    s_cdc_in_pending = false;
#endif
    s_ep_retry_deadline = 0U;
    s_vendor_rx_reset_pending = false;
}


void probex_usb_init(uint8_t busid, uintptr_t reg_base)
{
    for (size_t i = 0U; i < PROBER_USB_RX_QUEUE_BUFFER_COUNT; ++i) {
        s_vendor_out_buffer_ptrs[i] = s_vendor_out_buffers[i];
    }
    probex_usb_rx_queue_init(&s_vendor_rx_queue, s_vendor_out_buffer_ptrs, PROBER_USB_VENDOR_OUT_BUFFER_SIZE);
    reset_usb_transfers();
    probex_vendor_tx_slots_reset();
    s_vendor_rx_overflow = false;
    s_usb_session = USB_SESSION_UNCONFIGURED;
    s_timer_ticks_per_ms = probex_pal_timer_hz() / 1000U;
    if (s_timer_ticks_per_ms == 0U) {
        s_timer_ticks_per_ms = 24000U;
    }
    probex_memset(&s_diagnostics, 0, sizeof(s_diagnostics));
    s_configured = false;
    s_protocol_reset_requested = false;
    s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
    s_reboot_requested = PROBEX_BOOTLOADER_NONE;

    probex_usb_init_identity();
    usbd_desc_register(busid, &probex_usb_descriptor);
    usbd_add_interface(busid, &s_vendor_interface);
    usbd_add_endpoint(busid, &s_vendor_out_ep);
    usbd_add_endpoint(busid, &s_vendor_in_ep);
    usbd_add_interface(busid, usbd_cdc_acm_init_intf(busid, &s_cdc_control_interface));
    usbd_add_interface(busid, usbd_cdc_acm_init_intf(busid, &s_cdc_data_interface));
    usbd_add_endpoint(busid, &s_cdc_out_ep);
    usbd_add_endpoint(busid, &s_cdc_in_ep);
    const int status = usbd_initialize(busid, reg_base, usb_event_handler);
    if (status != 0)
        probex_fatal_reset(PROBER_FAULT_USB_INIT, 0U, (uint32_t)status);
}

#ifdef PROBEX_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
bool probex_usb_is_configured(void)
{
    return s_configured;
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_protocol_reset_pending(void)
{
    return s_protocol_reset_requested || s_vendor_rx_overflow || probex_pal_usb_link_event_pending();
}

probex_usb_reset_guard_t probex_usb_bind_reset_guard(void)
{
    return (probex_usb_reset_guard_t){&s_protocol_reset_requested, &s_vendor_rx_overflow};
}

bool probex_usb_take_protocol_reset_request(void)
{
    uint32_t irq_state = usb_state_lock();
    bool requested = s_protocol_reset_requested || s_vendor_rx_overflow;
    s_protocol_reset_requested = false;
    s_vendor_rx_overflow = false;
    if (requested) {
        s_vendor_tx_faulted = false;
    }
    usb_state_unlock(irq_state);
    return requested;
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_take_vendor_tx_abandoned(void)
{
    if (!s_vendor_tx_abandoned)
        return false;

    uint32_t irq_state = usb_state_lock();
    bool abandoned = s_vendor_tx_abandoned;

    s_vendor_tx_abandoned = false;
    usb_state_unlock(irq_state);
    return abandoned;
}

probex_bootloader_t probex_usb_take_reboot_request(void)
{
    if (s_reboot_requested == PROBEX_BOOTLOADER_NONE)
        return PROBEX_BOOTLOADER_NONE;

    uint32_t irq_state = usb_state_lock();
    probex_bootloader_t requested = s_reboot_requested;

    s_reboot_requested = PROBEX_BOOTLOADER_NONE;
    usb_state_unlock(irq_state);
    return requested;
}

void probex_usb_get_diagnostics(probex_usb_diagnostics_t *diagnostics)
{
    uint32_t irq_state;

    if (diagnostics == NULL) {
        return;
    }
    irq_state = usb_state_lock();
    *diagnostics = s_diagnostics;
    usb_state_unlock(irq_state);
}

#if (defined(PROBEX_ENABLE_ARM_STRICT_DUMP) && PROBEX_ENABLE_ARM) || defined(PROBEX_USB_POLL_RAMFUNC)
PROBER_DEBUG_RAMFUNC __attribute__((noinline))
#elif defined(PROBEX_CDC_SERVICE_IRQ)
PROBER_DEBUG_RAMFUNC
#endif
static void probex_usb_poll_locked(void (*sample_poll)(bool wait))
{
    uint32_t now;

    note_reset_cause();
    now = usb_now();
    note_uptime(now);
    if (probex_pal_usb_link_event_pending())
        return;
    /* Let the engine consume/reset its old session before accepting a new
     * HELLO; otherwise its RX flush could discard the first new packet. */
    if (s_vendor_rx_reset_pending && s_usb_session != USB_SESSION_QUARANTINED && !s_protocol_reset_requested) {
        reset_usb_transfers();
        s_configured = s_usb_session == USB_SESSION_CONFIGURED;
        if (s_configured) {
            if (probex_pal_usb_irq_deferred()) {
                s_vendor_out_arm_pending = true;
                s_cdc_out_arm_pending = true;
            } else {
                (void)arm_vendor_out(PROBER_USB_BUS_ID);
                (void)arm_cdc_out(PROBER_USB_BUS_ID);
            }
        }
        return;
    }
    if (!s_configured) {
        s_vendor_tx_deadline = 0U;
        s_cdc_tx_deadline = 0U;
        return;
    }
    if (s_vendor_tx_busy) {
        if (usb_deadline_expired(now, s_vendor_tx_deadline)) {
            /* No certified endpoint abort/quiescence contract is available.
             * Fail closed: keep USB_HW owned until its actual completion or
             * a controller bus reset that drains DMA and old completions.
             * A consumed notification is NOT permission to recycle DMA memory. */
            s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
            if (!s_vendor_tx_timed_out) {
                s_vendor_tx_timed_out = true;
                s_vendor_tx_abandoned = true;
            }
            s_vendor_tx_deadline = 0U;
            ++s_diagnostics.vendor_tx_watchdogs;
        }
    } else {
        s_vendor_tx_deadline = 0U;
    }
    if (s_cdc_tx_busy) {
        if (usb_deadline_expired(now, s_cdc_tx_deadline)) {
            /* Keep the DMA buffer owned until completion or controller reset.
             * A paused terminal only backpressures the UART bridge. */
            s_cdc_tx_deadline = 0U;
            ++s_diagnostics.cdc_tx_watchdogs;
        }
    } else {
        s_cdc_tx_deadline = 0U;
    }

    if (s_ep_retry_deadline != 0U && !usb_deadline_expired(now, s_ep_retry_deadline)) {
#if defined(PROBEX_PAL_DEFERRED_USB)
        /* A retry on an OUT endpoint must not delay a queued sample IN. */
        if (s_vendor_in_pending.frame == NULL || probex_stream_profile() != PROBEX_STREAM_PROFILE_TIMER_PREEMPT || s_vendor_tx_timed_out)
            return;
#else
        return;
#endif
    } else {
        s_ep_retry_deadline = 0U;
    }
#if defined(PROBEX_PAL_DEFERRED_USB)
    enum {
        vendor_out = 0U, vendor_in, vendor_zlp, cdc_out, cdc_in, cdc_zlp, endpoint_work_count,
    };
    const uint32_t ready =
        ((uint32_t)s_vendor_out_arm_pending << vendor_out) |
        ((uint32_t)(s_vendor_in_pending.frame != NULL && !s_vendor_tx_timed_out) << vendor_in) |
        ((uint32_t)s_vendor_zlp_pending << vendor_zlp) |
        ((uint32_t)(s_cdc_out_arm_pending && !s_cdc_out_deferred && !probex_stream_cdc_out_hold()) << cdc_out) |
        ((uint32_t)s_cdc_zlp_pending << cdc_zlp) |
        ((uint32_t)(s_cdc_in_pending && (s_cdc_in_retry_deadline == 0U ||
                    usb_deadline_expired(now, s_cdc_in_retry_deadline))) << cdc_in);
    if (ready == 0U)
        return;
    const uint32_t after_cursor = ready & (UINT32_MAX << s_endpoint_retry_turn);
    const uint32_t sample_work = ready & ((1U << vendor_in) | (1U << vendor_zlp));
    const uint32_t choice = sample_work != 0U && probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT
        ? sample_work : (after_cursor != 0U ? after_cursor : ready);
    const uint8_t work = (uint8_t)__builtin_ctz(choice);
    /* Endpoint priming begins in its own interval, after housekeeping, qTD
     * retirement and application callbacks have released the foreground.
     */
    if (probex_pal_usb_irq_deferred() && sample_poll != NULL)
        sample_poll(true);
    if (probex_pal_usb_link_event_pending())
        return;
#ifdef PROBEX_CDC_SERVICE_IRQ
    if (!probex_pal_usb_prime_ready())
        return;
#endif
    s_endpoint_retry_turn = (work + 1U) % endpoint_work_count;
    switch (work) {
    case vendor_out:
        (void)arm_vendor_out(PROBER_USB_BUS_ID);
        return;
    case vendor_in: {
        const probex_vendor_tx_usb_transfer_t transfer = s_vendor_in_pending;
        s_vendor_in_pending.frame = NULL;
        (void)start_vendor_in_transfer(transfer);
        return;
    }
    case cdc_out:
        (void)arm_cdc_out(PROBER_USB_BUS_ID);
        return;
    case cdc_in:
#ifdef PROBEX_CDC_SHARED_TDI_TDO
        /* The port may have closed since the timer queued this DMA loan.
         * Only reclaim unsubmitted data. Active transfers belong to USB. */
        if (!probex_board_cdc_tx_ready(cdc_uart_bridge_is_open())) {
            release_cdc_in(0U);
            s_cdc_in_pending = false;
            return;
        }
#endif
        /* Keep the buffer reserved until USB takes ownership. The CDC
         * timer may preempt endpoint priming to try to fill this buffer. */
        __atomic_signal_fence(__ATOMIC_ACQUIRE);
        if (start_cdc_in_transfer(s_cdc_in_pending_length)) {
            __atomic_signal_fence(__ATOMIC_RELEASE);
            s_cdc_in_pending = false;
        }
        return;
    default:
        break;
    }
#else
    (void)sample_poll;
    if (s_vendor_out_arm_pending) {
        (void)arm_vendor_out(PROBER_USB_BUS_ID);
    }
    if (s_cdc_out_arm_pending && !s_cdc_out_deferred) {
        (void)arm_cdc_out(PROBER_USB_BUS_ID);
    }
#endif
#if defined(PROBEX_PAL_DEFERRED_USB)
    if (work == vendor_zlp) {
#else
    if (s_vendor_zlp_pending) {
#endif
        s_vendor_zlp_pending = false;
        s_vendor_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
        if (usbd_ep_start_write(PROBER_USB_BUS_ID, PROBER_USB_VENDOR_IN_EP, NULL, 0U) < 0) {
            s_vendor_zlp_pending = true;
            ++s_diagnostics.vendor_zlp_retries;
            schedule_endpoint_retry();
        }
    }
#if defined(PROBEX_PAL_DEFERRED_USB)
    if (work == cdc_zlp) {
#else
    if (s_cdc_zlp_pending) {
#endif
        s_cdc_zlp_pending = false;
        s_cdc_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
        if (usbd_ep_start_write(PROBER_USB_BUS_ID, PROBER_USB_CDC_IN_EP, NULL, 0U) < 0) {
            s_cdc_zlp_pending = true;
            ++s_diagnostics.cdc_zlp_retries;
            schedule_endpoint_retry();
        }
    }
}

PROBER_DEBUG_RAMFUNC
static size_t probex_usb_vendor_rx_peek_locked(uint8_t **data)
{
    if (s_vendor_rx_reset_pending || probex_pal_usb_link_event_pending()) {
        if (data != NULL) {
            *data = NULL;
        }
        return 0U;
    }
    return probex_usb_rx_queue_peek(&s_vendor_rx_queue, data);
}

#ifdef PROBEX_JTAG_SBA_WRITE_CONTINUATION
PROBER_DEBUG_RAMFUNC
static void prime_vendor_rx_locked(void)
{
    if (s_vendor_out_arm_pending && s_vendor_out_active_index == VENDOR_OUT_ACTIVE_INVALID &&
        s_configured && !s_vendor_out_start_failed && !s_vendor_rx_overflow && !s_vendor_rx_reset_pending &&
        !s_protocol_reset_requested && !probex_pal_usb_irq_deferred() && !probex_pal_usb_link_event_pending()) {
        (void)arm_vendor_out(PROBER_USB_BUS_ID);
    }
}
#endif

PROBER_DEBUG_RAMFUNC
static void probex_usb_vendor_rx_consume_locked(size_t length)
{
    probex_usb_rx_queue_consume(&s_vendor_rx_queue, length);
#ifdef PROBEX_JTAG_SBA_WRITE_CONTINUATION
    prime_vendor_rx_locked();
#endif
}

#if defined(PROBEX_JTAG_FRAME_DMA) && defined(PROBEX_JTAG_SBA_WRITE_CONTINUATION)
PROBER_DEBUG_RAMFUNC
size_t probex_usb_vendor_rx_advance(size_t length, uint8_t **next)
{
    const uint32_t irq_state = usb_state_lock();
    probex_usb_rx_queue_consume(&s_vendor_rx_queue, length);
    const size_t queued = probex_usb_vendor_rx_peek_locked(next);
    if (queued == 0U) {
        prime_vendor_rx_locked();
    }
    usb_state_unlock(irq_state);
    return queued;
}

PROBER_DEBUG_RAMFUNC
void probex_usb_vendor_rx_prime(void)
{
    if (s_vendor_out_arm_pending) {
        const uint32_t irq_state = usb_state_lock();
        prime_vendor_rx_locked();
        usb_state_unlock(irq_state);
    }
}
#endif

static void probex_usb_vendor_rx_flush_locked(void)
{
    probex_usb_rx_queue_flush(&s_vendor_rx_queue);
}

static __attribute__((always_inline)) inline bool probex_usb_vendor_tx_state_ready(void)
{
    return s_configured && !probex_pal_usb_link_event_pending() && !s_vendor_tx_busy && !s_vendor_tx_faulted &&
           !s_vendor_tx_abandoned && s_reboot_requested == PROBEX_BOOTLOADER_NONE;
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_vendor_tx_ready(void)
{
    return probex_usb_vendor_tx_state_ready();
}

static PROBER_DEBUG_RAMFUNC bool start_vendor_in_transfer(probex_vendor_tx_usb_transfer_t transfer)
{
    probex_usb_latency_mark(PROBEX_USB_SUBMIT, transfer.frame);
    paced_trace_event(PACED_TRACE_USB_BEGIN, transfer.length);
#ifdef PROBEX_SCHED_AUDIT
    probex_stream_audit_usb_submit(transfer.frame, transfer.length);
#endif
    if (usbd_ep_start_write(PROBER_USB_BUS_ID, PROBER_USB_VENDOR_IN_EP, transfer.frame, transfer.length) < 0) {
        s_vendor_tx_busy = false;
        s_vendor_tx_deadline = 0U;
        (void)probex_vendor_tx_slot_release_usb_hw(s_vendor_tx_slot);
        s_vendor_tx_slot = NULL;
        s_vendor_tx_faulted = true;
        s_protocol_reset_requested = true;
        s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
        return false;
    }
    probex_usb_latency_mark(PROBEX_USB_ARMED, NULL);
    paced_trace_event(PACED_TRACE_USB_ARMED, transfer.length);
    return true;
}

#ifdef PROBEX_ARM_WORKER
bool probex_usb_can_chain(const probex_vendor_tx_slot_t *slot)
{
    if (!slot || !s_configured || s_vendor_next_slot || !s_vendor_tx_busy || s_vendor_tx_timed_out ||
        s_vendor_tx_abandoned || s_vendor_tx_faulted || s_protocol_reset_requested ||
        probex_pal_usb_link_event_pending() || probex_vendor_tx_slot_frame_count(slot) < 2)
        return false;
    const uint8_t *a = probex_vendor_tx_slot_frame(s_vendor_tx_slot);
    const uint8_t *b = probex_vendor_tx_slot_frame(slot);
    return a && b && a[0] == PROBER_TUNNEL_ARM && a[1] == (PROBER_FRAME_STREAM | PROBER_FRAME_MORE) &&
           a[6] == ARM_OP_SAMPLE_STREAM && b[6] == a[6] && probex_load_le32(a) == probex_load_le32(b);
}
#endif

PROBER_DEBUG_RAMFUNC
static bool probex_usb_vendor_submit_slot_locked(probex_vendor_tx_slot_t *slot, probex_bootloader_t reboot_after_tx)
{
    probex_vendor_tx_usb_transfer_t transfer;

#ifdef PROBEX_ARM_WORKER
    if (reboot_after_tx == PROBEX_BOOTLOADER_NONE && probex_usb_can_chain(slot)) {
        s_vendor_next_transfer = probex_vendor_tx_slot_prepare_usb(slot);
        if (!s_vendor_next_transfer.frame)
            return false;
        s_vendor_next_slot = slot;
        return true;
    }
#endif
    if (!probex_usb_vendor_tx_state_ready()) {
        return false;
    }


    /* Stage call arguments in stable state before preparing the slot. This
     * avoids keeping them live across the slot handoff call, while preserving
     * the synchronous-completion rule for usbd_ep_start_write(). */
    s_vendor_tx_slot = slot;
    s_reboot_after_vendor_tx = reboot_after_tx;
    s_vendor_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
    transfer = probex_vendor_tx_slot_prepare_usb(s_vendor_tx_slot);
    if (transfer.frame == NULL) {
        s_vendor_tx_deadline = 0U;
        s_vendor_tx_slot = NULL;
        s_reboot_after_vendor_tx = PROBEX_BOOTLOADER_NONE;
        return false;
    }

    /* Slot preparation publishes USB ownership before arming the endpoint.
     * Publish all completion metadata before the driver call as a controller
     * may invoke the completion callback synchronously. */
    s_vendor_tx_busy = true;
#if defined(PROBEX_PAL_DEFERRED_USB)
    if (probex_pal_usb_irq_deferred() && probex_stream_profile() != PROBEX_STREAM_PROFILE_TIMER_PREEMPT) {
        s_vendor_in_pending = transfer;
        return true;
    }
#endif
    return start_vendor_in_transfer(transfer);
}

#ifdef PROBEX_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
bool probex_usb_cdc_tx_ready(void)
{
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    if (!probex_board_cdc_tx_ready(cdc_uart_bridge_is_open()))
        return false;
#endif
    return s_configured && !probex_pal_usb_link_event_pending() && !s_cdc_tx_busy &&
#if defined(PROBEX_PAL_DEFERRED_USB)
           !s_cdc_in_pending &&
#endif
           (s_cdc_in_retry_deadline == 0U || usb_deadline_expired(usb_now(), s_cdc_in_retry_deadline));
}

#ifdef PROBEX_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static bool start_cdc_in_transfer(uint16_t length)
{
    s_cdc_in_retry_deadline = 0U;
    s_cdc_tx_busy = true;
    s_cdc_tx_deadline = usb_deadline_after_ms(USB_TX_WATCHDOG_MS);
#ifdef PROBEX_CDC_RX_ZERO_COPY
    const uint8_t *const data = s_cdc_in_data;
#else
    const uint8_t *const data = s_cdc_in_buffer;
#endif
    if (usbd_ep_start_write(PROBER_USB_BUS_ID, PROBER_USB_CDC_IN_EP, data, length) < 0) {
        s_cdc_tx_busy = false;
        s_cdc_tx_deadline = 0U;
        s_cdc_in_retry_deadline = usb_deadline_after_ms(USB_EP_RETRY_INTERVAL_MS);
        ++s_diagnostics.cdc_in_retries;
        return false;
    }
    return true;
}

#ifdef PROBEX_CDC_RX_ZERO_COPY
#ifdef PROBEX_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
bool probex_usb_cdc_submit_borrowed(const uint8_t *data, uint16_t length, void (*release)(uint16_t))
{
    const uint32_t irq = usb_state_lock();
    const bool ready = length != 0U && length <= PROBER_USB_CDC_IN_BATCH_BYTES && probex_usb_cdc_tx_ready();
    if (ready) {
        s_cdc_in_data = data;
        s_cdc_in_release = release;
        s_cdc_in_pending_length = length;
        __atomic_signal_fence(__ATOMIC_RELEASE);
        s_cdc_in_pending = true;
    }
    usb_state_unlock(irq);
    return ready;
}
#else
static bool probex_usb_cdc_submit_locked(const uint8_t *data, size_t length)
{
    if (!probex_usb_cdc_tx_ready() || (length > sizeof(s_cdc_in_buffer)))
        return false;
    probex_memcpy(s_cdc_in_buffer, data, length);
#if defined(PROBEX_PAL_DEFERRED_USB)
    if (probex_pal_usb_irq_deferred()) {
        s_cdc_in_pending_length = (uint16_t)length;
        s_cdc_in_pending = true;
        return true;
    }
#endif
    return start_cdc_in_transfer((uint16_t)length);
}

#endif

static __attribute__((noinline)) void resume_deferred_cdc_out(void)
{
    const uint32_t irq_state = usb_state_lock();

    s_cdc_out_new_packet = false;
    if (s_configured && !probex_pal_usb_link_event_pending() && s_cdc_out_deferred &&
        cdc_uart_bridge_usb_out(s_cdc_out_active_buffer, s_cdc_out_deferred_length)) {
        s_cdc_out_deferred = false;
        s_cdc_out_deferred_length = 0U;
        if (probex_pal_usb_irq_deferred())
            s_cdc_out_arm_pending = true;
        else if (s_configured)
            (void)arm_cdc_out(PROBER_USB_BUS_ID);
    }
    usb_state_unlock(irq_state);
}

PROBER_DEBUG_RAMFUNC
void probex_usb_poll(void (*sample_poll)(bool wait))
{
#if defined(PROBEX_PAL_DEFERRED_USB)
    bool serviced = probex_pal_usb_poll();
#if defined(PROBEX_ENABLE_ARM_STRICT_DUMP) && PROBEX_ENABLE_ARM
    /* Separate controller event polling from endpoint maintenance. */
    serviced = serviced || probex_stream_is_active();
#endif
    if (serviced && sample_poll != NULL)
        sample_poll(true);
#else
    (void)sample_poll;
#endif
    uint32_t irq_state = usb_state_lock();
    probex_usb_poll_locked(sample_poll);
    usb_state_unlock(irq_state);
}

void probex_usb_poll_during_transfer(void)
{
    uint32_t irq_state = usb_state_lock();
    if (!s_vendor_rx_reset_pending)
        probex_usb_poll_locked(NULL);
    usb_state_unlock(irq_state);
}

PROBER_DEBUG_RAMFUNC
size_t probex_usb_vendor_rx_peek(uint8_t **data)
{
#ifdef PROBEX_USB_SHORT_RX_LOCK
    /* Bound the all-IRQ lock to ring metadata only. Streaming keeps
     * the existing priority mask so timer events can preempt. */
    if (!probex_pal_usb_irq_deferred() && !probex_stream_is_active()) {
        const uint32_t state = probex_pal_irq_lock();
        const size_t ready = probex_usb_vendor_rx_peek_locked(data);
        probex_pal_irq_unlock(state);
        return ready;
    }
#endif
    uint32_t irq_state = usb_state_lock();
    size_t result = probex_usb_vendor_rx_peek_locked(data);
    usb_state_unlock(irq_state);
    return result;
}


PROBER_DEBUG_RAMFUNC
void probex_usb_vendor_rx_consume(size_t length)
{
#if defined(PROBEX_USB_SHORT_RX_LOCK)
    if (!probex_pal_usb_irq_deferred() && !probex_stream_is_active()) {
        const uint32_t state = probex_pal_irq_lock();
        /* Check under the lock. If OUT ran out of free slots, the
         * regular path also primes the endpoint outside this lock. */
        if (!s_vendor_out_arm_pending) {
            probex_usb_rx_queue_consume(&s_vendor_rx_queue, length);
            probex_pal_irq_unlock(state);
            return;
        }
        probex_pal_irq_unlock(state);
    }
#endif
    uint32_t irq_state = usb_state_lock();
    probex_usb_vendor_rx_consume_locked(length);
    usb_state_unlock(irq_state);
}

void probex_usb_vendor_rx_flush(void)
{
    uint32_t irq_state = usb_state_lock();
    probex_usb_vendor_rx_flush_locked();
    usb_state_unlock(irq_state);
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_vendor_submit_slot(probex_vendor_tx_slot_t *slot, probex_bootloader_t reboot_after_tx)
{
    uint32_t irq_state = usb_state_lock();
    bool result = probex_usb_vendor_submit_slot_locked(slot, reboot_after_tx);
    usb_state_unlock(irq_state);
    return result;
}

#ifndef PROBEX_CDC_RX_ZERO_COPY
PROBER_DEBUG_RAMFUNC
bool probex_usb_cdc_submit(const uint8_t *data, size_t length)
{
    uint32_t irq_state = usb_state_lock();
    bool result = probex_usb_cdc_submit_locked(data, length);
    usb_state_unlock(irq_state);
    return result;
}
#endif

PROBER_DEBUG_RAMFUNC
void probex_usb_cdc_out_resume(bool bridge_space_changed)
{
    if (s_cdc_out_deferred && (s_cdc_out_new_packet || bridge_space_changed))
        resume_deferred_cdc_out();
}
