/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_common.h"
#include "fgpio_internal.h"

bool probex_board_jtag_clock_supported(uint32_t hz)
{
    return hz <= PROBER_BOARD_JTAG_MAX_CLOCK_HZ && lite_debug_clock_supported(hz);
}

void probex_board_jtag_get_supported_frequency_bitmap(uint32_t words[4])
{
    words[0] = LITE_DEBUG_CLOCK_BITMAP;
    words[1] = 0U;
    words[2] = 0U;
    words[3] = WCH_SUB_MHZ_BITMAP_WORD3;
}

#define PROBER_JTAG_TCK_MASK (1UL << PROBER_JTAG_TCK_PIN)
#define PROBER_JTAG_TMS_MASK (1UL << PROBER_JTAG_TMS_PIN)
#define PROBER_JTAG_TDI_MASK (1UL << PROBER_JTAG_TDI_PIN)
#define PROBER_JTAG_TDO_MASK (1UL << PROBER_JTAG_TDO_PIN)

#define PROBER_JTAG_STRINGIFY_INNER(value) #value
#define PROBER_JTAG_STRINGIFY(value)       PROBER_JTAG_STRINGIFY_INNER(value)
#define PROBER_JTAG_DELAY_TDO_SAMPLE(token, count) \
    __asm volatile("addi %0, %0, -(" PROBER_JTAG_STRINGIFY(count) " - 1)\n\t" \
                   ".rept " PROBER_JTAG_STRINGIFY(count) " - 1\n\t" \
                   "addi %0, %0, 1\n\t" \
                   ".endr\n\t" \
                   : "+r"(token) : : "memory")

#define PROBER_JTAG_GENERIC_SAMPLE_DELAY_CYCLES 12

_Static_assert(PROBER_JTAG_TCK_PORT == PROBER_JTAG_TMS_PORT, "optimized JTAG requires TCK and TMS on one GPIO port");
_Static_assert(PROBER_JTAG_TCK_PORT == PROBER_JTAG_TDI_PORT, "optimized JTAG requires TCK and TDI on one GPIO port");
_Static_assert(PROBER_JTAG_TCK_PORT == PROBER_JTAG_TDO_PORT, "optimized JTAG requires TCK and TDO on one GPIO port");

static inline ATTR_ALWAYS_INLINE uint32_t jtag_mcycle(void)
{
    return read_csr(CSR_MCYCLE);
}

static inline ATTR_ALWAYS_INLINE void jtag_wait_until(uint32_t deadline)
{
    while ((int32_t)(jtag_mcycle() - deadline) < 0) {
    }
}

static inline ATTR_ALWAYS_INLINE void jtag_write_level(uint32_t port, uint32_t mask, uint32_t high)
{
    uintptr_t clear_register = (uintptr_t)&PROBER_JTAG_GPIO_CTRL->DO[port].CLEAR;
    volatile uint32_t *register_address = (volatile uint32_t *)(clear_register - ((high & 1U) * sizeof(uint32_t)));
    *register_address = mask;
}

static inline ATTR_ALWAYS_INLINE bool jtag_clock_hot(bool tms, bool tdi, uint32_t half_period_cycles)
{
    uint32_t deadline;
    bool tdo;

    jtag_write_level(PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_MASK, tms ? 1U : 0U);
    jtag_write_level(PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_MASK, tdi ? 1U : 0U);
    deadline = jtag_mcycle() + half_period_cycles;
    jtag_wait_until(deadline);
    PROBER_JTAG_GPIO_CTRL->DO[PROBER_JTAG_TCK_PORT].SET = PROBER_JTAG_TCK_MASK;
    uint32_t sample_token = PROBER_JTAG_TCK_MASK;
    PROBER_JTAG_DELAY_TDO_SAMPLE(sample_token, PROBER_JTAG_GENERIC_SAMPLE_DELAY_CYCLES);
    tdo = (PROBER_JTAG_GPIO_CTRL->DI[PROBER_JTAG_TDO_PORT].VALUE & PROBER_JTAG_TDO_MASK) != 0U;
    deadline += half_period_cycles;
    jtag_wait_until(deadline);
    PROBER_JTAG_GPIO_CTRL->DO[PROBER_JTAG_TCK_PORT].CLEAR = PROBER_JTAG_TCK_MASK;
    return tdo;
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_repeat(bool tms, bool tdi, size_t count, uint32_t half_period_cycles, uint32_t clock_hz)
{
    if (count == 0U || half_period_cycles == 0U) {
        return false;
    }
    (void)clock_hz;
    const unsigned limit = fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, half_period_cycles);
    while (count != 0U) {
        const unsigned clocks = MIN(count, limit);
        const uint32_t irq = fgpio_irq_mask();
        if (probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        jtag_write_level(PROBER_JTAG_TMS_PORT, PROBER_JTAG_TMS_MASK, tms ? 1U : 0U);
        jtag_write_level(PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_MASK, tdi ? 1U : 0U);
        uint32_t deadline = jtag_mcycle();
        for (uint32_t clock = 0U; clock < clocks; ++clock) {
            deadline += half_period_cycles;
            jtag_wait_until(deadline);
            PROBER_JTAG_GPIO_CTRL->DO[PROBER_JTAG_TCK_PORT].SET = PROBER_JTAG_TCK_MASK;
            deadline += half_period_cycles;
            jtag_wait_until(deadline);
            PROBER_JTAG_GPIO_CTRL->DO[PROBER_JTAG_TCK_PORT].CLEAR = PROBER_JTAG_TCK_MASK;
        }
        fgpio_irq_restore(irq);
        count -= clocks;
        if (count != 0U) {
            probex_watchdog_progress();
        }
    }
    return true;
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_clock_sample(bool tms, bool tdi, uint32_t half_period_cycles, uint32_t clock_hz, bool *tdo)
{
    (void)clock_hz;
    const bool sampled = jtag_clock_hot(tms, tdi, half_period_cycles);
    if (tdo != NULL) {
        *tdo = sampled;
    }
    return true;
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bit_count,
                               uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    if ((cycles == NULL) || (tdo == NULL) || (bit_count == 0U)) {
        return false;
    }

    if (probex_wire_arm_jtag_active()) {
        probex_memset(tdo, 0, (bit_count + 7U) / 8U);
        return probex_wire_arm_jtag_execute(cycles, tdo, bit_count);
    }
    return probex_wire_jtag_execute(cycles, tdo, bit_count, clock_hz);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_scan_dr_41_idle(const uint8_t tdi[6], uint8_t tdo[6], uint32_t additional_idle_cycles,
                                     uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    (void)clock_hz;
    return probex_wire_jtag_dmi_full(tdi, tdo, additional_idle_cycles);
}

PROBER_DEBUG_RAMFUNC
bool probex_board_jtag_bind_dmi_stream_backend(uint32_t clock_hz, jtag_dmi_stream_backend_t *backend)
{
    if (backend == NULL) {
        return false;
    }
    *backend = (jtag_dmi_stream_backend_t){ 0 };
    backend->scan_data = probex_wire_jtag_dmi_full;
    backend->scan_data_packed = probex_wire_jtag_dmi_data;
    backend->scan_status_packed = probex_wire_jtag_dmi_status;
    backend->periodic_batch = probex_wire_jtag_periodic_batch;
    if (clock_hz >= 8000000U) {
        backend->scan_status_packed_word = probex_wire_jtag_dmi_status_word;
        backend->burst = probex_wire_jtag_sba_burst;
        backend->rtt_read = probex_wire_jtag_rtt_read;
    }
    return true;
}
