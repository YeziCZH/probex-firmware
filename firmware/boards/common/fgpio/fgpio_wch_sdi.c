/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"
#include "fgpio_sdi.h"

#ifdef PROBEX_HSLINK_WCH
static bool s_sdi_slow_rise;
#endif

static uint32_t s_fgpio_sdi_gap_ticks;

void fgpio_sdi_on_start(uint32_t hz, uint32_t cpu_hz)
{
    s_fgpio_sdi_gap_ticks = hz <= 400000U ? cpu_hz / 40000U : 0U;
}

static inline ATTR_ALWAYS_INLINE bool fgpio_sdi_active(void)
{
    return fgpio_wch_active(fgpio_debug_sdi);
}

static PROBEX_WCH_SCAN_OVERLAY(wch_sdi) bool fgpio_sdi_wait(uint32_t deadline)
{
    do {
        if (!fgpio_sdi_active()) {
            return false;
        }
    } while ((int32_t)(probex_mcycle() - deadline) < 0);
    return true;
}

/* A slow target-side pull-up can stretch a transmitted one into a zero.
 * Assist only the host-owned portion. Release before the target replies. */
static inline ATTR_ALWAYS_INLINE void sdi_tx_end(void)
{
#ifdef PROBEX_HSLINK_WCH
    if (s_sdi_slow_rise) {
        fgpio_data(true);
        fgpio_wait(probex_mcycle() + PROBER_BOARD_CPU_CLOCK_HZ / 10000000U);
        fgpio_sdi_release_line(true);
        fgpio_data(false);
        return;
    }
#endif
    fgpio_sdi_release_line(true);
}

PROBEX_WCH_SCAN_OVERLAY(wch_sdi)
PROBER_FUNCTION_OPTIMIZE_O3
__attribute__((noinline, noclone))
static probex_status_t fgpio_sdi_frame(uint64_t pulses, uint32_t *read_data, bool reset, unsigned header_slots)
{
    if (!fgpio_wch_check_voltage())
        return PROBER_STATUS_SAFETY_INTERLOCK;
    uint32_t irq = fgpio_irq_mask();
    probex_status_t status = PROBER_STATUS_OK;
    if (!fgpio_sdi_active()) {
        fgpio_irq_restore(irq);
        return PROBER_STATUS_CANCELLED;
    }
    if (!fgpio_sample()) {
        fgpio_irq_restore(irq);
        return PROBER_STATUS_IO_FAULT;
    }

    const uint32_t tick = g_fgpio_debug_ticks;
    if (reset) {
        fgpio_wait(probex_mcycle() + tick);
        fgpio_sdi_release_line(false);
        const uint32_t release = probex_mcycle() + 512U * tick;
        fgpio_irq_restore(irq);
        if (!fgpio_sdi_wait(release)) {
            return PROBER_STATUS_CANCELLED;
        }
        irq = fgpio_irq_mask();
        const bool active = fgpio_sdi_active();
        if (active) {
            fgpio_sdi_release_line(true);
#ifdef PROBEX_HSLINK_WCH
            /* Measure after releasing the reset pulse, while SWIO is idle. */
            fgpio_wait(probex_mcycle() + 3U * tick);
            s_sdi_slow_rise = !fgpio_sample();
#endif
        }
        fgpio_irq_restore(irq);
        return active && fgpio_sdi_wait(probex_mcycle() + 36U * tick) ? PROBER_STATUS_OK : PROBER_STATUS_CANCELLED;
    }

    /* Allow for open-drain rise through the pull-up while keeping short pulses > 1 tick. */
    const uint32_t short_ticks = tick + tick / 8U;
    unsigned sample_at = 5U * tick;
#ifdef PROBEX_HSLINK_WCH
    /* Keep the slow-rise sampling delay near 1.06 us at both 8 and 9 MHz. */
    if (s_sdi_slow_rise)
        sample_at = (tick == PROBER_BOARD_CPU_CLOCK_HZ / 9000000U ? 9U : 8U) * tick + tick / 2U;
#endif
    uint32_t value = 0U;
    const unsigned slots = header_slots + 32U;
    /* Above 1 MHz an interrupt between slots can look like STOP to the target. */
    const bool sliced = tick >= PROBER_BOARD_CPU_CLOCK_HZ / 1000000U;
    uint32_t edge = probex_mcycle() + tick;
    for (unsigned slot = 0U; slot < slots; ++slot) {
        const bool receiving = read_data && slot >= header_slots;
        const uint32_t width = (pulses & 1U) ? short_ticks : 7U * tick;
        pulses >>= 1U;
        if (sliced && slot != 0U) {
            if (!fgpio_sdi_wait(edge)) {
                return PROBER_STATUS_CANCELLED;
            }
            irq = fgpio_irq_mask();
            if (!fgpio_sdi_active()) {
                fgpio_irq_restore(irq);
                return PROBER_STATUS_CANCELLED;
            }
            edge = probex_mcycle();
        }
        fgpio_wait(edge);
        fgpio_sdi_release_line(false);
        fgpio_wait(edge + width);
        if (receiving)
            fgpio_sdi_release_line(true);
        else
            sdi_tx_end();
        bool stretched = false;
        if (receiving) {
            fgpio_wait(edge + sample_at);
            const unsigned pin = fgpio_sample();
            value = (value << 1U) | pin;
            if (!pin) {
                const uint32_t limit = edge + 64U * tick;
                fgpio_irq_restore(irq);
                while (!fgpio_sample()) {
                    if (!fgpio_sdi_active()) {
                        return PROBER_STATUS_CANCELLED;
                    }
                    if ((int32_t)(probex_mcycle() - limit) >= 0) {
                        status = PROBER_STATUS_TIMEOUT;
                        break;
                    }
                }
                irq = fgpio_irq_mask();
                if (!fgpio_sdi_active() || status != PROBER_STATUS_OK) {
                    fgpio_irq_restore(irq);
                    return !fgpio_sdi_active() ? PROBER_STATUS_CANCELLED : status;
                }
                const uint32_t high_guard = probex_mcycle() + 2U * tick;
                if ((int32_t)(high_guard - edge) > (int32_t)(12U * tick)) {
                    edge = high_guard;
                    stretched = true;
                }
            }
        }
        if (!stretched) {
            edge += 12U * tick;
        }
        if (sliced) {
            fgpio_irq_restore(irq);
        }
    }
    if (!sliced) {
        fgpio_irq_restore(irq);
    }
    if (!fgpio_sdi_wait(edge + 20U * tick + s_fgpio_sdi_gap_ticks)) {
        return PROBER_STATUS_CANCELLED;
    }
    if (read_data && status == PROBER_STATUS_OK) {
        *read_data = value;
    }
    return status;
}

void probex_wch_sdi_stop(void)
{
    fgpio_debug_stop(fgpio_debug_sdi);
}

probex_status_t probex_wch_sdi_start(uint32_t reference_hz)
{
    /* Also accepts the internal 8 MHz wire profile for paced dual-mode SDI. */
    if (!wch_clock_supported(reference_hz)) {
        return PROBER_STATUS_UNAVAILABLE;
    }
    const probex_status_t status = fgpio_debug_start(fgpio_debug_sdi, reference_hz);
#ifdef PROBEX_HSLINK_WCH
    if (status == PROBER_STATUS_OK && !scan_overlay_select(SCAN_OVERLAY_WCH_SDI)) {
        fgpio_debug_stop(fgpio_debug_sdi);
        return PROBER_STATUS_BUSY;
    }
#endif
    return status;
}

void probex_wch_sdi_set_frame_delay(uint32_t delay_us)
{
    const uint32_t cpu_hz = clock_get_frequency(clock_cpu0);
    s_fgpio_sdi_gap_ticks = delay_us ? delay_us * (cpu_hz / 1000000U)
                                     : (g_fgpio_debug_ticks > cpu_hz / 500000U ? cpu_hz / 40000U : 0U);
}

probex_status_t probex_wch_sdi_reset(void)
{
    return fgpio_sdi_frame(0U, NULL, true, 0U);
}

probex_status_t probex_wch_sdi_bypass_read(uint32_t *read_data)
{
    if (!read_data) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    return fgpio_sdi_frame(fgpio_sdi_pulses(0U, false, true, 0U), read_data, false, WCH_SDI_BYPASS_HEADER_SLOTS);
}

probex_status_t probex_wch_sdi_bypass_write(uint32_t payload)
{
    return fgpio_sdi_frame(fgpio_sdi_pulses(0U, true, true, payload), NULL, false, WCH_SDI_BYPASS_HEADER_SLOTS);
}

probex_status_t probex_wch_sdi_data0_batch(uint32_t *read_data, const uint8_t *write_data,
                                         size_t words, uint32_t *abstractcs)
{
    if (words && (write_data ? read_data != NULL : read_data == NULL)) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    probex_status_t status = PROBER_STATUS_OK;
    for (size_t i = 0U; i < words; ++i) {
        const uint32_t value = write_data ? probex_load_le32(write_data + i * 4U) : 0U;
        status = probex_wch_sdi_frame(0x04U, value, write_data ? NULL : &read_data[i], NULL);
        if (status != PROBER_STATUS_OK) {
            return status;
        }
    }
    return abstractcs ? probex_wch_sdi_frame(0x16U, 0U, abstractcs, NULL) : status;
}

probex_status_t probex_wch_sdi_frame(uint8_t address, uint32_t payload, uint32_t *read_data, uint32_t *status_data)
{
    if (address >= 0x80U) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    if (status_data) {
        *status_data = 0U;
    }
    const uint64_t pulses = fgpio_sdi_pulses(address, read_data == NULL, false, payload);
    return fgpio_sdi_frame(pulses, read_data, false, WCH_SDI_HEADER_SLOTS);
}
