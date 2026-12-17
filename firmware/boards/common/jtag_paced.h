/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/**
 * @file jtag_paced.h
 * @brief HPM timed SBA capture and frame delivery.
 * @details The timer adapter uses channel 0 of GPTMR1 on HPM53xx EVKs
 * and GPTMR0 elsewhere. It runs at the highest
 * PLIC priority to post an event. Foreground code executes the DMI scans and
 * takes completed frames. Qualified single-word FGPIO streams on both HPM53xx EVKs
 * and ProbeX OB execute the due scan in the timer ISR and deliver the buffered
 * frames from foreground.
 * Capture stops when a full period is missed or all sample slots are occupied.
 * @see probex_paced_stream_t
 */
#ifndef PROBEX_HPM_JTAG_PACED_H
#define PROBEX_HPM_JTAG_PACED_H

#include "board_hal.h"
#ifdef PROBEX_LITE_FGPIO_PACED
#include "board_pins_evk.h"
#else
#include "board_pins.h"
#endif
#include "debug_transport_stream.h"

/** Bytes available for records in each hardware-paced sample slot. */
#ifndef PROBEX_PACED_SLOT_BYTES
#define PROBEX_PACED_SLOT_BYTES 4096U
#endif

typedef uint64_t (*dmi_kernel_t)(uint32_t low, uint32_t high, uint32_t tms_toggle, uint32_t idle);

bool probex_hpm_paced_jtag_active(void);
bool probex_hpm_paced_jtag_voltage_safe(void);
/** Enter a wire-critical section for a bound stream.
 * On success the caller must restore the IRQ state stored in @p irq.
 * On failure the caller's IRQ state is unchanged.
 * @param[in] stream Binding for the active DMI transport and drive generation.
 * @param[out] irq Saved interrupt state. Use only after success.
 * @param[in] paced Whether to also check the USB controller's pending reset status.
 * @return true when the wire checks pass and the caller owns the IRQ guard.
 */
bool jtag_sample_slice_begin(const debug_transport_dmi_stream_t *stream, uint32_t *irq, bool paced);
uint32_t jtag_paced_capture(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                           uint32_t address, uint8_t *records, uint32_t stride,
                           uint16_t count, uint32_t idle, bool *late);
probex_status_t jtag_paced_stream_start(const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan,
                                       uint32_t idle, uint32_t address, uint32_t period_us,
                                       uint32_t total, uint16_t frame);
probex_status_t jtag_paced_cjtag_stream_start(const debug_transport_dmi_stream_t *stream,
                                             uint32_t clock_hz, uint32_t idle, uint32_t address,
                                             uint32_t period_us, uint32_t total, uint16_t frame);
probex_status_t jtag_paced_set_start(const debug_transport_dmi_stream_t *stream,
                                    probex_paced_sample_set_t capture, probex_paced_sample_finish_t finish, uint32_t record_size,
                                    uint32_t period_us, uint32_t total, uint16_t *frame);
/** Service a pending capture tick from foreground.
 * The timer ISR acknowledges and posts the event. This function consumes the
 * event, waits for the sample deadline, and issues the DMI scans. Missed ticks
 * stop the capture.
 *
 * @param[in] wait Wait for the next event if the active period is short.
 * @pre The caller is the sole sampling producer and owns the bound debug wire.
 * @warning Synchronize stream ownership before publishing completed slots.
 */
void jtag_paced_poll(bool wait);
uint32_t jtag_paced_runway_cycles(void);
bool jtag_paced_is_preempting(void);
/** Check whether the preempting sampler has reached the CDC OUT high-water mark.
 * @return True while accepting another CDC packet should be deferred.
 */
bool jtag_paced_cdc_out_hold(void);
/** Whether a frame or terminal status is available to foreground.
 * @return true when the next frame is ready or capture ended.
 */
bool jtag_paced_stream_ready(void);
/** Copy a frame into caller storage and release its sample-buffer slot for reuse.
 * @param[out] records Destination for up to the negotiated frame size times the record size.
 * @param[out] count Number of records copied, possibly zero on termination.
 * @param[out] late Whether the returned frame contains a late sample. Only written when count is nonzero.
 * @return ProbeX status for the frame or terminal capture state.
 */
probex_status_t jtag_paced_stream_take(uint8_t *records, uint16_t *count, bool *late);
/** Stop capture and disable the sampling IRQ. */
void jtag_paced_stream_stop(void);


static inline __attribute__((always_inline)) uint64_t jtag_sample_write(
    dmi_kernel_t scan, uint32_t reg, uint32_t value, uint32_t idle)
{
    const uint32_t low = (value << 5U) | 16U;
    const uint32_t high = (reg << 5U) | (value >> 27U);
    return scan(low ^ (low << 1U), high ^ ((high << 1U) | (low >> 31U)), (1U << PROBER_JTAG_TMS_PIN), idle);
}

static inline __attribute__((always_inline)) uint64_t jtag_sample_read(
    dmi_kernel_t scan, uint32_t reg, uint32_t idle)
{
    const uint32_t high = reg << 5U;
    return scan(24U, high ^ (high << 1U), (1U << PROBER_JTAG_TMS_PIN), idle);
}

#endif
