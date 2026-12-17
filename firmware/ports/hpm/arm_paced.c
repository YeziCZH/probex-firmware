/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "tunnel_arm.h"
#include "tunnel_control.h"

#if PROBEX_ENABLE_ARM

#include "arm_dap.h"
#include "arm_jtag.h"
#include "board_hal.h"
#include "cdc_uart_bridge.h"
#ifdef PROBEX_HSLINK_WCH
#include "board_pins.h"
#else
#include "board_pins_evk.h"
#endif
#include "debug_transport.h"
#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_paced_timer.h"
#include "probex_isr_context.h"
#include "probex_memory.h"
#include "probex_paced_engine.h"
#include "probex_stream.h"
#include "probex_usb.h"
#include "probex_vendor_tx_slots.h"
#include "probex_watchdog.h"

static const probex_stream_ops_t s_stream_ops;

enum {
    request_header = 13U,
    response_header = 20U,
    region_bytes = 6U,
    max_regions = 16U,
    slot_bytes = 4096U,
    sample_offset = PROBER_FRAME_HEADER_SIZE + response_header,
#ifdef PROBEX_HSLINK_WCH
    slots = 4U,
    timer_tx_slots = 2U,
    timer_dlm_slots = 6U,
    timer_slots = 14U,
    timer_cdc_hold_frames = 4U,
    timer_group_cdc_hold_frames = 3U,
    timer_word_period_20mhz_us = 6U,
    timer_sample_bytes = 12U,
    timer_frame_samples = slot_bytes / timer_sample_bytes,
    timer_stream_min_words = 340U,
#else
    slots = 3U,
#endif
    max_windows = 2U * max_regions + slot_bytes / ARM_DAP_SAMPLE_WINDOW_BYTES,
    cycles_per_us = PROBER_BOARD_CPU_CLOCK_HZ / 1000000U,
    guard_cycles = PROBER_BOARD_CPU_CLOCK_HZ / 400000U,
    short_period = 32U * cycles_per_us,
    fixed_deferred_period = 160U * cycles_per_us,
    foreground_runway = 16U * cycles_per_us,
    fixed_short_runway = 8U * cycles_per_us,
    /* Leave room for IRQ entry jitter before launching the fixed SWD packet. */
    timer_word_lead = cycles_per_us * 17U / 10U,
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    /* Five 54-clock packets and the software turnarounds at 30 MHz. */
    rtt_slot_cycles = 9000U,
    rtt_min_period_us = 33U,
#endif
};

typedef struct {
    uint8_t frame[sample_offset + slot_bytes];
} __attribute__((aligned(PROBER_VENDOR_TX_DMA_ALIGNMENT))) arm_sample_slot_t;

#ifdef PROBEX_HSLINK_WCH
/* With a fixed period, the original timestamp is the scheduled cycle plus
 * the measured lateness. The deadline check bounds it to a single byte. */
_Static_assert(cycles_per_us * timer_word_period_20mhz_us / 20U <= UINT8_MAX, "Timer lateness must fit in one byte");
typedef struct {
    uint32_t value[timer_frame_samples];
    uint8_t late[timer_frame_samples];
} arm_timer_sample_slot_t;

PROBER_NONCACHEABLE_BSS(PROBER_VENDOR_TX_DMA_ALIGNMENT)
static union {
    arm_sample_slot_t normal[slots];
    struct {
        arm_sample_slot_t tx[timer_tx_slots];
        arm_timer_sample_slot_t capture[timer_dlm_slots];
    } timer;
} s_records;

PROBER_AHB_DMA
static arm_timer_sample_slot_t s_timer_records[timer_slots - timer_dlm_slots];

static inline ATTR_ALWAYS_INLINE arm_timer_sample_slot_t *timer_sample_slot(unsigned slot)
{
    return slot < timer_dlm_slots ? &s_records.timer.capture[slot] : &s_timer_records[slot - timer_dlm_slots];
}
#else
PROBER_NONCACHEABLE_BSS(PROBER_VENDOR_TX_DMA_ALIGNMENT)
static struct {
    arm_sample_slot_t normal[slots];
} s_records;
#endif

static struct {
    arm_dap_sample_window_t windows[max_windows];
    unsigned window_count;
    unsigned ap;
    unsigned total;
    unsigned stride;
    unsigned frame;
    unsigned issued;
    volatile unsigned ready;
    volatile unsigned sent;
    unsigned write_slot;
    unsigned write_index;
    unsigned read_slot;
    uint8_t *pending;
    uint64_t origin;
    uint64_t due;
    uint32_t period;
    uint32_t lead;
    uint32_t opened_at;
    uint32_t handled;
    uint32_t late_cycles;
    uint8_t timeout_reason;
    volatile uint64_t first_event;
    volatile uint32_t events;
    probex_status_t status;
    bool jtag;
    bool fixed;
    bool guard;
    bool timer_io_ready;
    bool timer_started;
    volatile bool running;
    bool active;
#ifdef PROBEX_HSLINK_WCH
    bool timer_word;
    uint8_t timer_words;
    uint8_t timer_first_lane;
    uint8_t timer_word_offset;
    volatile bool timer_done;
    uint32_t timer_tick_cycles;
    probex_status_t timer_status;
    uint32_t max_timer_slot_cycles;
    uint64_t next_frame_due;
#endif
} s_capture;

#ifdef PROBEX_ENABLE_ARM_PACED_RTT
static struct {
    uint32_t address;
    uint32_t word;
    bool write;
    probex_status_t status;
    volatile bool pending;
} s_paced_rtt;
#endif

static inline bool link_reset_pending(void)
{
    return probex_usb_protocol_reset_pending() ||
        (HPM_USB0->USBSTS & USB_USBSTS_URI_MASK) != 0U;
}

static inline void wait_until(uint32_t deadline)
{
    while ((int32_t)(probex_pal_cycles32_now() - deadline) < 0) {
    }
}

#ifdef PROBEX_SCHED_AUDIT
static uint32_t s_timer_uart_bytes;
static uint32_t s_timer_uart_cycles;
static uint32_t s_timer_uart_captures;
#ifdef PROBEX_HSLINK_WCH
static uint32_t s_timer_uart_start;
enum {
    sample_to_submit, submit_to_irq, irq_to_release, sample_to_release,
    frames_released, irq_frames, ring_overflows, busy_slot_overflows,
    overflow_issued, overflow_queued, overflow_oldest_cycles,
};
static uint32_t s_usb_peaks[ARM_PACED_USB_AUDIT_COUNT];
static uint32_t s_usb_last_sample;
static uint32_t s_usb_submitted;
static volatile uint32_t s_usb_completed;
static volatile bool s_usb_sample_in_flight;

void arm_paced_usb_audit_submit(const uint8_t *frame, uint16_t length)
{
    s_usb_sample_in_flight = false;
    if (!s_capture.timer_word || length < sample_offset + s_capture.stride ||
        frame[0] != PROBER_TUNNEL_ARM || frame[PROBER_FRAME_HEADER_SIZE - 2U] != ARM_OP_STRICT_DUMP ||
        frame[PROBER_FRAME_HEADER_SIZE - 1U] != PROBER_STATUS_OK) {
        return;
    }
    s_usb_last_sample = probex_load_le32(frame + length - s_capture.stride);
    s_usb_submitted = probex_pal_cycles32_now();
    s_usb_peaks[sample_to_submit] = MAX(s_usb_peaks[sample_to_submit], s_usb_submitted - s_usb_last_sample);
    s_usb_completed = 0U;
    s_usb_sample_in_flight = true;
}

PROBER_DEBUG_RAMFUNC void arm_paced_usb_audit_irq(void)
{
    if (s_usb_sample_in_flight && s_usb_completed == 0U)
        s_usb_completed = probex_pal_cycles32_now();
}

void arm_paced_usb_audit_release(void)
{
    if (!s_usb_sample_in_flight)
        return;
    const uint32_t now = probex_pal_cycles32_now();
    const uint32_t completed = s_usb_completed;
    s_usb_sample_in_flight = false;
    if (completed != 0U) {
        s_usb_peaks[submit_to_irq] = MAX(s_usb_peaks[submit_to_irq], completed - s_usb_submitted);
        s_usb_peaks[irq_to_release] = MAX(s_usb_peaks[irq_to_release], now - completed);
        ++s_usb_peaks[irq_frames];
    }
    s_usb_peaks[sample_to_release] = MAX(s_usb_peaks[sample_to_release], now - s_usb_last_sample);
    ++s_usb_peaks[frames_released];
}

void arm_paced_usb_audit_read(uint32_t stats[ARM_PACED_USB_AUDIT_COUNT], bool clear)
{
    for (unsigned i = 0U; i < ARM_PACED_USB_AUDIT_COUNT; ++i) {
        stats[i] = s_usb_peaks[i];
        if (clear)
            s_usb_peaks[i] = 0U;
    }
}
#endif

void arm_paced_timer_uart_audit(uint32_t stats[3], bool clear)
{
    stats[0] = s_timer_uart_bytes;
    stats[1] = s_timer_uart_cycles;
    stats[2] = s_timer_uart_captures;
    if (clear) {
        s_timer_uart_bytes = 0U;
        s_timer_uart_cycles = 0U;
        s_timer_uart_captures = 0U;
    }
}
#endif

#ifdef PROBEX_ENABLE_ARM_PACED_RTT
bool arm_paced_rtt_available(uint32_t hz, uint8_t ap)
{
    return !s_capture.jtag && s_capture.running && s_capture.timer_started && s_capture.timer_word && s_capture.timer_words == 1U &&
        !s_capture.timer_done && hz == 30000000U && ap == s_capture.ap &&
        s_capture.period >= rtt_min_period_us * cycles_per_us;
}

probex_status_t arm_paced_rtt_memory(uint32_t address, unsigned words,
                                      const uint8_t *write, uint8_t *read)
{
    while (words--) {
        /* Service USB and CDC between RTT words, with no RTT work published
         * to the timer. Avoid reentering the protocol handler or advancing
         * capture in foreground. */
        probex_usb_poll(NULL);
        cdc_uart_bridge_poll(NULL);
        probex_watchdog_progress();

        if (link_reset_pending())
            return PROBER_STATUS_CANCELLED;
        if (s_capture.timer_done)
            return s_capture.timer_status == PROBER_STATUS_OK ? PROBER_STATUS_CANCELLED : s_capture.timer_status;

        s_paced_rtt.address = address;
        s_paced_rtt.write = write != NULL;
        if (write)
            s_paced_rtt.word = probex_load_le32(write);
        __atomic_signal_fence(__ATOMIC_RELEASE);
        s_paced_rtt.pending = true;
        const uint32_t start = probex_pal_cycles32_now();
        while (s_paced_rtt.pending) {
            if (s_capture.timer_done || link_reset_pending() ||
                probex_pal_cycles32_now() - start >= 4U * s_capture.period) {
                /* The timer may have completed the access since the deadline
                 * check. Keep its result, especially for an RTT cursor write. */
                const uint32_t irq = probex_pal_irq_lock();
                const bool cancelled = s_paced_rtt.pending;
                if (cancelled) {
                    s_paced_rtt.pending = false;
                }
                probex_pal_irq_unlock(irq);
                if (cancelled) {
                    if (link_reset_pending())
                        return PROBER_STATUS_CANCELLED;
                    if (s_capture.timer_done)
                        return s_capture.timer_status == PROBER_STATUS_OK ? PROBER_STATUS_CANCELLED : s_capture.timer_status;
                    return PROBER_STATUS_TIMEOUT;
                }
                break;
            }
        }
        __atomic_signal_fence(__ATOMIC_ACQUIRE);
        if (s_paced_rtt.status != PROBER_STATUS_OK)
            return s_paced_rtt.status;
        if (write)
            write += 4U;
        else {
            probex_store_le32(read, s_paced_rtt.word);
            read += 4U;
        }
        address += 4U;
    }
    return PROBER_STATUS_OK;
}

static PROBER_DEBUG_RAMFUNC __attribute__((noinline))
probex_status_t capture_rtt_word(void)
{
    enum { dp_rdbuff = 0x0eU, ap_tar = 0x05U, ap_drw_read = 0x0fU, ap_drw_write = 0x0dU };
    /* An AP write would discard the preceding posted read. Retire the
     * sample first, and retire the RTT access before restoring TAR. */
    uint32_t sample;
    uint32_t discarded;
    uint32_t address = s_paced_rtt.address;
    const bool write = s_paced_rtt.write;
    const bool transferred = probex_hpm_swd_timed_transfer(dp_rdbuff, &sample) &&
        probex_hpm_swd_timed_transfer(ap_tar, &address) &&
        probex_hpm_swd_timed_transfer(write ? ap_drw_write : ap_drw_read, &s_paced_rtt.word) &&
        probex_hpm_swd_timed_transfer(dp_rdbuff, write ? &discarded : &s_paced_rtt.word);
    const bool restored = transferred && probex_hpm_swd_timed_transfer(ap_tar, &s_capture.windows[0].address);
    if (transferred) {
        *(uint32_t *)s_capture.pending = sample;
        s_capture.pending = NULL;
    }
    /* A confirmed cursor update still owes the host its payload if restoring
     * the capture address failed. The stream reports that fault separately. */
    s_paced_rtt.status = transferred ? PROBER_STATUS_OK : PROBER_STATUS_IO_FAULT;
    __atomic_signal_fence(__ATOMIC_RELEASE);
    s_paced_rtt.pending = false;
    return restored ? PROBER_STATUS_OK : PROBER_STATUS_IO_FAULT;
}
#endif

#ifdef PROBEX_HSLINK_WCH
static PROBER_DEBUG_RAMFUNC void capture_timer_word(void)
{
    const uint32_t tick_cycles = s_capture.timer_tick_cycles;
    const unsigned offset = s_capture.timer_word_offset;
    const unsigned words = s_capture.timer_words;
    probex_status_t status = PROBER_STATUS_OK;
    if (link_reset_pending()) {
        status = PROBER_STATUS_CANCELLED;
        goto stop;
    }
    if (probex_paced_buffer_full(s_capture.issued, s_capture.sent, s_capture.frame, timer_slots)) {
#ifdef PROBEX_SCHED_AUDIT
        ++s_usb_peaks[ring_overflows];
        s_usb_peaks[overflow_issued] = s_capture.issued;
        s_usb_peaks[overflow_queued] = s_capture.sent;
        if (s_capture.ready - s_capture.sent >= s_capture.frame) {
            const unsigned last = s_capture.frame - 1U;
            const uint32_t oldest = (uint32_t)s_capture.origin + (s_capture.sent + last) * s_capture.period +
                timer_sample_slot(s_capture.read_slot)->late[last * words];
            const uint32_t age = probex_pal_cycles32_now() - oldest;
            s_usb_peaks[overflow_oldest_cycles] = MAX(s_usb_peaks[overflow_oldest_cycles], age);
        }
#endif
        status = PROBER_STATUS_OVERFLOW;
        goto stop;
    }
    const uint32_t lead = s_capture.lead;
    if (s_capture.origin == 0U) {
#ifdef PROBEX_SCHED_AUDIT
        s_timer_uart_start = probex_hpm_cdc_tx_completed_bytes();
#endif
        s_capture.origin = probex_pal_cycles_now() + lead;
        s_capture.due = s_capture.origin;
    }
    const uint32_t due = (uint32_t)s_capture.due;
    wait_until(due);
    const uint32_t late = probex_pal_cycles32_now() - due;
    if (late > MIN(tick_cycles / 20U, UINT8_MAX)) {
        s_capture.timeout_reason = 3U;
        s_capture.late_cycles = late;
        status = PROBER_STATUS_TIMEOUT;
        goto stop;
    }

    uint32_t value;
    const unsigned lane = s_capture.timer_first_lane + offset;
    bool read;
    if (s_capture.jtag)
        read = arm_jtag_timer_read(lane, &value);
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    else if (words == 1U && s_capture.period >= rtt_min_period_us * cycles_per_us)
        read = probex_hpm_swd_timed_transfer(0x0fU, &value);
#endif
    else
        read = probex_hpm_swd_timed_word(lane, &value);
    if (!read) {
        status = PROBER_STATUS_IO_FAULT;
        goto stop;
    }
    arm_timer_sample_slot_t *const record = timer_sample_slot(s_capture.write_slot);
    record->late[s_capture.write_index] = (uint8_t)late;
    if (s_capture.pending != NULL) {
        /* The timer always posts into the aligned value array. */
        *(uint32_t *)s_capture.pending = value;
    }
    s_capture.pending = (uint8_t *)&record->value[s_capture.write_index];
    s_capture.due += tick_cycles;
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    if (s_paced_rtt.pending && (s_capture.total == 0U || s_capture.issued + 1U < s_capture.total) &&
        (int32_t)((uint32_t)s_capture.due - lead - probex_pal_cycles32_now()) >= rtt_slot_cycles) {
        status = capture_rtt_word();
        if (status != PROBER_STATUS_OK)
            goto stop;
    }
#endif
    if (++s_capture.write_index == s_capture.frame * words) {
        s_capture.write_index = 0U;
        s_capture.write_slot = probex_paced_next_slot(s_capture.write_slot, timer_slots);
    }
    const uint32_t duration = probex_pal_cycles32_now() - due + lead;
    if (duration >= tick_cycles) {
        s_capture.timeout_reason = 4U;
        s_capture.late_cycles = duration;
        status = PROBER_STATUS_TIMEOUT;
        goto stop;
    }
    if (duration > s_capture.max_timer_slot_cycles) {
        s_capture.max_timer_slot_cycles = duration;
    }
    /* The first request of this group returns the last word of the previous
     * group. No frame may include a group until that word has arrived. */
    if (offset == 0U) {
        __atomic_signal_fence(__ATOMIC_RELEASE);
        s_capture.ready = s_capture.issued;
    }
    if (offset + 1U < words) {
        s_capture.timer_word_offset = (uint8_t)(offset + 1U);
        return;
    }
    s_capture.timer_word_offset = 0U;
    ++s_capture.issued;
    if (s_capture.total == 0U || s_capture.issued != s_capture.total) {
        return;
    }
#ifdef PROBEX_SCHED_AUDIT
    s_timer_uart_bytes += probex_hpm_cdc_tx_completed_bytes() - s_timer_uart_start;
    s_timer_uart_cycles += (uint32_t)(s_capture.due - s_capture.origin) - tick_cycles;
    ++s_timer_uart_captures;
#endif
stop:
    hpm_paced_timer_stop(HPM_PACED_TIMER_0);
    s_capture.timer_status = status;
    __atomic_signal_fence(__ATOMIC_RELEASE);
    s_capture.timer_done = true;
}
#endif

/* Regular samples use the foreground; word-paced capture owns the wire in the timer ISR. */
static PROBER_DEBUG_RAMFUNC void capture_timer_event(void *ctx)
{
    (void)ctx;
    if (!s_capture.running || !s_capture.timer_started)
        return;
#ifdef PROBEX_HSLINK_WCH
    if (s_capture.timer_word) {
        if (!s_capture.timer_done)
            capture_timer_word();
        return;
    }
#endif
    if (s_capture.events == 0U)
        s_capture.first_event = probex_pal_cycles_now();
    ++s_capture.events;
}

static void finish_capture(probex_status_t status)
{
    hpm_paced_timer_stop(HPM_PACED_TIMER_0);
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (s_capture.timer_word)
        probex_hpm_cdc_dma_set_polled(false);
#endif
    probex_hpm_set_sampling_irq_active(false);
    const bool stopping = s_capture.jtag && status == PROBER_STATUS_CANCELLED && !link_reset_pending();
    if (s_capture.fixed) {
#ifdef PROBEX_HSLINK_WCH
        if (s_capture.timer_word) {
#ifdef PROBEX_SCHED_AUDIT
            probex_sched_record_span(PROBEX_SCHED_AUDIT_STREAM_TIMER_SLOT, s_capture.max_timer_slot_cycles);
#endif
        }
#endif
        /* Stop the timer before draining the final posted JTAG read.
         * Cancellation must also restore SELECT and CSW for the next use. */
        if ((status == PROBER_STATUS_OK || stopping) && s_capture.pending != NULL) {
            const probex_status_t drained = arm_dap_sample_flush(s_capture.pending);
            if (drained != PROBER_STATUS_OK)
                status = drained;
        }
        /* A failed timed packet may leave SWDIO in turnaround. Release
         * the transport without issuing a new AP request in that case. */
#ifdef PROBEX_HSLINK_WCH
        if (!s_capture.timer_word || status == PROBER_STATUS_OK || (stopping && status == PROBER_STATUS_CANCELLED))
#endif
        {
            const probex_status_t cleanup = arm_dap_sample_end((uint8_t)s_capture.ap, false);
            if (cleanup != PROBER_STATUS_OK && (status == PROBER_STATUS_OK || stopping))
                status = cleanup;
        }
    }
    if (s_capture.jtag && status != PROBER_STATUS_OK && !(stopping && status == PROBER_STATUS_CANCELLED))
        debug_transport_release();
    arm_dap_close_batch();
    if (status == PROBER_STATUS_OK)
        s_capture.ready = s_capture.issued;
    s_capture.status = status;
    s_capture.running = false;
}

PROBER_DEBUG_RAMFUNC
bool arm_paced_active(void)
{
    return s_capture.active;
}

PROBER_DEBUG_RAMFUNC
bool arm_paced_timer_mode(void)
{
#ifdef PROBEX_HSLINK_WCH
    return s_capture.active && s_capture.timer_word;
#else
    return false;
#endif
}

PROBER_DEBUG_RAMFUNC
bool arm_paced_cdc_out_hold(void)
{
#ifdef PROBEX_HSLINK_WCH
    if (!arm_paced_timer_mode() || !s_capture.running) {
        return false;
    }
    const unsigned hold_frames = s_capture.timer_words == 1U ? timer_cdc_hold_frames : timer_group_cdc_hold_frames;
    return s_capture.ready - s_capture.sent >= hold_frames * s_capture.frame;
#else
    return false;
#endif
}

void arm_paced_abort(probex_status_t status)
{
    if (s_capture.running)
        finish_capture(status);
    else if (s_capture.active)
        s_capture.status = status;
}

void arm_paced_reset(void)
{
    arm_paced_abort(PROBER_STATUS_CANCELLED);
    s_capture.active = false;
    probex_stream_unregister(&s_stream_ops, NULL);
}

static void prepare_timer_io(void)
{
    probex_hpm_set_sampling_irq_active(true);
    const uint32_t irq = probex_pal_irq_lock();
    /* A posted word has a short wire phase even at moderate periods. Keep
     * SDK endpoint callbacks out of its deadline window and service the
     * deferred events in the existing foreground checkpoints. */
    probex_hpm_usb_set_deferred(s_capture.period <= short_period ||
        (s_capture.guard && s_capture.period <= fixed_deferred_period));
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (s_capture.timer_word)
        probex_hpm_cdc_dma_set_polled(true);
#endif
    s_capture.opened_at = probex_pal_cycles32_now();
    s_capture.timer_io_ready = true;
    probex_pal_irq_unlock(irq);
}

static void start_timer(void)
{
    if (!s_capture.timer_io_ready)
        prepare_timer_io();
    const uint32_t irq = probex_pal_irq_lock();
    s_capture.opened_at = probex_pal_cycles32_now();
    s_capture.timer_started = true;
    hpm_paced_timer_start(HPM_PACED_TIMER_0, capture_timer_event, NULL);
    probex_pal_irq_unlock(irq);
}

static PROBER_DEBUG_RAMFUNC void capture_tick(bool wait)
{
    if (!s_capture.running)
        return;
    if (link_reset_pending()) {
        finish_capture(PROBER_STATUS_CANCELLED);
        return;
    }
    /* Word mode starts from the stream service checkpoint. Starting at an
     * arbitrary scheduler poll can interrupt the board's first XIP access
     * before the frame service has had a turn. */
    if (!s_capture.timer_started) {
#ifdef PROBEX_HSLINK_WCH
        if (s_capture.timer_word)
            return;
#endif
        start_timer();
    }
#ifdef PROBEX_HSLINK_WCH
    if (s_capture.timer_word) {
        if (s_capture.timer_done) {
            __atomic_signal_fence(__ATOMIC_ACQUIRE);
            finish_capture(s_capture.timer_status);
        }
        return;
    }
#endif
    /* A checkpoint near the next edge waits for it. Give a posted-word
     * stream more than one service step between fast samples when there is
     * runway, so frame submission can keep up with acquisition. */
    const bool short_capture = s_capture.period <= short_period;
    const bool fixed_short = s_capture.guard && short_capture;
    const uint32_t runway = fixed_short ? fixed_short_runway : foreground_runway;
    const bool due_soon = s_capture.handled != 0U &&
        (int32_t)((uint32_t)s_capture.due - probex_pal_cycles32_now()) <= (int32_t)runway;
    const bool wait_for_tick = short_capture && (!fixed_short || s_capture.issued < 2U);
    if (wait && (wait_for_tick || due_soon)) {
        const uint32_t begin = probex_pal_cycles32_now();
        const uint32_t budget = (wait_for_tick ? s_capture.period : runway) + guard_cycles;
        while (s_capture.events == s_capture.handled &&
               probex_pal_cycles32_now() - begin < budget) {
        }
    }
    const uint32_t pending = s_capture.events - s_capture.handled;
    if (pending == 0U) {
        const uint32_t last = s_capture.handled ? (uint32_t)s_capture.due : s_capture.opened_at;
        if ((int32_t)(probex_pal_cycles32_now() - last) > (int32_t)(2U * s_capture.period)) {
            s_capture.timeout_reason = 1U;
            finish_capture(PROBER_STATUS_TIMEOUT);
        }
        return;
    }
    if (pending != 1U) {
        s_capture.timeout_reason = 2U;
        finish_capture(PROBER_STATUS_TIMEOUT);
        return;
    }
    if (s_capture.issued - s_capture.sent == slots * s_capture.frame ||
        (s_capture.write_index == 0U && probex_vendor_tx_frame_owned(s_records.normal[s_capture.write_slot].frame))) {
        finish_capture(PROBER_STATUS_OVERFLOW);
        return;
    }
    ++s_capture.handled;
    if (s_capture.issued == 0U) {
        s_capture.origin = s_capture.first_event + s_capture.lead;
        s_capture.due = s_capture.origin;
    }
    const uint32_t due = (uint32_t)s_capture.due;
    const bool guarded = s_capture.guard;
    uint32_t irq = 0U;
    if (guarded) {
        wait_until(due - guard_cycles);
        irq = probex_pal_irq_lock();
    }
    wait_until(due);
    const uint32_t late = probex_pal_cycles32_now() - due;
    probex_status_t status;
    if (link_reset_pending())
        status = PROBER_STATUS_CANCELLED;
    else if (late > s_capture.period / 20U) {
        s_capture.timeout_reason = 3U;
        s_capture.late_cycles = late;
        status = PROBER_STATUS_TIMEOUT;
    } else {
        uint8_t *const record = s_records.normal[s_capture.write_slot].frame + sample_offset + s_capture.write_index;
        if (s_capture.fixed)
            status = arm_dap_sample_post(s_capture.pending);
        else
            status = arm_dap_sample_regions(s_capture.windows, s_capture.window_count, record + 8U);
        if (status == PROBER_STATUS_OK) {
            probex_store_le64(record, s_capture.due + late);
            s_capture.pending = s_capture.fixed ? record + 8U : NULL;
            ++s_capture.issued;
            /* The next AP read resolves the previous fixed-address read and
             * checks its ACK. Keep the outstanding value out of USB replies. */
            s_capture.ready = s_capture.issued - s_capture.fixed;
            s_capture.due += s_capture.period;
            s_capture.write_index += s_capture.stride;
            if (s_capture.write_index == s_capture.frame * s_capture.stride) {
                s_capture.write_index = 0U;
                if (++s_capture.write_slot == slots)
                    s_capture.write_slot = 0U;
            }
        }
    }
    if (guarded)
        probex_pal_irq_unlock(irq);
    if (status != PROBER_STATUS_OK || s_capture.issued == s_capture.total)
        finish_capture(status);
}

PROBER_DEBUG_RAMFUNC
void arm_paced_poll(bool wait)
{
    const bool first_pair = wait && s_capture.fixed && s_capture.issued == 0U &&
                            s_capture.period <= short_period && s_capture.total > 1U;
    capture_tick(wait);
    /* Finish arming the posted-read pipeline before yielding to USB work. */
    if (first_pair && s_capture.issued == 1U)
        capture_tick(true);
}

static PROBER_DEBUG_RAMFUNC uint32_t arm_paced_runway_cycles(void)
{
    if (!s_capture.running) {
        return UINT32_MAX;
    }
    if (s_capture.handled == 0U) {
        return 0U;
    }
    const uint32_t deadline = (uint32_t)s_capture.due - s_capture.lead - guard_cycles;
    const int32_t slack = (int32_t)(deadline - probex_pal_cycles32_now());
    return slack > 0 ? (uint32_t)slack : 0U;
}


static inline ATTR_ALWAYS_INLINE uint8_t *capture_tx_frame(void)
{
#ifdef PROBEX_HSLINK_WCH
    if (s_capture.timer_word) {
        return s_records.timer.tx[s_capture.read_slot % timer_tx_slots].frame;
    }
#endif
    return s_records.normal[s_capture.read_slot].frame;
}

#ifdef PROBEX_HSLINK_WCH
static inline ATTR_ALWAYS_INLINE void pack_timer_frame(uint8_t *buffer, unsigned count, unsigned words,
                                                       uint64_t due)
{
    const arm_timer_sample_slot_t *const samples = timer_sample_slot(s_capture.read_slot);
    _Static_assert(sample_offset % sizeof(uint32_t) == 0U, "Timer records must be word aligned");
    uint8_t *wire = __builtin_assume_aligned(buffer + sample_offset, sizeof(uint32_t));
    for (unsigned i = 0U; i < count; ++i) {
        const uint64_t timestamp = due + samples->late[i * words];
        const uint32_t low = (uint32_t)timestamp;
        const uint32_t high = (uint32_t)(timestamp >> 32U);
        __builtin_memcpy(wire, &low, sizeof(low));
        __builtin_memcpy(wire + 4U, &high, sizeof(high));
        __builtin_memcpy(wire + 8U, &samples->value[i * words], words * sizeof(uint32_t));
        due += s_capture.period;
        wire += 8U + words * sizeof(uint32_t);
    }
}
#endif

PROBER_DEBUG_RAMFUNC
bool arm_paced_ready(void)
{
    __atomic_signal_fence(__ATOMIC_ACQUIRE);
#ifdef PROBEX_HSLINK_WCH
    if (s_capture.running && s_capture.timer_word && !s_capture.timer_started) {
        if (link_reset_pending()) {
            finish_capture(PROBER_STATUS_CANCELLED);
        } else if (probex_usb_vendor_tx_ready()) {
            if (!s_capture.timer_io_ready) {
                /* Service initial USB and DMA work in the sampling mode
                 * before admitting the first periodic release. */
                prepare_timer_io();
            } else if (probex_paced_io_warmed(s_capture.opened_at, probex_pal_cycles32_now(), PROBER_BOARD_CPU_CLOCK_HZ)) {
                start_timer();
            }
        }
    }
#endif
    if (!s_capture.active || (s_capture.running && s_capture.ready - s_capture.sent < s_capture.frame)) {
        return false;
    }
#ifdef PROBEX_HSLINK_WCH
    return !s_capture.timer_word || s_capture.status != PROBER_STATUS_OK ||
        !probex_vendor_tx_frame_owned(capture_tx_frame());
#else
    return true;
#endif
}

PROBER_DEBUG_RAMFUNC
probex_status_t arm_paced_take(probex_vendor_tx_slot_t *slot, tunnel_reply_t *reply)
{
    reply->opcode = ARM_OP_STRICT_DUMP;
    if (s_capture.status != PROBER_STATUS_OK) {
        const probex_status_t status = s_capture.status;
        s_capture.active = false;
        probex_stream_unregister(&s_stream_ops, NULL);
        reply->status = (uint8_t)status;
        reply->body_length = 0U;
        if (status == PROBER_STATUS_TIMEOUT) {
            probex_store_le16(reply->body, (uint16_t)s_capture.issued);
            probex_store_le16(reply->body + 2U, s_capture.timeout_reason);
            probex_store_le32(reply->body + 4U, s_capture.late_cycles);
            reply->body_length = 8U;
        }
        return status;
    }
    uint8_t *const buffer = capture_tx_frame();
    if (!probex_vendor_tx_slot_bind_frame(slot, buffer, sample_offset + slot_bytes)) {
        arm_paced_reset();
        reply->status = PROBER_STATUS_IO_FAULT;
        reply->body_length = 0U;
        return PROBER_STATUS_IO_FAULT;
    }
    /* The timer can publish a group between the comparison and the return
     * expression of MIN. Take a single snapshot to keep count within this slot. */
    const unsigned available = s_capture.ready - s_capture.sent;
    const unsigned count = MIN(s_capture.frame, available);
    const unsigned bytes = count * s_capture.stride;
    uint8_t *const body = buffer + PROBER_FRAME_HEADER_SIZE;
    probex_store_le32(body, PROBER_BOARD_CPU_CLOCK_HZ);
    probex_store_le16(body + 4U, (uint16_t)(s_capture.stride - 8U));
    probex_store_le16(body + 6U, (uint16_t)s_capture.sent);
    probex_store_le16(body + 8U, (uint16_t)count);
    probex_store_le16(body + 10U, 0U);
    probex_store_le64(body + 12U, s_capture.origin);
#ifdef PROBEX_HSLINK_WCH
    if (s_capture.timer_word) {
        const uint64_t due = s_capture.next_frame_due ? s_capture.next_frame_due : s_capture.origin;
        s_capture.next_frame_due = due + count * s_capture.period;
        switch (s_capture.timer_words) {
        case 1U:
            pack_timer_frame(buffer, count, 1U, due);
            break;
        case 2U:
            pack_timer_frame(buffer, count, 2U, due);
            break;
        case 3U:
            pack_timer_frame(buffer, count, 3U, due);
            break;
        case 4U:
            pack_timer_frame(buffer, count, 4U, due);
            break;
        }
        /* The timer can reuse the packed slot only after the copy. */
        __atomic_signal_fence(__ATOMIC_RELEASE);
    }
    const unsigned capacity = s_capture.timer_word ? timer_slots : slots;
#else
    const unsigned capacity = slots;
#endif
    s_capture.sent += count;
    s_capture.read_slot = probex_paced_next_slot(s_capture.read_slot, capacity);
    if (s_capture.total != 0U && s_capture.sent == s_capture.total) {
        s_capture.active = false;
        probex_stream_unregister(&s_stream_ops, NULL);
    }
    reply->status = PROBER_STATUS_OK;
    reply->body_length = (uint16_t)(response_header + bytes);
    return PROBER_STATUS_OK;
}

static probex_status_t prepare_capture(const probex_session_t *session, const tunnel_frame_t *request)
{
    const uint8_t *p = request->body;
    const unsigned length = request->body_length;
    if (length < request_header + region_bytes || (length - request_header) % region_bytes != 0U)
        return PROBER_STATUS_LENGTH_MISMATCH;
    const bool jtag = arm_jtag_selected();
#ifndef PROBEX_HSLINK_WCH
    if (jtag)
        return PROBER_STATUS_UNAVAILABLE;
#endif
    if (jtag && !arm_jtag_active())
        return PROBER_STATUS_NOT_CONFIGURED;
    if (!jtag && debug_transport_get_status().configured)
        return PROBER_STATUS_BUSY;
    /* Both layouts share the first two wire buffers, and the timer's
     * packed DLM slots overlap the remaining ordinary wire buffers. */
    for (unsigned i = 0U; i < slots; ++i) {
        if (probex_vendor_tx_frame_owned(s_records.normal[i].frame)) {
            return PROBER_STATUS_BUSY;
        }
    }

    const uint32_t hz = probex_load_le32(p);
    const unsigned ap = p[4];
    const unsigned total = probex_load_le16(p + 5U);
    const uint32_t period_us = probex_load_le32(p + 7U);
    const unsigned frame_hint = probex_load_le16(p + 11U);
    const bool valid_clock = jtag ? hz == debug_transport_get_status().clock_hz : probex_swd_rate_supported(hz);
    if (!valid_clock || period_us == 0U || period_us > 250000U ||
        (length - request_header) / region_bytes > max_regions)
        return PROBER_STATUS_INVALID_ARGUMENT;

    unsigned bytes = 0U;
    unsigned windows = 0U;
    for (unsigned i = request_header; i < length; i += region_bytes) {
        uint32_t address = probex_load_le32(p + i);
        unsigned width = probex_load_le16(p + i + 4U);
        if (width == 0U || ((address | width) & 3U) || address > UINT32_MAX - (width - 1U) ||
            width > slot_bytes - 8U - bytes)
            return PROBER_STATUS_INVALID_ARGUMENT;
        bytes += width;
        while (width != 0U) {
            const unsigned span = MIN(width, ARM_DAP_SAMPLE_WINDOW_BYTES -
                address % ARM_DAP_SAMPLE_WINDOW_BYTES);
            if (windows == max_windows)
                return PROBER_STATUS_OVERFLOW;
            s_capture.windows[windows++] = (arm_dap_sample_window_t){address, (uint16_t)(span / 4U)};
            address += span;
            width -= span;
        }
    }
    const unsigned stride = 8U + bytes;
    const bool fixed = bytes == 4U;
#ifdef PROBEX_HSLINK_WCH
    const unsigned timer_words = bytes / 4U;
    const uint32_t address = probex_load_le32(p + request_header);
    const bool banked = length == request_header + region_bytes && (address & 15U) + bytes <= 16U;
    /* 47 SWD clocks plus a conservative CPU bound for IRQ entry, turnarounds
     * and committing the posted result. The phase wait is deadline alignment. */
    uint32_t word_cycles = ((UINT64_C(47) * PROBER_BOARD_CPU_CLOCK_HZ + hz - 1U) / hz) + 240U;
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    if (fixed && hz == 30000000U && period_us >= rtt_min_period_us) {
        /* The independent 54-clock packet also has software phase boundaries. */
        word_cycles = 54U * (PROBER_BOARD_CPU_CLOCK_HZ / 30000000U) + 700U;
    }
#endif
    /* JTAG uses one APACC per tick, with BD0..BD3 for a banked group.
     * Never route a selected JTAG session through the SWD fallback. */
    const unsigned jtag_tick = period_us / timer_words;
    if (jtag && (!banked || (hz != 20000000U && hz != 30000000U) ||
                 period_us % timer_words || jtag_tick < (hz == 30000000U ? 5U : 6U)))
        return PROBER_STATUS_UNAVAILABLE;
    const unsigned timer_tick = jtag ? jtag_tick : probex_paced_timer_tick(hz, period_us, timer_words, fixed || banked,
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
        fixed,
#else
        false,
#endif
        PROBER_BOARD_CPU_CLOCK_HZ, word_cycles);
    const bool timer_word = timer_tick != 0U;
#endif
    if (total == 0U) {
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
        if (!jtag && (!timer_word || !fixed || hz != 30000000U || period_us < rtt_min_period_us))
            return PROBER_STATUS_BUSY;
#else
        return PROBER_STATUS_INVALID_ARGUMENT;
#endif
    }
    /* TAR + data reads + RDBUFF for each window, then CTRL/STAT. A fixed
     * address needs one posted DRW per tick. Reject periods too short even
     * for the wire time before making the capture own the debug port. */
    const unsigned transactions = fixed ? 1U : bytes / 4U + 2U * windows + 1U;
    if (
#ifdef PROBEX_HSLINK_WCH
        !timer_word &&
#endif
        (uint64_t)period_us * hz <= UINT64_C(46000000) * transactions)
        return PROBER_STATUS_INVALID_ARGUMENT;
    const unsigned limit = tunnel_response_limit(session);
    if (limit < response_header + stride)
        return PROBER_STATUS_OVERFLOW;
    unsigned frame = probex_paced_frame_limit(limit, response_header, slot_bytes, stride);
    frame = MIN(frame, MAX(1U, 200000U / period_us));
    if (frame_hint != 0U)
        frame = MIN(frame, frame_hint);

#ifdef PROBEX_HSLINK_WCH
    if (timer_word) {
        frame = MIN(frame, timer_frame_samples / timer_words);
        /* Keep near-full frames for sustained capture. */
        const unsigned min_frame = MIN(timer_stream_min_words / timer_words, MAX(1U, 200000U / period_us));
        if (frame < min_frame && (total == 0U || total > timer_slots * frame)) {
            return PROBER_STATUS_INVALID_ARGUMENT;
        }
    }
#endif

    uint32_t tick_us = period_us;
#ifdef PROBEX_HSLINK_WCH
    if (timer_word) {
        tick_us = timer_tick;
    }
#endif
    uint32_t timer_ticks;
    if (!hpm_paced_timer_prepare(HPM_PACED_TIMER_0, tick_us, &timer_ticks))
        return PROBER_STATUS_UNAVAILABLE;

    bool posted = fixed;
    probex_status_t status;
#ifdef PROBEX_HSLINK_WCH
    if (jtag) {
        posted = true;
        status = arm_jtag_timer_begin((uint8_t)ap, address, !fixed);
    } else if (timer_word && !fixed) {
        posted = true;
        status = arm_dap_sample_banked_begin(hz, (uint8_t)ap, address);
    } else
#endif
    {
        status = fixed ? arm_dap_sample_begin(hz, (uint8_t)ap, s_capture.windows[0].address)
                                   : arm_dap_sample_regions_begin(hz, (uint8_t)ap);
    }
    if (status != PROBER_STATUS_OK)
        return status;
    if (posted && !jtag) {
        uint8_t unused[4];
        /* Complete the CSW/TAR writes without issuing an unrequested read. */
        status = arm_dap_sample_flush(unused);
        if (status != PROBER_STATUS_OK) {
            (void)arm_dap_sample_end((uint8_t)ap, false);
            return status;
        }
    }

    s_capture.window_count = windows;
    s_capture.ap = ap;
    s_capture.total = total;
    s_capture.origin = 0U;
    s_capture.stride = stride;
    s_capture.frame = frame;
    s_capture.issued = s_capture.ready = s_capture.sent = 0U;
    s_capture.write_slot = s_capture.write_index = s_capture.read_slot = 0U;
    s_capture.pending = NULL;
    s_capture.events = s_capture.handled = 0U;
    s_capture.late_cycles = 0U;
    s_capture.timeout_reason = 0U;
    s_capture.period = period_us * cycles_per_us;
    s_capture.lead = MIN(s_capture.period / 2U, 3U * cycles_per_us);
    s_capture.status = PROBER_STATUS_OK;
    s_capture.jtag = jtag;
    s_capture.fixed = posted;
#ifdef PROBEX_HSLINK_WCH
    s_capture.timer_word = timer_word;
    /* Both the 5 us profile and 20 MHz JTAG at 6 us need the shorter
     * alignment wait to leave room for APACC and interrupt return. */
    if (timer_word)
        s_capture.lead = (tick_us == 5U || (jtag && tick_us == 6U)) ? cycles_per_us : timer_word_lead;
    s_capture.timer_words = (uint8_t)timer_words;
    s_capture.timer_first_lane = fixed ? 3U : (uint8_t)((address >> 2U) & 3U);
    s_capture.timer_word_offset = 0U;
    s_capture.timer_done = false;
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    s_paced_rtt.pending = false;
#endif
    s_capture.timer_tick_cycles = tick_us * cycles_per_us;
    s_capture.max_timer_slot_cycles = 0U;
    s_capture.next_frame_due = 0U;
#endif
    s_capture.guard = fixed && hz >= 12000000U;
    s_capture.timer_io_ready = false;
    s_capture.timer_started = false;
    s_capture.running = s_capture.active = true;
    return PROBER_STATUS_OK;
}

static bool stream_active(void *ctx)
{
    (void)ctx;
    return arm_paced_active();
}

static bool stream_ready(void *ctx)
{
    (void)ctx;
    return arm_paced_ready();
}

static void stream_abort(void *ctx, probex_status_t status)
{
    (void)ctx;
    arm_paced_abort(status);
}

static void stream_reset(void *ctx)
{
    (void)ctx;
    arm_paced_reset();
}

static bool stream_hold(void *ctx)
{
    (void)ctx;
    return arm_paced_cdc_out_hold();
}
static probex_stream_profile_t stream_profile(void *ctx)
{
    (void)ctx;
    return arm_paced_timer_mode() ? PROBEX_STREAM_PROFILE_TIMER_PREEMPT : PROBEX_STREAM_PROFILE_COOPERATIVE;
}

static probex_status_t stream_take(void *ctx, probex_vendor_tx_slot_t *slot, tunnel_reply_t *reply)
{
    (void)ctx;
    return arm_paced_take(slot, reply);
}

static bool capture_allows_request(const tunnel_frame_t *request)
{
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
    if (request->tunnel_id == PROBER_TUNNEL_ARM) {
        return request->opcode == ARM_OP_RTT ||
            (request->opcode == ARM_OP_STRICT_DUMP && request->body_length == 0U);
    }
#endif
    return request->tunnel_id == PROBER_TUNNEL_CONTROL && request->opcode == CONTROL_OP_RESET_SESSION;
}

static const probex_stream_ops_t s_stream_ops = {
    .name = "Arm",
    .rt_source = {arm_paced_poll, arm_paced_runway_cycles},
    .tunnel = PROBER_TUNNEL_ARM,
    .owns_debug_batch = true,
    .allows_request = capture_allows_request,
    .is_active = stream_active,
    .has_ready_frame = stream_ready,
    .take_ready_frame = stream_take,
    .abort = stream_abort,
    .reset = stream_reset,
    .profile = stream_profile,
    .cdc_out_hold = stream_hold,
#ifdef PROBEX_SCHED_AUDIT
    .audit_uart_read = arm_paced_timer_uart_audit,
#ifdef PROBEX_HSLINK_WCH
    .audit_usb_irq = arm_paced_usb_audit_irq,
    .audit_usb_submit = arm_paced_usb_audit_submit,
    .audit_usb_release = arm_paced_usb_audit_release,
    .audit_read = arm_paced_usb_audit_read,
#endif
#endif
};

#ifdef PROBEX_ENABLE_ARM_PACED_RTT
probex_status_t arm_paced_stop_continuous(void)
{
    if (!s_capture.active || s_capture.total != 0U)
        return PROBER_STATUS_INVALID_STATE;
    /* Stop the producer and let the original stream tag carry its terminal
     * reply. The stop request has a separate acknowledgement. */
    if (s_capture.running)
        finish_capture(s_capture.timer_done ? s_capture.timer_status : PROBER_STATUS_CANCELLED);
    return PROBER_STATUS_OK;
}
#endif

probex_status_t arm_paced_start(const probex_session_t *session, const tunnel_frame_t *request,
                                tunnel_reply_t *reply)
{
    probex_status_t status = PROBER_STATUS_BUSY;
    if (probex_stream_register(&s_stream_ops, NULL)) {
        status = prepare_capture(session, request);
        if (status != PROBER_STATUS_OK)
            probex_stream_unregister(&s_stream_ops, NULL);
    }
    reply->opcode = ARM_OP_STRICT_DUMP;
    reply->status = (uint8_t)status;
    reply->body_length = 0U;
    reply->deferred = status == PROBER_STATUS_OK;
    return status;
}

#endif
