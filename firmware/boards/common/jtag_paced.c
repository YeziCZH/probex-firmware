/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "jtag_paced.h"
#include "paced_trace.h"

#include "debug_transport.h"
#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gptmr_drv.h"
#include "hpm_paced_timer.h"
#include "probex_paced_engine.h"
#include "hpm_interrupt.h"
#include "probex_isr_context.h"
#include "probex_memory.h"
#include "probex_usb.h"
#include "riscv_sba.h"


#define DO_A HPM_FGPIO->DO[PROBER_JTAG_TMS_PORT]
#define DO_B HPM_FGPIO->DO[PROBER_JTAG_TDI_PORT]
#define TMS (1U << PROBER_JTAG_TMS_PIN)
#define TDI (1U << PROBER_JTAG_TDI_PIN)

/* Both HPM53xx EVKs reserve GPTMR0 for Arm sampling and uses GPTMR1 for RISC-V
 * deadlines. FGPIO drives the JTAG wires. */
#ifdef PROBEX_LITE_FGPIO_PACED
#define JTAG_PACED_TIMER HPM_GPTMR1
#define PACED_TIMER HPM_PACED_TIMER_1
#else
#define JTAG_PACED_TIMER HPM_GPTMR0
#define PACED_TIMER HPM_PACED_TIMER_0
#endif

#if (PROBEX_PACED_BUFFER_COUNT < 2U) || (PROBEX_PACED_BUFFER_COUNT > 8U)
#error "PROBEX_PACED_BUFFER_COUNT must be between 2 and 8"
#endif

static inline ATTR_ALWAYS_INLINE void wait_until(uint32_t deadline)
{
    while ((int32_t)(probex_pal_cycles32_now() - deadline) < 0) {
    }
}

static inline ATTR_ALWAYS_INLINE uint64_t wait_until_timestamp(uint32_t deadline)
{
    uint32_t high, low, check;
    do {
        high = read_csr(CSR_MCYCLEH);
        low = read_csr(CSR_MCYCLE);
        check = read_csr(CSR_MCYCLEH);
    } while (high != check || (int32_t)(low - deadline) < 0);
    return ((uint64_t)high << 32U) | low;
}

PROBER_PACED_RAMFUNC
bool jtag_sample_slice_begin(const debug_transport_dmi_stream_t *stream, uint32_t *irq, bool paced)
{
    if (probex_usb_protocol_reset_pending() ||
        (paced && (HPM_USB0->USBSTS & USB_USBSTS_URI_MASK) != 0U) ||
        !probex_hpm_paced_jtag_voltage_safe())
        return false;
    *irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!probex_hpm_paced_jtag_active() || probex_usb_protocol_reset_pending() || !debug_transport_dmi_stream_bound_guard_fast_inline(stream)) {
        restore_global_irq(*irq);
        return false;
    }
    DO_B.CLEAR = TDI;
    DO_A.CLEAR = TMS;
    return true;
}

/* GPTMR0 channel 2 drives the I/O supply PWM. The sampler owns channel 0. */
enum {
    jtag_paced_timer_channel = 0U,
    jtag_paced_timer_irq = GPTMR_CH_RLD_IRQ_MASK(jtag_paced_timer_channel),
    jtag_paced_rate = 200000U,
    jtag_paced_cycles = PROBER_BOARD_CPU_CLOCK_HZ / jtag_paced_rate,
    jtag_paced_record_size = 12U,
    jtag_paced_frame_max = PROBEX_PACED_SLOT_BYTES / jtag_paced_record_size,
    jtag_paced_overflow = 1U << 21U,
    /* Give the foreground worker time to reach the tick between tasks. */
    jtag_paced_max_lead_cycles = PROBER_BOARD_CPU_CLOCK_HZ / 125000U,
    jtag_paced_word_guard_cycles = PROBER_BOARD_CPU_CLOCK_HZ / 400000U,
#if defined(PROBER_BOARD_CJTAG_PACED_WORD_SCAN)
    jtag_paced_foreground_slack_cycles = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 16U,
#endif
    /* At short periods, launch each foreground job just after a sample. */
    jtag_paced_service_cycles = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 32U,
#ifdef PROBEX_OB_FGPIO_PACED
    jtag_paced_ob_service_guard = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 8U,
#endif
};

static struct {
    const debug_transport_dmi_stream_t *stream;
    dmi_kernel_t scan;
    probex_paced_sample_set_t capture;
    probex_paced_sample_finish_t finish;
    uint8_t *records;
    uint8_t *destination;
    uint32_t stride;
    uint32_t address;
    uint32_t idle;
    uint32_t due;
    uint32_t result;
    uint32_t count;
    volatile uint32_t issued;
    volatile uint32_t timer_events;
    volatile uint32_t first_event_cycle;
    uint32_t handled_events;
    uint32_t period;
    uint32_t lead;
    probex_status_t capture_status;
    bool streaming;
    bool preempt;
    bool start_pending;
    bool io_polled;
    bool guard_word;
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    bool cjtag_foreground_word;
#endif
    bool late;
    volatile bool done;
} s_jtag_paced;



enum {
    paced_no_slot = PROBEX_PACED_BUFFER_COUNT,
};

#if (defined(PROBEX_OB_FGPIO_PACED)) && PROBEX_PACED_BUFFER_COUNT > 4U
#define PACED_AHB_SLOT_COUNT 4U
#elif defined(PROBEX_OB_FGPIO_PACED)
#define PACED_AHB_SLOT_COUNT (PROBEX_PACED_BUFFER_COUNT / 2U)
#endif

#ifdef PACED_AHB_SLOT_COUNT
__attribute__((section(".ahb_sram"), aligned(64)))
static uint8_t s_paced_records_ahb[PACED_AHB_SLOT_COUNT][PROBEX_PACED_SLOT_BYTES];
__attribute__((aligned(4)))
static uint8_t s_paced_records[PROBEX_PACED_BUFFER_COUNT - PACED_AHB_SLOT_COUNT][PROBEX_PACED_SLOT_BYTES];
#else
#if defined(PROBEX_LITE_FGPIO_PACED)
__attribute__((section(".ahb_sram"), aligned(64)))
#else
__attribute__((aligned(4)))
#endif
static uint8_t s_paced_records[PROBEX_PACED_BUFFER_COUNT][PROBEX_PACED_SLOT_BYTES];
#endif

#ifdef PROBEX_OB_FGPIO_PACED
static PROBER_PACED_RAMFUNC __attribute__((noinline)) uint8_t *paced_slot_records(unsigned slot)
#else
static inline uint8_t *paced_slot_records(unsigned slot)
#endif
{
#ifdef PACED_AHB_SLOT_COUNT
    if (slot < PACED_AHB_SLOT_COUNT) {
        return s_paced_records_ahb[slot];
    }
    slot -= PACED_AHB_SLOT_COUNT;
#endif
    return s_paced_records[slot];
}

static struct {
    probex_paced_slots_t queue;
    uint16_t ready_count[PROBEX_PACED_BUFFER_COUNT];
    bool late[PROBEX_PACED_BUFFER_COUNT];
    uint16_t frame;
    uint16_t issued_in_slot;
    uint16_t filled_in_slot;
    uint8_t write_slot;
    uint8_t fill_slot;
    bool drained;
    uint32_t progress_at;
    uint32_t progress;
    uint32_t sent;
} s_paced_buffers;


static inline uint8_t paced_find_ready(void)
{
    return probex_paced_slots_ready(&s_paced_buffers.queue);
}

/* Only the producer reserves slots. Check availability at the first tick
 * that needs the space so a foreground copy can finish in the meantime. */
PROBER_PACED_RAMFUNC
static __attribute__((noinline)) bool paced_reserve_slot(void)
{
    const uint8_t slot = probex_paced_slots_reserve(&s_paced_buffers.queue);
    if (slot == paced_no_slot)
        return false;
    /* The DMI tail can still be filling the previous slot. */
    if (s_paced_buffers.queue.state[s_paced_buffers.fill_slot] != PROBEX_PACED_SLOT_FILLING) {
        s_paced_buffers.fill_slot = slot;
        s_jtag_paced.destination = paced_slot_records(slot);
    }
    s_paced_buffers.late[slot] = false;
    s_paced_buffers.issued_in_slot = 0U;
    s_paced_buffers.write_slot = slot;
    s_jtag_paced.records = paced_slot_records(slot);
    return true;
}

static inline __attribute__((always_inline)) void paced_slot_ready_publish(uint8_t slot, uint16_t count)
{
    s_paced_buffers.ready_count[slot] = count;
    probex_paced_slots_publish(&s_paced_buffers.queue, slot);
    paced_trace_event(PACED_TRACE_READY, slot);
}

static inline __attribute__((always_inline)) void paced_record_complete(uint32_t point)
{
    const uint16_t filled = ++s_paced_buffers.filled_in_slot;
    if (filled == s_paced_buffers.frame || point + 1U == s_jtag_paced.count) {
        const uint8_t slot = s_paced_buffers.fill_slot;
        paced_slot_ready_publish(slot, filled);
        s_paced_buffers.filled_in_slot = 0U;
        /* The word path trails by two samples with frames of at least three.
         * The set path trails by at most one sample. In either case only
         * the current write slot can have been reserved ahead of this one. */
        const uint8_t write_slot = s_paced_buffers.write_slot;
        if (slot != write_slot) {
            s_paced_buffers.fill_slot = write_slot;
            s_jtag_paced.destination = paced_slot_records(write_slot);
        }
    } else {
        s_jtag_paced.destination += s_jtag_paced.stride;
    }
}

static inline __attribute__((always_inline)) void paced_publish(uint32_t point, uint32_t value)
{
    probex_store_le32(s_jtag_paced.destination + 8U, value);
    paced_record_complete(point);
}

static PROBER_PACED_RAMFUNC __attribute__((noinline)) void jtag_paced_stop(uint32_t result)
{
    s_jtag_paced.start_pending = false;
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    if (s_jtag_paced.cjtag_foreground_word)
        probex_hpm_cdc_service_stop();
#endif
    hpm_paced_timer_stop(PACED_TIMER);
    if (result == jtag_paced_overflow)
        paced_trace_event(PACED_TRACE_OVERFLOW, paced_find_ready());
    s_jtag_paced.result = result;
    __atomic_signal_fence(__ATOMIC_RELEASE);
    s_jtag_paced.done = true;
}

/* Keep the larger set dispatcher out of the single-word path. */
static PROBER_PACED_RAMFUNC __attribute__((noinline)) void paced_capture_set(void)
{
    const uint32_t deadline = s_jtag_paced.due + s_jtag_paced.period;
    const bool verify = s_paced_buffers.issued_in_slot + 1U == s_paced_buffers.frame;
    const uint32_t point = s_jtag_paced.issued;
    const bool pending_tail = s_jtag_paced.finish != NULL;
    s_jtag_paced.capture_status = s_jtag_paced.capture(s_jtag_paced.records + 8U, deadline, verify);
    if (s_jtag_paced.capture_status != PROBER_STATUS_OK) {
        jtag_paced_stop(0U);
        return;
    }
    if (!pending_tail || point != 0U)
        paced_record_complete(point - (uint32_t)pending_tail);
    if (++s_jtag_paced.issued == s_jtag_paced.count) {
        jtag_paced_stop(0U);
        return;
    }
    ++s_paced_buffers.issued_in_slot;
    s_jtag_paced.records += s_jtag_paced.stride;
}

static PROBER_PACED_RAMFUNC __attribute__((noinline)) uint64_t paced_cjtag_scan(uint8_t operation, uint8_t reg, uint32_t data)
{
    const debug_transport_dmi_stream_t *stream = s_jtag_paced.stream;
    jtag_dmi_scan_data_packed_fn_t scan = stream->backend.scan_data_packed;
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    if (s_jtag_paced.cjtag_foreground_word)
        scan = PROBER_BOARD_CJTAG_PACED_WORD_SCAN;
#endif
    const uint64_t response = debug_transport_dmi_stream_scan_data_packed_bound_fast_inline(
        stream, scan, (data << 2U) | operation,
        ((uint32_t)reg << 2U) | (data >> 30U), s_jtag_paced.idle);
    return (response & JTAG_DMI_PACKED_VALID) != 0U ? response : 2U;
}

static inline ATTR_ALWAYS_INLINE void paced_complete_word(uint32_t point, uint64_t response)
{
    const uint32_t ack = (uint32_t)response & 3U;
    if (ack != 0U) {
        jtag_paced_stop((1U << 17U) | (ack << 18U) | (uint16_t)point);
        return;
    }
    if (point >= 2U) {
        if (s_jtag_paced.streaming) {
            paced_publish(point - 2U, (uint32_t)(response >> 2U));
        } else {
            probex_store_le32(s_jtag_paced.destination + 8U, (uint32_t)(response >> 2U));
            s_jtag_paced.destination += s_jtag_paced.stride;
        }
    }
    if (++s_jtag_paced.issued == s_jtag_paced.count) {
        jtag_paced_stop(0U);
    } else {
        if (s_jtag_paced.streaming)
            ++s_paced_buffers.issued_in_slot;
        s_jtag_paced.records += s_jtag_paced.stride;
    }
}


#if defined(PROBER_BOARD_CJTAG_PACED_WORD_SCAN) || defined(PROBEX_LITE_FGPIO_PACED) || defined(PROBEX_OB_FGPIO_PACED)
static PROBER_PACED_RAMFUNC __attribute__((noinline)) void paced_execute_tick(uint32_t entered)
#else
static inline ATTR_ALWAYS_INLINE void paced_execute_tick(uint32_t entered)
#endif
{
    if (s_jtag_paced.done)
        return;
    if ((s_jtag_paced.scan != NULL && !probex_hpm_paced_jtag_active()) || probex_usb_protocol_reset_pending() ||
        (HPM_USB0->USBSTS & USB_USBSTS_URI_MASK) != 0U ||
        !debug_transport_dmi_stream_bound_guard_fast_inline(s_jtag_paced.stream)) {
        jtag_paced_stop(1U << 16U);
        goto measured_exit;
    }

    const uint32_t point = s_jtag_paced.issued;
#if PROBEX_PACED_TRACE
    if (s_jtag_paced.preempt && point != 0U && (point & 127U) == 0U) {
        const uint32_t pc = read_csr(CSR_MEPC);
        paced_trace_event(PACED_TRACE_FOREGROUND_PC_LOW, (uint16_t)pc);
        paced_trace_event(PACED_TRACE_FOREGROUND_PC_HIGH, (uint16_t)(pc >> 16U));
    }
#endif
    uint8_t slot = 0U;
    if (s_jtag_paced.streaming) {
        if (s_paced_buffers.issued_in_slot == s_paced_buffers.frame && !paced_reserve_slot()) {
            jtag_paced_stop(jtag_paced_overflow);
            goto measured_exit;
        }
        slot = s_paced_buffers.write_slot;
    }
    if (point == 0U)
        s_jtag_paced.due = s_jtag_paced.first_event_cycle + s_jtag_paced.lead;
    else
        s_jtag_paced.due += s_jtag_paced.period;
    uint32_t wire_irq = 0U;
    if (s_jtag_paced.guard_word) {
        wait_until(s_jtag_paced.due - jtag_paced_word_guard_cycles);
        wire_irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (probex_pal_usb_link_event_pending()) {
            restore_global_irq(wire_irq);
            jtag_paced_stop(1U << 16U);
            goto measured_exit;
        }
    }
    /* Read the timestamp in the deadline loop to avoid an XIP fetch between
     * the final deadline check and the timestamp. */
    const uint64_t now = wait_until_timestamp(s_jtag_paced.due);
    const int32_t lateness = (int32_t)((uint32_t)now - s_jtag_paced.due);
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    if (s_jtag_paced.cjtag_foreground_word && point == 0U &&
        lateness > (int32_t)(s_jtag_paced.period / 20U)) {
        /* Wait for the next deadline before arming SBA if the first
         * foreground turn arrived too late. */
        s_jtag_paced.first_event_cycle += s_jtag_paced.period;
        probex_hpm_sample_deadline = s_jtag_paced.due + s_jtag_paced.period;
        restore_global_irq(wire_irq);
        return;
    }
#endif
    if (s_jtag_paced.streaming && lateness >= (int32_t)s_jtag_paced.period) {
        /* A missed tick cannot be recovered by taking two reads back to back. */
        if (s_jtag_paced.guard_word)
            restore_global_irq(wire_irq);
        jtag_paced_stop(JTAG_DMI_PERIODIC_BATCH_TIMEOUT);
        goto measured_exit;
    }
    if (lateness > (int32_t)(s_jtag_paced.period / 20U)) {
#if PROBEX_PACED_TRACE
        if (s_jtag_paced.preempt && g_paced_trace_late_pc == 0U) {
            g_paced_trace_late_pc = read_csr(CSR_MEPC);
            g_paced_trace_late_slack = (int16_t)(s_jtag_paced.due - entered);
            g_paced_trace_late_entry_to_sample = (uint16_t)((uint32_t)now - entered);
        }
#endif
        if (s_jtag_paced.streaming)
            s_paced_buffers.late[slot] = true;
        else
            s_jtag_paced.late = true;
    }
    probex_store_le64(s_jtag_paced.records, now);
    if (s_jtag_paced.capture != NULL) {
        paced_capture_set();
        goto measured_exit;
    }
    uint64_t response;
    const dmi_kernel_t scan = s_jtag_paced.scan;
    if (scan == NULL) {
        response = point == 0U ? paced_cjtag_scan(2U, 0x39U, s_jtag_paced.address) :
                                paced_cjtag_scan(1U, 0x3cU, 0U);
    } else if (point == 0U) {
        response = jtag_sample_write(scan, 0x39U, s_jtag_paced.address, s_jtag_paced.idle);
    } else {
        response = jtag_sample_read(scan, 0x3cU, s_jtag_paced.idle);
    }
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    if (s_jtag_paced.cjtag_foreground_word)
        probex_hpm_sample_deadline = s_jtag_paced.due + s_jtag_paced.period;
#endif
    if (s_jtag_paced.guard_word)
        restore_global_irq(wire_irq);
    paced_complete_word(point, response);
measured_exit:
#if PROBEX_PACED_TRACE
    /* Include the wait and DMI in the diagnostic duration. */
    {
        const uint32_t elapsed = probex_pal_cycles32_now() - entered;
        if (elapsed > g_paced_trace_tick_max)
            g_paced_trace_tick_max = elapsed;
    }
#else
    (void)entered;
#endif
    return;
}

static PROBER_PACED_RAMFUNC __attribute__((noinline)) void paced_wait_event(void)
{
    const uint32_t limit = probex_pal_cycles32_now() + 2U * s_jtag_paced.period;
    while (s_jtag_paced.timer_events == s_jtag_paced.handled_events) {
        if ((int32_t)(probex_pal_cycles32_now() - limit) >= 0) {
            jtag_paced_stop(JTAG_DMI_PERIODIC_BATCH_TIMEOUT);
            break;
        }
    }
}

PROBER_PACED_RAMFUNC bool jtag_paced_is_preempting(void)
{
    return s_jtag_paced.preempt && !s_jtag_paced.done;
}

PROBER_PACED_RAMFUNC bool jtag_paced_cdc_out_hold(void)
{
    return s_jtag_paced.streaming && jtag_paced_is_preempting() &&
           probex_paced_buffer_full(s_jtag_paced.issued, s_paced_buffers.sent, s_paced_buffers.frame, 4U);
}

PROBER_PACED_RAMFUNC
uint32_t jtag_paced_runway_cycles(void)
{
    if (!s_jtag_paced.streaming || s_jtag_paced.done) {
        return UINT32_MAX;
    }
    if (s_jtag_paced.issued == 0U) {
        return 0U;
    }
    const uint32_t deadline = s_jtag_paced.due + s_jtag_paced.period - jtag_paced_max_lead_cycles;
    const int32_t slack = (int32_t)(deadline - probex_pal_cycles32_now());
    return slack > 0 ? (uint32_t)slack : 0U;
}

PROBER_PACED_RAMFUNC
void jtag_paced_poll(bool wait)
{
    if (s_jtag_paced.preempt)
        return;
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    if (s_jtag_paced.cjtag_foreground_word) {
        if (!s_jtag_paced.done && s_jtag_paced.issued != 0U) {
            const uint32_t next = s_jtag_paced.due + s_jtag_paced.period;
            const int32_t slack = (int32_t)(next - probex_pal_cycles32_now());
            /* A foreground service step may start only while there is
             * enough time before the next guarded FGPIO scan. */
            if (slack > jtag_paced_foreground_slack_cycles)
                return;
            if (wait && s_jtag_paced.timer_events == s_jtag_paced.handled_events)
                paced_wait_event();
        }
        wait = false;
    }
#endif
    if (wait && s_jtag_paced.streaming && !s_jtag_paced.done &&
        s_jtag_paced.period <= jtag_paced_service_cycles &&
        s_jtag_paced.timer_events == s_jtag_paced.handled_events)
        paced_wait_event();
#ifdef PROBEX_OB_FGPIO_PACED
    if (wait && s_jtag_paced.streaming && !s_jtag_paced.done && s_jtag_paced.issued != 0U &&
        s_jtag_paced.period > jtag_paced_service_cycles &&
        ((s_jtag_paced.guard_word && s_jtag_paced.scan != NULL) || s_jtag_paced.capture != NULL) &&
        s_jtag_paced.timer_events == s_jtag_paced.handled_events) {
        const uint32_t release = s_jtag_paced.due + s_jtag_paced.period - s_jtag_paced.lead;
        /* Do not start another USB or UART service step close to the release. */
        if ((int32_t)(release - probex_pal_cycles32_now()) <= (int32_t)jtag_paced_ob_service_guard)
            paced_wait_event();
    }
#endif
    const uint32_t pending = s_jtag_paced.timer_events - s_jtag_paced.handled_events;
    if (pending == 0U || s_jtag_paced.done)
        return;
    if (pending > 1U) {
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
        if (s_jtag_paced.cjtag_foreground_word && s_jtag_paced.issued == 0U) {
            /* Missed releases before the first scan do not lose a sample. */
            s_jtag_paced.first_event_cycle += (pending - 1U) * s_jtag_paced.period;
            s_jtag_paced.handled_events += pending - 1U;
        } else
#endif
        {
            jtag_paced_stop(JTAG_DMI_PERIODIC_BATCH_TIMEOUT);
            return;
        }
    }
    ++s_jtag_paced.handled_events;
    paced_execute_tick(PROBEX_PACED_TRACE ? probex_pal_cycles32_now() : 0U);
}

static PROBER_DEBUG_RAMFUNC void paced_timer_event(void *ctx)
{
    (void)ctx;
#if defined(PROBEX_LITE_FGPIO_PACED) || defined(PROBEX_OB_FGPIO_PACED)
    if (s_jtag_paced.preempt) {
        const uint32_t entered = probex_pal_cycles32_now();
        if (s_jtag_paced.issued == 0U)
            s_jtag_paced.first_event_cycle = entered;
        paced_execute_tick(entered);
        return;
    }
#endif
    if (s_jtag_paced.timer_events == 0U) {
        s_jtag_paced.first_event_cycle = probex_pal_cycles32_now();
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
        if (s_jtag_paced.cjtag_foreground_word)
            probex_hpm_sample_deadline = s_jtag_paced.first_event_cycle + s_jtag_paced.lead;
#endif
    }
    ++s_jtag_paced.timer_events;
}

static bool jtag_paced_start(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                            uint32_t address, uint8_t *records, uint32_t stride,
                            uint32_t count, uint32_t idle, uint32_t period_us,
                            probex_paced_sample_set_t capture, probex_paced_sample_finish_t finish)
{
    uint32_t timer_ticks;
    if (!hpm_paced_timer_prepare(PACED_TIMER, period_us, &timer_ticks))
        return false;

    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    s_jtag_paced.stream = stream;
    s_jtag_paced.scan = scan;
    s_jtag_paced.capture = capture;
    s_jtag_paced.finish = finish;
    s_jtag_paced.capture_status = PROBER_STATUS_OK;
    s_jtag_paced.records = records != NULL ? records : paced_slot_records(0U);
    s_jtag_paced.destination = s_jtag_paced.records;
    s_jtag_paced.stride = stride;
    s_jtag_paced.address = address;
    s_jtag_paced.idle = idle;
    s_jtag_paced.count = count;
    s_jtag_paced.issued = 0U;
    s_jtag_paced.timer_events = 0U;
    s_jtag_paced.handled_events = 0U;
    s_jtag_paced.period = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * period_us;
    s_jtag_paced.streaming = records == NULL;
    const debug_transport_status_t transport = debug_transport_get_status();
#if defined(PROBEX_LITE_FGPIO_PACED) || defined(PROBEX_OB_FGPIO_PACED)
    const uint32_t word_cycles = (scan != NULL && transport.clock_hz != 0U) ?
        (uint32_t)(((46U + idle) * (uint64_t)PROBER_BOARD_CPU_CLOCK_HZ +
            transport.clock_hz - 1U) / transport.clock_hz) + 300U : 0U;
    s_jtag_paced.preempt = probex_paced_timer_tick(transport.clock_hz, period_us, 1U,
        capture == NULL && scan != NULL, false, PROBER_BOARD_CPU_CLOCK_HZ, word_cycles) != 0U;
#else
    s_jtag_paced.preempt = false;
#endif
    /* Bound the guard to one fast scan; multi-region and slow scans yield to IRQs. */
    const uint32_t wire_clocks = (scan != NULL ? 1U : 3U) * (46U + idle);
    const uint32_t guard_wire_us = scan != NULL ? 4U : 7U;
    s_jtag_paced.guard_word = !s_jtag_paced.preempt && capture == NULL &&
        wire_clocks * 1000000U <= transport.clock_hz * guard_wire_us;
    const uint32_t half_period = s_jtag_paced.period / 2U;
    /* Keep the ISR's lead short enough to leave foreground service time
     * after the DMI frame and the timer vector's register restore. */
    s_jtag_paced.lead = s_jtag_paced.preempt ? (PROBER_BOARD_CPU_CLOCK_HZ / 10000000U) * 14U :
        paced_trace_lead(half_period < jtag_paced_max_lead_cycles ? half_period : jtag_paced_max_lead_cycles);
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    s_jtag_paced.cjtag_foreground_word = s_jtag_paced.streaming && scan == NULL && capture == NULL &&
        s_jtag_paced.guard_word && transport.type == DEBUG_TRANSPORT_CJTAG_GPIO && transport.clock_hz == 30000000U;
    if (s_jtag_paced.cjtag_foreground_word) {
        probex_hpm_sample_deadline = probex_pal_cycles32_now() + s_jtag_paced.period + s_jtag_paced.lead;
        if (!probex_hpm_cdc_service_start(period_us)) {
            restore_global_irq(irq);
            return false;
        }
    }
#endif
    s_jtag_paced.late = false;
    s_jtag_paced.done = false;
    if (scan != NULL) {
        DO_B.CLEAR = TDI;
        DO_A.CLEAR = TMS;
    }
    gptmr_clear_status(JTAG_PACED_TIMER, jtag_paced_timer_irq);
    gptmr_channel_reset_count(JTAG_PACED_TIMER, jtag_paced_timer_channel);
    bool defer_usb = s_jtag_paced.preempt || (s_jtag_paced.streaming && s_jtag_paced.period <= jtag_paced_service_cycles);
#ifdef PROBEX_OB_FGPIO_PACED
    defer_usb |= s_jtag_paced.streaming && ((s_jtag_paced.guard_word && scan != NULL) || capture != NULL);
#endif
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    defer_usb = defer_usb || s_jtag_paced.cjtag_foreground_word;
#endif
    s_jtag_paced.start_pending = s_jtag_paced.streaming && s_jtag_paced.preempt;
    s_jtag_paced.io_polled = false;
    if (!s_jtag_paced.start_pending) {
        probex_hpm_usb_set_deferred(defer_usb);
        hpm_paced_timer_start(PACED_TIMER, paced_timer_event, NULL);
    }
    restore_global_irq(irq);
    return true;
}

uint32_t jtag_paced_capture(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                                  uint32_t address, uint8_t *records, uint32_t stride,
                                  uint16_t count, uint32_t idle, bool *late)
{
    if (!jtag_paced_start(stream, scan, address, records, stride, count, idle, 5U, NULL, NULL))
        return 1U << 16U;

    const uint32_t limit = probex_pal_cycles32_now() + (count + 32U) * jtag_paced_cycles;
    while (!s_jtag_paced.done) {
        jtag_paced_poll(false);
        const bool safe = probex_hpm_paced_jtag_voltage_safe();
        if (!safe || (int32_t)(probex_pal_cycles32_now() - limit) >= 0) {
            const uint32_t abort_irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
            if (!s_jtag_paced.done)
                jtag_paced_stop(safe ? JTAG_DMI_PERIODIC_BATCH_TIMEOUT : 1U << 16U);
            restore_global_irq(abort_irq);
        }
    }
    __atomic_signal_fence(__ATOMIC_ACQUIRE);
    hpm_paced_timer_stop(PACED_TIMER);
    /* Finite batches have no stream teardown to release deferred USB service. */
    if (s_jtag_paced.preempt)
        probex_hpm_usb_set_deferred(false);
    *late = s_jtag_paced.late;
    return s_jtag_paced.result;
}

static probex_status_t paced_start_stream(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                                          uint32_t idle, uint32_t address, uint32_t period_us, uint32_t total,
                                          uint16_t frame, uint32_t stride, probex_paced_sample_set_t capture,
                                          probex_paced_sample_finish_t finish)
{
    s_paced_buffers.frame = frame;
    s_paced_buffers.issued_in_slot = s_paced_buffers.filled_in_slot = 0U;
    s_paced_buffers.write_slot = s_paced_buffers.fill_slot = 0U;
    probex_paced_slots_init(&s_paced_buffers.queue, PROBEX_PACED_BUFFER_COUNT);
    s_paced_buffers.late[0] = false;
    s_paced_buffers.drained = false;
    s_paced_buffers.progress = 0U;
    s_paced_buffers.sent = 0U;
    paced_trace_start(period_us);
    probex_hpm_set_sampling_irq_active(true);
    if (!jtag_paced_start(stream, scan, address, NULL, stride,
                          total == 0U ? UINT32_MAX : total, idle, period_us, capture, finish)) {
        probex_hpm_set_sampling_irq_active(false);
        return PROBER_STATUS_IO_FAULT;
    }
    s_paced_buffers.progress_at = probex_pal_cycles32_now();
    return PROBER_STATUS_OK;
}

probex_status_t jtag_paced_stream_start(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                                       uint32_t idle, uint32_t address, uint32_t period_us,
                                       uint32_t total, uint16_t frame)
{
    if (!scan || idle > 18U || frame < 3U || frame > jtag_paced_frame_max ||
        period_us == 0U || period_us > 1000000U || total == 1U)
        return PROBER_STATUS_UNAVAILABLE;
    return paced_start_stream(stream, scan, idle, address, period_us, total, frame,
                              jtag_paced_record_size, NULL, NULL);
}

probex_status_t jtag_paced_cjtag_stream_start(const debug_transport_dmi_stream_t *stream,
                                             uint32_t clock_hz, uint32_t idle, uint32_t address,
                                             uint32_t period_us, uint32_t total, uint16_t frame)
{
    if (clock_hz == 0U || idle > 18U || stream->backend.scan_data_packed == NULL ||
        frame < 3U || frame > jtag_paced_frame_max || total == 1U)
        return PROBER_STATUS_UNAVAILABLE;
    {
        const uint32_t wire_us = (3U * (46U + idle) * 1000000U + clock_hz - 1U) / clock_hz;
        if (clock_hz < 8000000U || period_us > 250U || period_us < wire_us + 6U)
            return PROBER_STATUS_UNAVAILABLE;
    }
    const probex_status_t status = paced_start_stream(stream, NULL, idle, address, period_us, total, frame,
                                                     jtag_paced_record_size, NULL, NULL);
    return status;
}

probex_status_t jtag_paced_set_start(const debug_transport_dmi_stream_t *stream,
                                    probex_paced_sample_set_t capture, probex_paced_sample_finish_t finish, uint32_t record_size,
                                    uint32_t period_us, uint32_t total, uint16_t *frame)
{
    if (record_size <= 8U || record_size > sizeof(s_paced_records[0]) ||
        period_us == 0U || period_us > 1000000U || *frame == 0U)
        return PROBER_STATUS_UNAVAILABLE;
    const uint16_t capacity = sizeof(s_paced_records[0]) / record_size;
    if (*frame > capacity)
        *frame = capacity;
    return paced_start_stream(stream, NULL, 0U, 0U, period_us, total, *frame, record_size, capture, finish);
}

void jtag_paced_stream_stop(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!s_jtag_paced.done)
        jtag_paced_stop(1U << 16U);
    hpm_paced_timer_stop(PACED_TIMER);
    probex_hpm_set_sampling_irq_active(false);
    if (s_jtag_paced.preempt)
        probex_hpm_cdc_dma_set_polled(false);
    restore_global_irq(irq);
}


PROBER_PACED_RAMFUNC
bool jtag_paced_stream_ready(void)
{
    if (s_jtag_paced.start_pending) {
        if (!probex_usb_vendor_tx_ready())
            return false;
        const uint32_t now = probex_pal_cycles32_now();
        if (!s_jtag_paced.io_polled) {
            /* Run USB and UART in their sampling modes before the first release. */
            probex_hpm_usb_set_deferred(true);
            probex_hpm_cdc_dma_set_polled(true);
            s_jtag_paced.io_polled = true;
            s_paced_buffers.progress_at = now;
            return false;
        }
        if (!probex_paced_io_warmed(s_paced_buffers.progress_at, now, PROBER_BOARD_CPU_CLOCK_HZ))
            return false;
        s_jtag_paced.start_pending = false;
        s_paced_buffers.progress_at = now;
        hpm_paced_timer_start(PACED_TIMER, paced_timer_event, NULL);
    }
    const uint32_t now = probex_pal_cycles32_now();
    if (s_paced_buffers.progress != s_jtag_paced.issued) {
        s_paced_buffers.progress = s_jtag_paced.issued;
        s_paced_buffers.progress_at = now;
    } else if (!s_jtag_paced.done &&
               now - s_paced_buffers.progress_at >
                   s_jtag_paced.period * 4U + PROBER_BOARD_CPU_CLOCK_HZ / 1000U) {
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!s_jtag_paced.done && s_paced_buffers.progress == s_jtag_paced.issued)
            jtag_paced_stop(JTAG_DMI_PERIODIC_BATCH_TIMEOUT);
        restore_global_irq(irq);
    }
    return s_jtag_paced.done || paced_find_ready() != paced_no_slot;
}

/* Two values trail the timestamp writes in the DMI/SBA pipeline. Shut off
 * read-on-data before draining them, so finite captures never read extra MMIO. */
static bool paced_stream_drain(void)
{
    const dmi_kernel_t scan = s_jtag_paced.scan;
    const uint32_t idle = s_jtag_paced.idle;
    uint32_t irq;
    if (scan != NULL) {
        if (!jtag_sample_slice_begin(s_jtag_paced.stream, &irq, true))
            return false;
    } else {
        if (probex_usb_protocol_reset_pending() || !probex_hpm_paced_jtag_voltage_safe())
            return false;
        irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    }
    const uint32_t access32 = 2U << SBCS_SBACCESS_SHIFT;
    const uint64_t penultimate = scan != NULL ? jtag_sample_write(scan, 0x38U, access32, idle) :
                                               paced_cjtag_scan(2U, 0x38U, access32);
    const uint64_t write_ack = scan != NULL ? jtag_sample_read(scan, 0x38U, idle) : paced_cjtag_scan(1U, 0x38U, 0U);
    const uint64_t sbcs = scan != NULL ? scan(0U, 0U, TMS, idle) : paced_cjtag_scan(0U, 0U, 0U);
    const uint32_t mask = (7U << SBCS_SBACCESS_SHIFT) | SBCS_AUTONOMOUS_MASK |
                          SBCS_SBBUSY | SBCS_SBBUSYERROR | SBCS_SBERROR_MASK;
    bool ok = ((penultimate | write_ack | sbcs) & 3U) == 0U &&
              ((uint32_t)(sbcs >> 2U) & mask) == access32;
    uint64_t last = 0U;
    if (ok) {
        const uint64_t nop = scan != NULL ? jtag_sample_read(scan, 0x3cU, idle) : paced_cjtag_scan(1U, 0x3cU, 0U);
        last = scan != NULL ? scan(0U, 0U, TMS, idle) : paced_cjtag_scan(0U, 0U, 0U);
        ok = ((nop | last) & 3U) == 0U;
    }
    restore_global_irq(irq);
    if (ok) {
        paced_publish(s_jtag_paced.issued - 2U, (uint32_t)(penultimate >> 2U));
        paced_publish(s_jtag_paced.issued - 1U, (uint32_t)(last >> 2U));
    }
    return ok;
}

static __attribute__((noinline)) void paced_finish_stream(void)
{
    __atomic_signal_fence(__ATOMIC_ACQUIRE);
    /* Sampling has ended even if USB still owes the host ready frames. */
    probex_hpm_set_sampling_irq_active(false);
    s_paced_buffers.drained = true;
    if (s_jtag_paced.capture != NULL) {
        if (s_jtag_paced.finish != NULL && s_jtag_paced.issued != 0U &&
            s_jtag_paced.capture_status == PROBER_STATUS_OK &&
            (s_jtag_paced.result == 0U || s_jtag_paced.result == jtag_paced_overflow)) {
            s_jtag_paced.capture_status = s_jtag_paced.finish();
            if (s_jtag_paced.capture_status == PROBER_STATUS_OK)
                paced_record_complete(s_jtag_paced.issued - 1U);
        }
        if (s_paced_buffers.filled_in_slot != 0U && s_jtag_paced.finish == NULL)
            paced_slot_ready_publish(s_paced_buffers.fill_slot, s_paced_buffers.filled_in_slot);
    } else if ((s_jtag_paced.result == 0U || s_jtag_paced.result == jtag_paced_overflow) &&
               !paced_stream_drain()) {
        s_jtag_paced.result = 1U << 16U;
    }
}


PROBER_PACED_RAMFUNC
probex_status_t jtag_paced_stream_take(uint8_t *records, uint16_t *count, bool *late)
{
    if (s_jtag_paced.done && !s_paced_buffers.drained)
        paced_finish_stream();
    const uint8_t slot = paced_find_ready();
    if (slot == paced_no_slot) {
        *count = 0U;
        if (s_jtag_paced.capture_status != PROBER_STATUS_OK)
            return s_jtag_paced.capture_status;
        if (s_jtag_paced.result == jtag_paced_overflow)
            return PROBER_STATUS_OVERFLOW;
        if (s_jtag_paced.result == JTAG_DMI_PERIODIC_BATCH_TIMEOUT)
            return PROBER_STATUS_TIMEOUT;
        return PROBER_STATUS_IO_FAULT;
    }
    s_paced_buffers.queue.state[slot] = PROBEX_PACED_SLOT_COPYING;
    *count = s_paced_buffers.ready_count[slot];
    paced_trace_event(PACED_TRACE_TAKE, slot);
    /* Also service foreground-driven sampling during a full-slot copy. */
    const uint32_t bytes = *count * s_jtag_paced.stride;
#ifdef PROBER_BOARD_CJTAG_PACED_WORD_SCAN
    const bool reserve_copy_time = s_jtag_paced.cjtag_foreground_word;
#else
    const bool reserve_copy_time = false;
#endif
    for (uint32_t offset = 0U; offset < bytes;) {
        const uint32_t remaining = bytes - offset;
        const uint32_t chunk = remaining < 256U ? remaining : 256U;
        jtag_paced_poll(reserve_copy_time);
        probex_memcpy(records + offset, paced_slot_records(slot) + offset, chunk);
        offset += chunk;
    }
    *late = s_paced_buffers.late[slot];
    probex_paced_slots_release(&s_paced_buffers.queue, slot);
    s_paced_buffers.sent += *count;
    paced_trace_event(PACED_TRACE_FREED, slot);
    return PROBER_STATUS_OK;
}
