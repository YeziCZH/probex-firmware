/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

static bool s_fgpio_swd_fast;
static unsigned s_fgpio_swd_slice_bits;

enum { SWD_PREFIXED_CAPTURE_CLOCKS = 34U, SWD_BURST_BAD_PARITY = 8U };

_Static_assert(FGPIO_DEBUG_DATA <= UINT8_MAX,
               "SWD transition masks must fit in one byte");
_Static_assert(HPM_FGPIO_BASE == 0x000c0000U && FGPIO_DEBUG_CLOCK == 64U &&
               offsetof(GPIO_Type, DI[GPIO_DI_GPIOA].VALUE) == 0x000U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].SET) == 0x104U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].CLEAR) == 0x108U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].TOGGLE) == 0x10cU &&
               offsetof(GPIO_Type, OE[GPIO_DO_GPIOA].SET) == 0x204U &&
               offsetof(GPIO_Type, OE[GPIO_DO_GPIOA].CLEAR) == 0x208U,
               "Fixed SWD assembly uses PA06 and the GPIOA register layout");

void fgpio_swd_tx_6(const uint8_t *mask, unsigned clocks, uint32_t final_fall);
#define SWD_SCALAR(mhz, half, odd) \
    void fgpio_swd_tx_##half(const uint8_t *mask, unsigned clocks, uint32_t final_fall); \
    void fgpio_swd_rx_##half(uint32_t *samples, unsigned clocks);
LITE_SWD_SCALAR_CLOCKS(SWD_SCALAR)
#undef SWD_SCALAR

_Static_assert(PROBER_JTAG_TMS_PIN == 7U, "The 30 MHz sampler reads PA07");
uint64_t fgpio_swd_rx_6(unsigned clocks, uint32_t clock_mask, volatile uint32_t *rise, volatile uint32_t *fall,
                        const volatile uint32_t *pin, volatile uint32_t *oe_clear);

#define FGPIO_CLOCK_RUN(protocol, half)                                                \
    case half:                                                                         \
        if (mask)                                                                      \
            fgpio_##protocol##_tx_##half(mask, clocks, park_high ? 0U : FGPIO_DEBUG_CLOCK); \
        else                                                                           \
            fgpio_##protocol##_rx_##half(samples, clocks);                              \
        return true

/* TX starts low with its first data bit preloaded. SWD RX leaves the
 * latest sample at bit 31 of the high word. */
__attribute__((noinline, noclone))
static PROBER_DEBUG_RAMFUNC bool fgpio_clocked_run(unsigned clocks, const uint8_t *mask, uint32_t *samples)
{
    const bool park_high = false;
    switch (g_fgpio_debug_ticks) {
#define SWD_SCALAR(mhz, half, odd) FGPIO_CLOCK_RUN(swd, half);
    LITE_SWD_SCALAR_CLOCKS(SWD_SCALAR)
#undef SWD_SCALAR
    default:
        return false;
    }
}

#undef FGPIO_CLOCK_RUN

#define FGPIO_SWD_MASK4(bits) \
    (((bits) & 1U ? FGPIO_DEBUG_DATA : 0U) | ((bits) & 2U ? FGPIO_DEBUG_DATA << 8U : 0U) | \
     ((bits) & 4U ? FGPIO_DEBUG_DATA << 16U : 0U) | ((bits) & 8U ? FGPIO_DEBUG_DATA << 24U : 0U))
const uint32_t g_fgpio_swd_mask4[16] = {
    FGPIO_SWD_MASK4(0), FGPIO_SWD_MASK4(1), FGPIO_SWD_MASK4(2), FGPIO_SWD_MASK4(3),
    FGPIO_SWD_MASK4(4), FGPIO_SWD_MASK4(5), FGPIO_SWD_MASK4(6), FGPIO_SWD_MASK4(7),
    FGPIO_SWD_MASK4(8), FGPIO_SWD_MASK4(9), FGPIO_SWD_MASK4(10), FGPIO_SWD_MASK4(11),
    FGPIO_SWD_MASK4(12), FGPIO_SWD_MASK4(13), FGPIO_SWD_MASK4(14), FGPIO_SWD_MASK4(15),
};
#undef FGPIO_SWD_MASK4

typedef union {
    uint8_t bytes[56];
    uint32_t words[14];
} fgpio_swd_tx_mask_t;

static inline __attribute__((always_inline))
void fgpio_swd_pack_tx(fgpio_swd_tx_mask_t *mask, unsigned clocks, uint32_t tx)
{
    uint32_t transitions = (tx ^ (tx << 1U)) & ~1U;
    for (unsigned bit = 0; bit < MIN(clocks, 32U); bit += 4U) {
        mask->words[bit / 4U] = g_fgpio_swd_mask4[transitions & 15U];
        transitions >>= 4U;
    }
    if (clocks > 32U) {
        const unsigned parity = (unsigned)__builtin_parity(tx);
        mask->words[8] = g_fgpio_swd_mask4[((tx >> 31U) ^ parity) | (parity << 1U)];
        for (unsigned bit = 36U; bit < clocks; bit += 4U)
            mask->words[bit / 4U] = 0U;
    }
}


__attribute__((noinline, noclone))
static PROBER_DEBUG_RAMFUNC bool fgpio_swd_fast_phase(unsigned clocks, bool drive, uint32_t tx, uint32_t *capture, uint32_t *prefix)
{
    union {
        fgpio_swd_tx_mask_t mask;
        uint32_t samples[2];
    } wire;

    if (drive) {
        fgpio_data(tx & 1U);
        FGPIO_DEBUG_OE.SET = FGPIO_DEBUG_DATA;
        fgpio_swd_pack_tx(&wire.mask, clocks, tx);
    } else {
        FGPIO_DEBUG_OE.CLEAR = FGPIO_DEBUG_DATA;
    }

    if (g_fgpio_debug_ticks == 6U) {
        if (drive) {
            fgpio_swd_tx_6(wire.mask.bytes, clocks, FGPIO_DEBUG_CLOCK);
        } else {
            const uint64_t wire_bits = fgpio_swd_rx_6(clocks, FGPIO_DEBUG_CLOCK, &FGPIO_DEBUG_DO.SET,
                &FGPIO_DEBUG_DO.CLEAR, &FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE, &FGPIO_DEBUG_OE.CLEAR);
            if (capture) {
                *capture = (uint32_t)wire_bits >> (prefix ? 0U : 32U - clocks);
            }
            if (prefix) {
                *prefix = (uint32_t)(wire_bits >> 32U);
            }
        }
        return true;
    }
    if (!fgpio_clocked_run(clocks, drive ? wire.mask.bytes : NULL, drive ? NULL : wire.samples))
        return false;

    if (capture)
        *capture = prefix ? wire.samples[1] : wire.samples[1] >> (32U - clocks);
    if (prefix)
        *prefix = wire.samples[0] >> 30U;
    return true;
}

PROBER_DEBUG_RAMFUNC
PROBER_FUNCTION_OPTIMIZE_O3
__attribute__((noinline, noclone))
static bool fgpio_swd_phase(unsigned clocks, bool drive, uint32_t tx, uint32_t *capture, uint32_t *prefix)
{
    if (!clocks || (drive ? clocks > sizeof(fgpio_swd_tx_mask_t) : clocks > SWD_PREFIXED_CAPTURE_CLOCKS) ||
        (prefix && clocks != SWD_PREFIXED_CAPTURE_CLOCKS) || (capture && !prefix && clocks > 32U))
        return false;
    if (s_fgpio_swd_fast)
        return fgpio_swd_fast_phase(clocks, drive, tx, capture, prefix);

    const uint32_t half = g_fgpio_debug_ticks;
    const bool parity = clocks > 32U && __builtin_parity(tx);
    uint32_t result = 0U;
    uint32_t first = 0U;
    for (unsigned bit = 0U; bit < clocks;) {
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != fgpio_debug_swd || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        uint32_t edge = probex_mcycle() + half;
        if (bit == 0U) {
            if (drive) {
                fgpio_data(tx & 1U);
                FGPIO_DEBUG_OE.SET = FGPIO_DEBUG_DATA;
            } else {
                FGPIO_DEBUG_OE.CLEAR = FGPIO_DEBUG_DATA;
            }
        }
        const unsigned end = MIN(clocks, bit + s_fgpio_swd_slice_bits);
        for (; bit < end; ++bit) {
            const uint32_t middle = fgpio_clock_begin(edge, half);
            if (drive) {
                fgpio_data(bit < 32U ? tx & 1U : bit == 32U && parity);
                tx >>= 1U;
            }
            /* Sample immediately before the rising edge. */
            fgpio_wait(middle);
            const unsigned pin = capture ? fgpio_sample() : 0U;
            FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_CLOCK;
            if (capture) {
                if (prefix && bit < 2U)
                    first |= pin << bit;
                else
                    result = (result >> 1U) | (pin << 31U);
            }
            edge = middle + half;
        }
        fgpio_wait(edge);
        FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
        fgpio_irq_restore(irq);
        if (bit < clocks) {
            probex_watchdog_progress();
        }
    }
    if (capture)
        *capture = result >> (prefix ? 0U : 32U - clocks);
    if (prefix)
        *prefix = first;
    return true;
}

static unsigned s_swd_period;

bool probex_swd_rate_supported(uint32_t hz)
{
    return lite_debug_clock_supported(hz);
}

void probex_swd_stop(void)
{
    fgpio_debug_stop(fgpio_debug_swd);
    s_swd_period = 0U;
}

PROBER_DEBUG_RAMFUNC
bool swd_wire_phase(unsigned period, unsigned clocks, bool drive, uint32_t tx, uint32_t *capture, uint32_t *prefix)
{
    (void)period;
    return fgpio_swd_phase(clocks, drive, tx, capture, prefix);
}

static bool swd_start(uint32_t hz, bool drive_data)
{
    if (hz < PROBEX_SWD_MIN_HZ || hz > PROBEX_ARM_JTAG_MAX_HZ || !probex_swd_rate_supported(hz))
        return false;
    const probex_status_t status = drive_data ? fgpio_debug_start(fgpio_debug_swd, hz) :
                                                fgpio_swd_start_released(hz);
    if (status != PROBER_STATUS_OK)
        return false;
    s_fgpio_swd_fast = hz >= 8000000U;
    s_fgpio_swd_slice_bits = fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, g_fgpio_debug_ticks);
    s_swd_period = 1U;
    return true;
}

bool probex_swd_start(uint32_t hz)
{
    return swd_start(hz, true);
}

bool probex_swd_start_sequence(uint32_t hz)
{
    return swd_start(hz, false);
}

bool probex_swd_sequence(unsigned bits, bool drive, uint64_t tx, uint64_t *rx)
{
    const unsigned period = s_swd_period;
    if (!s_fgpio_swd_fast)
        return swd_wire_sequence(period, bits, drive, tx, rx);

    const uint32_t irq = fgpio_irq_mask();
    const bool ok = g_fgpio_debug_owner == fgpio_debug_swd && !probex_usb_protocol_reset_pending() &&
        swd_wire_sequence(period, bits, drive, tx, rx);
    fgpio_irq_restore(irq);
    return ok;
}

PROBER_DEBUG_RAMFUNC
static bool swd_exchange_attempts(uint8_t request, uint32_t *data, uint8_t *ack, unsigned idle,
                                bool lead_idle, unsigned attempts)
{
    *ack = SWD_NO_ACK;
    const unsigned period = s_swd_period;
    bool ok = period != 0U;
    for (unsigned attempt = 0; ok && attempt < attempts; ++attempt) {
        if (s_fgpio_swd_fast) {
            const uint32_t irq = fgpio_irq_mask();
            ok = g_fgpio_debug_owner == fgpio_debug_swd && !probex_usb_protocol_reset_pending() &&
                swd_wire_packet(period, request, data, ack, idle, lead_idle && attempt == 0U);
            fgpio_irq_restore(irq);
        } else {
            ok = swd_wire_packet(period, request, data, ack, idle, lead_idle && attempt == 0U);
        }
        if (*ack != SWD_ACK_WAIT || (request & SWD_REQ_ORUN))
            break;
    }
    return ok;
}

static bool swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack, unsigned idle)
{
    return swd_exchange_attempts(request, data, ack, idle, false, SWD_MAX_ATTEMPTS);
}

bool probex_swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack)
{
    return swd_exchange(request, data, ack, 1U);
}

static bool swd_select(unsigned period)
{
    if (!s_fgpio_swd_fast)
        return swd_wire_select_sequence(period);
    const uint32_t irq = fgpio_irq_mask();
    const bool ok = g_fgpio_debug_owner == fgpio_debug_swd && !probex_usb_protocol_reset_pending() &&
        swd_wire_select_sequence(period);
    fgpio_irq_restore(irq);
    return ok;
}

bool probex_swd_transfer(uint32_t hz, bool select_swd, uint8_t request, uint32_t *data, uint8_t *ack)
{
    *ack = SWD_NO_ACK;
    if (!probex_swd_start(hz))
        return false;
    /* Standalone register accesses keep eight idle clocks before releasing
     * the pads. The shorter MEM-AP timing assumes an active session. */
    bool ok = (!select_swd || swd_select(s_swd_period)) && swd_exchange(request, data, ack, 8U);
    /* A cold link can miss the initial selection. Retry only DPIDR, with
     * a line reset so no AP operation can be replayed. */
    if (select_swd && (request & 15U) == SWD_REQ_READ && (!ok || *ack != SWD_ACK_OK) &&
        !probex_usb_protocol_reset_pending()) {
        probex_swd_stop();
        ok = probex_swd_start(hz) && swd_select(s_swd_period) && swd_exchange(request, data, ack, 8U);
    }
    probex_swd_stop();
    return ok;
}

/* The caller has already clocked the ACK, including write turnaround. */
static inline __attribute__((always_inline))
bool swd_burst_retry(uint8_t request, uint32_t *data, uint8_t ack, unsigned idle)
{
    const bool read = (request & SWD_REQ_READ) != 0U;
    const uint32_t irq = fgpio_irq_mask();
    if (g_fgpio_debug_owner != fgpio_debug_swd || probex_usb_protocol_reset_pending()) {
        fgpio_irq_restore(irq);
        return false;
    }
    if (ack != SWD_ACK_WAIT && ack != SWD_ACK_FAULT) {
        (void)swd_wire_phase(s_swd_period, read ? 34U : 33U, false, 0U, NULL, NULL);
        fgpio_irq_restore(irq);
        return false;
    }
    if (read)
        (void)swd_wire_phase(s_swd_period, 1U, false, 0U, NULL, NULL);
    (void)swd_wire_phase(s_swd_period, 8U, true, 0U, NULL, NULL);
    fgpio_irq_restore(irq);
    return ack == SWD_ACK_WAIT &&
        swd_exchange_attempts(request, data, &ack, idle, false, SWD_MAX_ATTEMPTS - 1U) &&
        ack == SWD_ACK_OK;
}

typedef unsigned (*swd_clock_words_fn)(unsigned *remaining, uintptr_t buffer, uint32_t ticks);

#define SWD_DRW_KERNELS(mhz, half, odd) \
    unsigned swd_drw_read_##half(unsigned *remaining, uintptr_t buffer, uint32_t ticks); \
    unsigned swd_drw_write_##half(unsigned *remaining, uintptr_t buffer, uint32_t ticks);
LITE_DEBUG_SHORT_PHASE_CLOCKS(SWD_DRW_KERNELS)
SWD_DRW_KERNELS(0, 0, 0)
#undef SWD_DRW_KERNELS

static swd_clock_words_fn swd_clock_kernel(unsigned half, bool write)
{
    switch (half) {
#define SWD_DRW_SELECT(mhz, half, odd) \
    case half: return write ? swd_drw_write_##half : swd_drw_read_##half;
    LITE_DEBUG_SHORT_PHASE_CLOCKS(SWD_DRW_SELECT)
#undef SWD_DRW_SELECT
    default: return write ? swd_drw_write_0 : swd_drw_read_0;
    }
}


/* At 30 MHz a2 supplies seven transitions after START. The fixed
 * kernel consumes one instruction here, as for the literal DRW header. */
static inline unsigned swd_header_transitions(unsigned request)
{
    const unsigned header = 0x81U | (request << 1U) | ((unsigned)__builtin_parity(request) << 5U);
    return (header ^ (header << 1U)) >> 1U;
}

static bool swd_mem_ap_burst(uint8_t request, unsigned words, const uint8_t *write_data, uint8_t *read_data)
{
    const bool write = write_data != NULL;
    const unsigned half = g_fgpio_debug_ticks;
    const unsigned argument = half == 6U ? swd_header_transitions(request) : half;
    swd_clock_words_fn kernel = swd_clock_kernel(half, write);
    uintptr_t buffer = (uintptr_t)(write ? write_data : read_data);
    /* Include header, turnaround, parity and the idle clock in each word. */
    const unsigned limit = MAX(1U, fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, g_fgpio_debug_ticks) / 48U);
    while (words) {
        const unsigned count = MIN(words, limit);
        unsigned remaining = count;
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != fgpio_debug_swd || g_fgpio_debug_ticks != half ||
            probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        const unsigned ack = kernel(&remaining, buffer, argument);
        fgpio_irq_restore(irq);
        const unsigned completed = count - remaining;
        buffer += completed * 4U;
        words -= completed;
        if (remaining == 0U)
            continue;
        if (ack == SWD_BURST_BAD_PARITY) {
            (void)probex_swd_sequence(8U, true, 0U, NULL);
            return false;
        }
        uint32_t value = write ? probex_load_le32((const uint8_t *)buffer) : 0U;
        if (!swd_burst_retry(request, &value, (uint8_t)ack, 1U))
            return false;
        if (!write)
            probex_store_le32((uint8_t *)buffer, value);
        buffer += 4U;
        --words;
    }
    return true;
}

#ifdef PROBEX_SWD_WINDOW_30
bool probex_swd_window_word(uint8_t request, uint32_t *data)
{
    if (!s_swd_period || g_fgpio_debug_ticks != 6U)
        return false;
    uint8_t *bytes = (uint8_t *)data;
    return (request & SWD_REQ_READ) ? swd_mem_ap_burst(request, 1U, NULL, bytes)
                                    : swd_mem_ap_burst(request, 1U, bytes, NULL);
}
#endif

PROBER_DEBUG_RAMFUNC
bool probex_swd_mem_ap_burst(unsigned words, const uint8_t *write_data, uint8_t *read_data)
{
    if (s_swd_period == 0U)
        return words == 0U;

    if (!write_data && !read_data)
        return words == 0U;
    if (write_data && ((uintptr_t)write_data & 3U))
        return false;
    if (!s_fgpio_swd_fast || (!write_data && ((uintptr_t)read_data & 1U))) {
        const uint8_t request = write_data ? 0x0dU : 0x0fU;
        for (unsigned i = 0U; i < words; ++i) {
            uint32_t data = write_data ? probex_load_le32(write_data + 4U * i) : 0U;
            uint8_t ack;
            /* Clock the preceding transfer's idle bit with this request. */
            if (!swd_exchange_attempts(request, &data, &ack, i + 1U == words, i != 0U, SWD_MAX_ATTEMPTS) ||
                ack != SWD_ACK_OK)
                return false;
            if (!write_data)
                probex_store_le32(read_data + 4U * i, data);
        }
        return true;
    }
    return swd_mem_ap_burst(write_data ? 0x0dU : 0x0fU, words, write_data, read_data);
}

bool probex_board_swd_prepare_clock(uint32_t hz)
{
    return probex_swd_rate_supported(hz) && clock_get_frequency(clock_cpu0) == PROBER_BOARD_CPU_CLOCK_HZ;
}

