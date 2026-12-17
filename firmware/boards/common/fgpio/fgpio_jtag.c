/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

#ifdef PROBEX_LITE_FGPIO_PACED
#include "debug_transport.h"
#include "jtag_paced.h"
#endif

_Static_assert(HPM_FGPIO_BASE == 0x000c0000U && FGPIO_DEBUG_CLOCK == 64U &&
               offsetof(GPIO_Type, DI[GPIO_DI_GPIOA].VALUE) == 0x000U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].SET) == 0x104U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].CLEAR) == 0x108U &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].TOGGLE) == 0x10cU,
               "Fixed JTAG assembly uses PA06 and the GPIOA register layout");

#define CAPTURE_WORD(mhz, half, odd) \
    void fgpio_jtag_##half(const uint8_t *mask, uint32_t *samples, unsigned count);
LITE_DEBUG_FAST_CLOCKS(CAPTURE_WORD)
#undef CAPTURE_WORD
void fgpio_jtag_6_late(const uint8_t *mask, uint32_t *samples, unsigned count);

#define CAPTURE_BYTE(half, late) \
    void fgpio_jtag_periodic_##half(const uint8_t *mask, uint8_t *samples, unsigned count);
LITE_PERIODIC_JTAG_PROFILES(CAPTURE_BYTE)
#undef CAPTURE_BYTE

PROBER_DEBUG_RAMFUNC void fgpio_jtag_clock(const uint8_t *mask, uint32_t *samples, unsigned count)
{
    const uint32_t half = g_fgpio_debug_ticks;
    if (half == 6U && g_fgpio_debug_owner == fgpio_debug_idle) {
        fgpio_jtag_6_late(mask, samples, count);
        return;
    }
    switch (half) {
#define FGPIO_LITE_JTAG_RUN(mhz, half, odd) case half: fgpio_jtag_##half(mask, samples, count); return;
    LITE_DEBUG_FAST_CLOCKS(FGPIO_LITE_JTAG_RUN)
#undef FGPIO_LITE_JTAG_RUN
    default: break;
    }
    uint32_t edge = probex_mcycle() + half;
    for (unsigned i = 0; i < count; ++i) {
        fgpio_wait(edge);
        FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
        FGPIO_DEBUG_DO.TOGGLE = mask[i];
        fgpio_wait(edge + half);
        FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_CLOCK;
        fgpio_wait(edge + half + half / 3U);
        samples[i + 1U] = FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE;
        edge += 2U * half;
    }
    fgpio_wait(edge);
    FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
}

bool fgpio_jtag_clock_checked(const uint8_t *mask, uint32_t *samples, unsigned count,
                                                  unsigned half, fgpio_debug_owner_t owner)
{
    const unsigned limit = fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, half);
    for (unsigned offset = 0U; offset < count;) {
        const unsigned chunk = MIN(limit, count - offset);
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != owner || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        g_fgpio_debug_ticks = half;
        if (offset == 0U) {
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        }
        fgpio_jtag_clock(mask + offset, samples + offset, chunk);
        offset += chunk;
        if (offset == count) {
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        }
        fgpio_irq_restore(irq);
        if (offset < count) {
            probex_watchdog_progress();
        }
    }
    return true;
}

static PROBER_DEBUG_RAMFUNC bool fgpio_jtag_execute_deadline(const uint8_t *cycles, uint8_t *tdo,
                                                            size_t count, fgpio_debug_owner_t owner)
{
    const unsigned half = g_fgpio_debug_ticks;
    const unsigned limit = fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, half);
    unsigned previous = 3U;
    uint8_t packed = 0U;
    for (size_t bit = 0U; bit < count;) {
        const size_t end = MIN(count, bit + limit);
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != owner || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        if (bit == 0U && owner == fgpio_debug_jtag) {
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        }
        uint32_t edge = probex_mcycle() + half;
        for (; bit < end; ++bit) {
            const unsigned next = (cycles[bit / 4U] >> (2U * (bit % 4U))) & 3U;
            const unsigned delta = previous ^ next;
            previous = next;
            fgpio_wait(edge);
            FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
            FGPIO_DEBUG_DO.TOGGLE = ((delta & 1U) << PROBER_JTAG_TDI_PIN) |
                ((delta >> 1U) << PROBER_JTAG_TMS_PIN);
            fgpio_wait(edge + half);
            FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_CLOCK;
            fgpio_wait(edge + half + half / 3U);
            packed |= (uint8_t)(!!(FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE & FGPIO_JTAG_TDO) << (bit % 8U));
            if (bit % 8U == 7U || bit + 1U == count) {
                tdo[bit / 8U] |= packed;
                packed = 0U;
            }
            edge += 2U * half;
        }
        fgpio_wait(edge);
        FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
        if (bit == count) {
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        }
        fgpio_irq_restore(irq);
        if (bit < count) {
            probex_watchdog_progress();
        }
    }
    return true;
}

static __attribute__((noinline)) bool fgpio_jtag_execute_fixed(const uint8_t *cycles, uint8_t *tdo,
                                                              size_t count, fgpio_debug_owner_t owner)
{
    unsigned previous = 3U;
    for (size_t base = 0; base < count; base += 64U) {
        const unsigned chunk = MIN(count - base, 64U);
        uint8_t masks[64];
        uint32_t samples[65];
        for (unsigned i = 0; i < chunk; ++i) {
            const unsigned bits = (cycles[(base + i) / 4U] >> ((i % 4U) * 2U)) & 3U;
            const unsigned delta = previous ^ bits;
            masks[i] = ((delta & 1U) << PROBER_JTAG_TDI_PIN) | ((delta >> 1U) << PROBER_JTAG_TMS_PIN);
            previous = bits;
        }
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != owner || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            return false;
        }
        /* The TAP reset leaves TMS low. Start the first chunk from the
         * high TMS/TDI state used to calculate its transition masks. */
        if (base == 0U && owner == fgpio_debug_jtag)
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_jtag_clock(masks, samples, chunk);
        if (base + chunk == count)
            FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_irq_restore(irq);
        for (unsigned i = 0; i < chunk; ++i)
            tdo[(base + i) / 8U] |= (uint8_t)(!!(samples[i + 1U] & FGPIO_JTAG_TDO) << (i % 8U));
    }
    return true;
}

bool fgpio_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, fgpio_debug_owner_t owner)
{
    if (g_fgpio_debug_ticks > 45U) {
        return fgpio_jtag_execute_deadline(cycles, tdo, count, owner);
    }
    return fgpio_jtag_execute_fixed(cycles, tdo, count, owner);
}


void probex_wire_emergency_disable(void)
{
    if (probex_wire_arm_jtag_active())
        probex_wire_arm_jtag_stop();
    else
        fgpio_debug_stop(g_fgpio_debug_owner);
}

bool probex_wire_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, uint32_t hz)
{
    if (hz == 0U || clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ)
        return false;
    const unsigned half = (PROBER_BOARD_CPU_CLOCK_HZ + hz) / (2U * hz);
    if (!scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, hz >= 4000000U ? half : 0U))
        return false;
    g_fgpio_debug_ticks = half;
    FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
    /* Use the precomputed edge schedule below the fixed-clock kernels. */
    if (hz >= 4000000U) {
        return fgpio_raw_jtag_shift(cycles, tdo, count, g_fgpio_debug_ticks);
    }
    probex_memset(tdo, 0, (count + 7U) / 8U);
    return fgpio_jtag_execute(cycles, tdo, count, fgpio_debug_idle);
}

static uint32_t s_lite_jtag_tdi_mask4[16];

static void fgpio_lite_jtag_init_tdi_masks(void)
{
    const unsigned shift = PROBER_JTAG_TMS_PIN - PROBER_JTAG_TDI_PIN;
    for (unsigned i = 0; i < 16U; ++i)
        s_lite_jtag_tdi_mask4[i] = g_fgpio_swd_mask4[i] >> shift;
}

bool probex_wire_jtag_prepare(uint32_t hz)
{
    if (hz == 0U || clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ)
        return false;
    const unsigned half = (PROBER_BOARD_CPU_CLOCK_HZ + hz) / (2U * hz);
    if (!scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, hz >= 4000000U ? half : 0U))
        return false;
    g_fgpio_lite_jtag_ticks = half;
    fgpio_lite_jtag_init_tdi_masks();
    return true;
}

static inline __attribute__((always_inline)) uint32_t fgpio_tdo_nibble(const uint32_t *samples)
{
    return ((samples[0] & FGPIO_JTAG_TDO) >> PROBER_JTAG_TDO_PIN) |
           ((samples[1] & FGPIO_JTAG_TDO) >> (PROBER_JTAG_TDO_PIN - 1U)) |
           ((samples[2] & FGPIO_JTAG_TDO) >> (PROBER_JTAG_TDO_PIN - 2U)) |
           ((samples[3] & FGPIO_JTAG_TDO) >> (PROBER_JTAG_TDO_PIN - 3U));
}

#ifdef PROBEX_LITE_FGPIO_PACED
/* The paced engine parks both data lines low. Its requests already describe
 * TDI transitions, including the return to zero after Shift-DR. */
static inline ATTR_ALWAYS_INLINE uint64_t lite_paced_dmi(
    uint32_t low, uint32_t high, uint32_t tms, uint32_t idle,
    void (*shift)(const uint8_t *, uint32_t *, unsigned))
{
    uint32_t masks[16];
    uint32_t samples[65];
    for (unsigned i = 0U; i < 8U; ++i) {
        masks[i] = s_lite_jtag_tdi_mask4[low & 15U];
        low >>= 4U;
    }
    for (unsigned i = 8U; i < 12U; ++i) {
        masks[i] = s_lite_jtag_tdi_mask4[high & 15U];
        high >>= 4U;
    }
    masks[12] = masks[13] = masks[14] = masks[15] = 0U;
    uint8_t *bytes = (uint8_t *)masks;
    bytes[0] |= tms;
    bytes[1] |= FGPIO_DEBUG_DATA;
    bytes[43] |= FGPIO_DEBUG_DATA;
    bytes[45] |= FGPIO_DEBUG_DATA;
    shift(bytes, samples, 46U + idle);

    const uint32_t *p = samples + 4;
    uint32_t response = 0U;
    for (unsigned bit = 0U; bit < 32U; bit += 4U, p += 4U)
        response |= fgpio_tdo_nibble(p) << bit;
    return response | ((uint64_t)fgpio_tdo_nibble(p) << 32U);
}

static PROBER_DEBUG_RAMFUNC uint64_t lite_paced_dmi_25(uint32_t low, uint32_t high, uint32_t tms, uint32_t idle)
{
    return lite_paced_dmi(low, high, tms, idle, fgpio_jtag_7);
}

static PROBER_DEBUG_RAMFUNC uint64_t lite_paced_dmi_30(uint32_t low, uint32_t high, uint32_t tms, uint32_t idle)
{
    return lite_paced_dmi(low, high, tms, idle, fgpio_jtag_6_late);
}

static PROBER_DEBUG_RAMFUNC uint64_t lite_paced_dmi_slow(uint32_t low, uint32_t high, uint32_t tms, uint32_t idle)
{
    g_fgpio_debug_ticks = g_fgpio_lite_jtag_ticks;
    return lite_paced_dmi(low, high, tms, idle, fgpio_jtag_clock);
}

PROBER_DEBUG_RAMFUNC bool probex_hpm_paced_jtag_active(void)
{
    return g_fgpio_debug_owner == fgpio_debug_idle;
}

PROBER_DEBUG_RAMFUNC bool probex_hpm_paced_jtag_voltage_safe(void)
{
    return true;
}

static probex_status_t lite_paced_word_start(const debug_transport_dmi_stream_t *stream, uint32_t idle,
                                           uint32_t address, uint32_t period_us, uint32_t total, uint16_t frame)
{
    const debug_transport_status_t transport = debug_transport_get_status();
    if (transport.type != DEBUG_TRANSPORT_JTAG_GPIO || period_us < 10U)
        return PROBER_STATUS_UNAVAILABLE;
    dmi_kernel_t scan;
    switch (transport.clock_hz) {
        case 25000000U: scan = lite_paced_dmi_25; break;
        case 30000000U: scan = lite_paced_dmi_30; break;
        default: {
            const uint32_t cycles_per_us = PROBER_BOARD_CPU_CLOCK_HZ / 1000000U;
            const uint32_t wire_cycles = 2U * g_fgpio_lite_jtag_ticks * (46U + idle);
            /* Allow one scan per deadline, with time for USB and ISR overhead. */
            if (transport.clock_hz < 1000000U ||
                period_us * cycles_per_us < 2U * wire_cycles + 10U * cycles_per_us)
                return PROBER_STATUS_UNAVAILABLE;
            scan = lite_paced_dmi_slow;
            break;
        }
    }
    return jtag_paced_stream_start(stream, scan, idle, address, period_us, total, frame);
}

const probex_paced_stream_t probex_lite_paced_stream = {
    .slot_bytes = PROBEX_PACED_SLOT_BYTES,
    .start_word = lite_paced_word_start,
    .rt_source = {jtag_paced_poll, jtag_paced_runway_cycles},
    .timer_preempt = jtag_paced_is_preempting,
    .ready = jtag_paced_stream_ready,
    .take = jtag_paced_stream_take,
    .stop = jtag_paced_stream_stop,
};
#endif

typedef union {
    uint32_t words[16];
    uint8_t bytes[64];
} lite_jtag_dmi_masks_t;

static lite_jtag_dmi_masks_t s_lite_jtag_read_masks;
static uint32_t s_lite_jtag_read_high = UINT32_MAX;

/* A 41-bit DMI scan starts and finishes in Run-Test/Idle. TDI and TMS
 * are parked high between scans. Prepare four transition masks per word. */
static inline __attribute__((always_inline))
void fgpio_lite_jtag_build_masks(lite_jtag_dmi_masks_t *masks, uint32_t low, uint32_t high)
{
    const uint32_t high_bits = high & 0x1ffU;
    const uint32_t low_diff = low ^ (low << 1U);
    const uint32_t high_diff = high_bits ^ (high_bits << 1U) ^ (low >> 31U);
    uint32_t transitions = (low_diff << 3U) | 1U;
    for (unsigned word = 0; word < 8U; ++word) {
        masks->words[word] = g_fgpio_swd_mask4[transitions & 15U] >>
            (PROBER_JTAG_TMS_PIN - PROBER_JTAG_TDI_PIN);
        transitions >>= 4U;
    }
    transitions = (high_diff << 3U) | (low_diff >> 29U);
    for (unsigned word = 8U; word < 12U; ++word) {
        masks->words[word] = g_fgpio_swd_mask4[transitions & 15U] >>
            (PROBER_JTAG_TMS_PIN - PROBER_JTAG_TDI_PIN);
        transitions >>= 4U;
    }
    masks->bytes[1]  |= FGPIO_DEBUG_DATA;  /* Select-DR -> Capture-DR. */
    masks->bytes[43] |= FGPIO_DEBUG_DATA; /* Last bit and Exit1-DR. */
    masks->bytes[45] |= FGPIO_DEBUG_DATA; /* Update-DR -> Idle. */
    for (unsigned word = 12U; word < 16U; ++word)
        masks->words[word] = 0U;
}

static PROBER_DEBUG_RAMFUNC PROBER_FUNCTION_OPTIMIZE_O3
uint64_t fgpio_lite_jtag_dmi_scan(uint32_t low, uint32_t high, uint32_t idle, bool capture)
{
    lite_jtag_dmi_masks_t masks;
    uint32_t samples[65];
    const uint8_t *wire_masks = masks.bytes;

    /* Identical zero-data DMI reads (such as SBDATA0 with auto-increment)
     * need exactly the same pin transitions. Reuse the read mask. */
    if (g_fgpio_lite_jtag_ticks == 6U && low == 1U && high <= 0x1fcU && (high & 3U) == 0U) {
        if (s_lite_jtag_read_high != high) {
            fgpio_lite_jtag_build_masks(&s_lite_jtag_read_masks, low, high);
            s_lite_jtag_read_high = high;
        }
        wire_masks = s_lite_jtag_read_masks.bytes;
    } else {
        fgpio_lite_jtag_build_masks(&masks, low, high);
    }

    const uint32_t inline_idle = MIN(idle, 18U);
    if (!fgpio_jtag_clock_checked(wire_masks, samples, 46U + inline_idle, g_fgpio_lite_jtag_ticks,
                                 fgpio_debug_idle)) {
        return 0U;
    }

    const uint32_t *p = samples + 4U;
    uint64_t response = (1ULL << 63U) | ((p[0] & FGPIO_JTAG_TDO) >> PROBER_JTAG_TDO_PIN) |
        ((p[1] & FGPIO_JTAG_TDO) >> (PROBER_JTAG_TDO_PIN - 1U));
    if (capture) {
        uint32_t response_low = 0U;
        uint32_t response_high = 0U;
        for (unsigned bit = 0; bit < 32U; bit += 4U, p += 4U)
            response_low |= fgpio_tdo_nibble(p) << bit;
        response_high = fgpio_tdo_nibble(p) | (fgpio_tdo_nibble(p + 4U) << 4U) |
                        ((uint32_t)!!(p[8] & FGPIO_JTAG_TDO) << 8U);
        response = (1ULL << 63U) | ((uint64_t)response_high << 32U) | response_low;
    }
    if (idle > inline_idle) {
        memset(masks.bytes, 0, sizeof(masks.bytes));
        /* Start each extra chunk from parked levels and hold TMS low. */
        masks.bytes[0] = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        for (uint32_t remaining = idle - inline_idle; remaining;) {
            const uint32_t count = MIN(remaining, 64U);
            if (!fgpio_jtag_clock_checked(masks.bytes, samples, count, g_fgpio_lite_jtag_ticks,
                                          fgpio_debug_idle)) {
                return 0U;
            }
            remaining -= count;
        }
    }
    return response;
}

PROBER_DEBUG_RAMFUNC
bool probex_wire_jtag_dmi_full(const uint8_t tdi[6], uint8_t tdo[6], uint32_t idle)
{
    const uint32_t low = (uint32_t)tdi[0] | ((uint32_t)tdi[1] << 8U) |
        ((uint32_t)tdi[2] << 16U) | ((uint32_t)tdi[3] << 24U);
    const uint32_t high = (uint32_t)tdi[4] | ((uint32_t)tdi[5] << 8U);
    const uint64_t response = fgpio_lite_jtag_dmi_scan(low, high, idle, true);
    if (response == 0U)
        return false;
    for (unsigned i = 0; i < 5U; ++i)
        tdo[i] = (uint8_t)(response >> (8U * i));
    tdo[5] = (response >> 40U) & 1U;
    return true;
}

PROBER_DEBUG_RAMFUNC
uint64_t probex_wire_jtag_dmi_data(uint32_t low, uint32_t high, uint32_t idle)
{
    const uint64_t response = fgpio_lite_jtag_dmi_scan(low, high, idle, true);
    return (response >> 63U) ? jtag_dmi_pack_data(response) : 0U;
}

PROBER_DEBUG_RAMFUNC
uint32_t probex_wire_jtag_dmi_status(uint32_t low, uint32_t high, uint32_t idle)
{
    const uint64_t response = fgpio_lite_jtag_dmi_scan(low, high, idle, false);
    return ((uint32_t)(response >> 63U) << 2U) | ((uint32_t)response & 3U);
}


#define LITE_DMI_SCAN_CLOCKS 46U
#define LITE_DMI_MAX_INLINE_IDLE 18U

typedef void (*periodic_jtag_shift_fn)(const uint8_t *, uint8_t *, unsigned);

typedef struct {
    const debug_transport_dmi_stream_t *stream;
    periodic_jtag_shift_fn shift;
    const uint8_t *read_masks;
    unsigned clocks;
    uint8_t width;
    probex_usb_reset_guard_t reset_guard;
} periodic_jtag_executor_t;

static inline __attribute__((always_inline)) bool periodic_jtag_guard(const periodic_jtag_executor_t *executor)
{
    return g_fgpio_debug_owner == fgpio_debug_idle &&
        !*executor->reset_guard.requested && !*executor->reset_guard.rx_overflow &&
        !probex_pal_usb_link_event_pending() &&
        debug_transport_dmi_stream_bound_guard_fast_inline(executor->stream);
}

static inline __attribute__((always_inline)) uint32_t periodic_jtag_ack(const uint8_t *bits)
{
    return ((bits[4] & FGPIO_JTAG_TDO) >> PROBER_JTAG_TDO_PIN) |
        ((bits[5] & FGPIO_JTAG_TDO) >> (PROBER_JTAG_TDO_PIN - 1U));
}

static inline __attribute__((always_inline)) uint64_t periodic_jtag_cycle(void)
{
    uint32_t high, low, high_after;
    do {
        high = read_csr(CSR_MCYCLEH);
        low = probex_mcycle();
        high_after = read_csr(CSR_MCYCLEH);
    } while (high != high_after);
    return ((uint64_t)high << 32U) | low;
}

/* Low-rate TDO is sampled while TCK is high. Keep IRQs enabled and
 * keep the normal absolute deadlines. Rebase after an overrun beyond
 * the ordinary wait-loop and GPIO write jitter, so long IRQ delays
 * do not compress later clocks.
 * USB emergency release clears OE. This scanner only writes DO. */
static PROBER_DEBUG_RAMFUNC bool periodic_jtag_scan_deadline(const periodic_jtag_executor_t *executor,
                                                             const uint8_t *masks, uint8_t *capture,
                                                             unsigned clocks)
{
    const uint32_t half = g_fgpio_lite_jtag_ticks;
    const uint32_t sample = half / 3U;
    /* Allow the deadline polling and GPIO write to retire. The 360 MHz
     * ProbeX CPU uses the same limit at all six low-rate profiles. */
    const int32_t dispatch_slack = 12;
    const unsigned clocks_per_check = (PROBER_BOARD_CPU_CLOCK_HZ / 250000U) / (2U * half);
    if (!periodic_jtag_guard(executor)) {
        return false;
    }

    FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
    FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
    uint32_t falling = probex_mcycle();
    unsigned index = 0U;
    while (index < clocks) {
        const unsigned end = MIN(index + clocks_per_check, clocks);
        do {
            FGPIO_DEBUG_DO.TOGGLE = masks[index];
            uint32_t rising = falling + half;
            fgpio_wait(rising);
            FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_CLOCK;
            const uint32_t observed_rise = probex_mcycle();
            if ((int32_t)(observed_rise - rising) > dispatch_slack) {
                rising = observed_rise;
            }
            fgpio_wait(rising + sample);
            capture[++index] = (uint8_t)FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE;
            falling = rising + half;
            fgpio_wait(falling);
            FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_CLOCK;
            const uint32_t observed_fall = probex_mcycle();
            if ((int32_t)(observed_fall - falling) > dispatch_slack) {
                falling = observed_fall;
            }
        } while (index != end);
        if (!periodic_jtag_guard(executor)) {
            jtag_tap_invalidate();
            return false;
        }
    }
    FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
    return true;
}

/* Reuse the calibrated word-capture shifter at 8–12 MHz. Packing
 * only the response fields needed by the sampler avoids extra clock kernels. */
static PROBER_DEBUG_RAMFUNC bool periodic_jtag_scan_words(const periodic_jtag_executor_t *executor,
                                                          const uint8_t *masks, uint8_t *capture,
                                                          unsigned clocks, bool take_data)
{
    uint32_t words[1U + LITE_DMI_SCAN_CLOCKS + LITE_DMI_MAX_INLINE_IDLE];
    const uint32_t irq = fgpio_irq_mask();
    const bool allowed = periodic_jtag_guard(executor);
    if (allowed) {
        g_fgpio_debug_ticks = g_fgpio_lite_jtag_ticks;
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_jtag_clock(masks, words, clocks);
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
    }
    fgpio_irq_restore(irq);
    if (allowed) {
        const unsigned end = take_data ? 38U : 6U;
        for (unsigned i = 4U; i < end; ++i) {
            capture[i] = (uint8_t)words[i];
        }
    }
    return allowed;
}

static inline __attribute__((always_inline)) bool periodic_jtag_scan(const periodic_jtag_executor_t *executor,
                                                                     const uint8_t *masks, uint8_t *capture,
                                                                     unsigned clocks, bool take_data)
{
    const periodic_jtag_shift_fn shift = executor->shift;
    if (shift == NULL) {
        return g_fgpio_lite_jtag_ticks < 30U ? periodic_jtag_scan_words(executor, masks, capture, clocks, take_data) :
                                        periodic_jtag_scan_deadline(executor, masks, capture, clocks);
    }
    const uint32_t irq = fgpio_irq_mask();
    const bool allowed = periodic_jtag_guard(executor);
    if (allowed) {
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        shift(masks, capture, clocks);
        /* The shifter has already driven the last falling edge. */
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
    }
    fgpio_irq_restore(irq);
    return allowed;
}

/* A chunk owns GPIO masks only. The previous DMI response can belong to
 * an earlier chunk or sample and is always written to its original slot. */
static PROBER_DEBUG_RAMFUNC PROBER_FUNCTION_OPTIMIZE_O3 __attribute__((noinline))
uint32_t periodic_jtag_execute(const periodic_jtag_executor_t *executor,
    const lite_jtag_dmi_masks_t *begin, const lite_jtag_dmi_masks_t *end,
    uint8_t *records, uint32_t stride, uint16_t count, uint8_t *previous)
{
    uint8_t capture[3U + LITE_DMI_SCAN_CLOCKS + LITE_DMI_MAX_INLINE_IDLE] __attribute__((aligned(4)));
    uint8_t second[1U + LITE_DMI_SCAN_CLOCKS + LITE_DMI_MAX_INLINE_IDLE];
    uint32_t complete = 0U;
    do {
        uint8_t *destination = records;
        if (stride != 0U) {
            probex_store_le64(records, periodic_jtag_cycle());
            destination += 8U;
        }
        for (const lite_jtag_dmi_masks_t *masks = begin; masks != end; ++masks) {
            if (!periodic_jtag_scan(executor, masks->bytes, capture + 2U, executor->clocks, true)) {
                return (1U << 16U) | complete;
            }
            const uint32_t first_ack = periodic_jtag_ack(capture + 2U);
            if (first_ack != 0U) {
                return (first_ack << 18U) | complete;
            }
            if (!periodic_jtag_scan(executor, executor->read_masks, second, executor->clocks, false)) {
                return (1U << 16U) | complete;
            }
            const uint32_t second_ack = periodic_jtag_ack(second);
            if (second_ack != 0U) {
                return (1U << 17U) | (second_ack << 18U) | complete;
            }
            if (previous != NULL) {
                uint32_t data = 0U;
                for (unsigned i = 0U; i < 8U; ++i) {
                    uint32_t bits;
                    __builtin_memcpy(&bits, capture + 8U + 4U * i, sizeof(bits));
                    const uint32_t nibble = ((bits & 0x10101010U) * 0x01020408U) >> 28U;
                    data |= nibble << (4U * i);
                }
                debug_dmi_sample_store(previous, executor->width, data);
            }
            previous = destination;
            destination += executor->width;
            ++complete;
        }
        records += stride;
    } while (--count != 0U);
    return complete;
}

#define PERIODIC_JTAG_MASK_COUNT 64U

/* Split only at mask-buffer boundaries. Each chunk consumes the next range
 * of addresses in caller order, including repeated or overlapping ranges. */
static PROBER_DEBUG_RAMFUNC __attribute__((optimize("Os")))
uint32_t periodic_jtag_execute_large(const periodic_jtag_executor_t *executor, lite_jtag_dmi_masks_t *masks,
    const debug_dmi_sample_region_t *regions, uint8_t *records, uint32_t stride, uint16_t count, uint16_t words)
{
    uint8_t *previous = NULL;
    uint32_t complete = 0U;
    for (uint16_t sample = 0U; sample < count; ++sample, records += stride) {
        const debug_dmi_sample_region_t *region = regions;
        uint16_t remaining = region->words;
        uint32_t address = region->address;
        uint8_t *destination = records + 8U;
        for (uint16_t offset = 0U; offset < words;) {
            const uint16_t length = MIN((uint16_t)(words - offset), PERIODIC_JTAG_MASK_COUNT);
            for (uint16_t i = 0U; i < length; ++i) {
                if (remaining == 0U) {
                    ++region;
                    address = region->address;
                    remaining = region->words;
                }
                fgpio_lite_jtag_build_masks(&masks[i], 2U | (address << 2U), (0x39U << 2U) | (address >> 30U));
                address += executor->width;
                --remaining;
            }
            if (offset == 0U) {
                probex_store_le64(records, periodic_jtag_cycle());
            }
            uint32_t result = periodic_jtag_execute(executor, masks, masks + length, destination, 0U, 1U, previous);
            if (result != length) {
                return complete + result;
            }
            offset += length;
            complete += length;
            destination += (uint32_t)length * executor->width;
            previous = destination - executor->width;
        }
    }
    return complete;
}

/* UINT32_MAX means the clock profile or requested Idle exceeds this scanner.
 * Otherwise, the low 16 bits are completed pairs. Bit 16 is a failed
 * transport guard, bit 17 marks the second scan, and bits 18:19 carry ACK. */
PROBER_DEBUG_RAMFUNC __attribute__((optimize("Os")))
uint32_t probex_wire_jtag_periodic_batch(const debug_transport_dmi_stream_t *stream,
    const debug_dmi_sample_region_t *regions, uint8_t region_count, uint16_t words, uint8_t width,
    uint8_t *records, uint32_t stride, uint16_t count, uint32_t idle, uint32_t period_cycles, bool *late)
{
    (void)late;
    if (period_cycles != 0U)
        return UINT32_MAX;
    if (region_count == 1U && width == 4U && words > 1U) {
        const uint32_t result = debug_dmi_sample_contiguous(stream, regions[0].address, words, records,
                                                           stride, count, idle, NULL);
        if (result != UINT32_MAX)
            return result;
    }
    periodic_jtag_shift_fn shift = NULL;
    switch (g_fgpio_lite_jtag_ticks) {
#define FGPIO_PERIODIC_JTAG_SELECT(half, late) case half: shift = fgpio_jtag_periodic_##half; break;
        LITE_PERIODIC_JTAG_PROFILES(FGPIO_PERIODIC_JTAG_SELECT)
#undef FGPIO_PERIODIC_JTAG_SELECT
    case 15U: case 18U: case 20U: case 23U: /* Existing 8–12 MHz shifters. */
    case 30U: case 36U: case 45U: case 60U: case 90U: case 180U: /* Deadline-based 1–6 MHz. */
        break;
    default:
        return UINT32_MAX;
    }
    if (idle > LITE_DMI_MAX_INLINE_IDLE) {
        return UINT32_MAX;
    }
    const unsigned clocks = LITE_DMI_SCAN_CLOCKS + idle;
    static lite_jtag_dmi_masks_t cached_masks[PERIODIC_JTAG_MASK_COUNT];
    lite_jtag_dmi_masks_t data_masks;
    fgpio_lite_jtag_build_masks(&data_masks, 1U, 0x3cU << 2U);
    const periodic_jtag_executor_t executor = {
        .stream = stream,
        .shift = shift,
        .read_masks = data_masks.bytes,
        .clocks = clocks,
        .width = width,
        .reset_guard = probex_usb_bind_reset_guard(),
    };
    if (words > PERIODIC_JTAG_MASK_COUNT) {
        return periodic_jtag_execute_large(&executor, cached_masks, regions, records, stride, count, words);
    }
    lite_jtag_dmi_masks_t *next = cached_masks;
    for (uint8_t r = 0U; r < region_count; ++r) {
        uint32_t address = regions[r].address;
        for (uint16_t i = 0U; i < regions[r].words; ++i, address += width) {
            fgpio_lite_jtag_build_masks(next++, 2U | (address << 2U), (0x39U << 2U) | (address >> 30U));
        }
    }
    return periodic_jtag_execute(&executor, cached_masks, next, records, stride, count, NULL);
}

#define LITE_JTAG_BATCH_WORDS 32U
#define LITE_SBA_REQUEST_HIGH (0x3cU << 2U)

_Static_assert(PROBER_JTAG_TDO_PIN == 4U, "SBA capture packing requires TDO on PA04");
/* Only SBDATA0 uses these fixed TAP entry and exit sequences. */
static __attribute__((section(".data.jtag_sba"))) uint8_t s_sba_read_prefix[] = {
    FGPIO_DEBUG_DATA, FGPIO_DEBUG_DATA, 0U, FGPIO_JTAG_TDI, FGPIO_JTAG_TDI, 0U
};
static __attribute__((section(".data.jtag_sba"))) uint8_t s_sba_write_prefix[][6] = {
    { FGPIO_DEBUG_DATA, FGPIO_DEBUG_DATA, 0U, 0U, FGPIO_JTAG_TDI, FGPIO_JTAG_TDI },
    { FGPIO_DEBUG_DATA, FGPIO_DEBUG_DATA, 0U, 0U, FGPIO_JTAG_TDI, 0U }
};
static __attribute__((section(".data.jtag_sba"))) uint8_t s_sba_suffix[LITE_DMI_SCAN_CLOCKS + LITE_DMI_MAX_INLINE_IDLE - 38U] = {
    [39U - 38U] = FGPIO_JTAG_TDI,
    [43U - 38U] = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA,
    [45U - 38U] = FGPIO_DEBUG_DATA,
};

typedef struct {
    uint32_t tx;
    const uint8_t *prefix;
} lite_sba_frame_t;

_Static_assert(sizeof(lite_sba_frame_t) == 8U, "SBA assembly frame layout");

#define FGPIO_LITE_SBA_FRAMES(mhz, half, odd) \
    uint64_t fgpio_lite_sba_frames_##half(const lite_sba_frame_t *input, uint32_t *output, \
                                          unsigned suffix, unsigned frames, bool write, const uint8_t *tail);
LITE_DEBUG_FAST_CLOCKS(FGPIO_LITE_SBA_FRAMES)
#undef FGPIO_LITE_SBA_FRAMES

PROBER_DEBUG_RAMFUNC
uint32_t probex_wire_jtag_dmi_status_word(const uint8_t *data, uint32_t high, uint32_t idle)
{
    const uint32_t value = probex_load_le32(data);
    return probex_wire_jtag_dmi_status(2U | (value << 2U), high | (value >> 30U), idle);
}

PROBER_DEBUG_RAMFUNC PROBER_FUNCTION_OPTIMIZE_O3
uint64_t probex_wire_jtag_sba_burst(const uint8_t *write_data, uint8_t *read_data, size_t count, uint32_t high, uint32_t idle,
                                  const debug_transport_dmi_stream_t *stream,
                                  const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
    const bool write = write_data != NULL;
    uint64_t (*clock_frames)(const lite_sba_frame_t *, uint32_t *, unsigned, unsigned, bool, const uint8_t *) = NULL;
    if (high == LITE_SBA_REQUEST_HIGH && idle >= 2U && idle <= LITE_DMI_MAX_INLINE_IDLE) {
        switch (g_fgpio_lite_jtag_ticks) {
#define FGPIO_LITE_SBA_SELECT(mhz, half, odd) case half: clock_frames = fgpio_lite_sba_frames_##half; break;
        LITE_DEBUG_FAST_CLOCKS(FGPIO_LITE_SBA_SELECT)
#undef FGPIO_LITE_SBA_SELECT
        default:
            break;
        }
    }
    const unsigned clocks = LITE_DMI_SCAN_CLOCKS + idle;
    /* Budget frame TCK cycles and the DMI status and loop instructions. */
    const unsigned irq_budget = fgpio_slice_cycles(PROBER_BOARD_CPU_CLOCK_HZ);
    const unsigned limit = clock_frames ?
        MIN(LITE_JTAG_BATCH_WORDS, irq_budget / (2U * g_fgpio_lite_jtag_ticks * clocks + 40U)) : 1U;
    const bool aligned = ((uintptr_t)(write ? write_data : read_data) & (sizeof(uint32_t) - 1U)) == 0U;
    size_t completed = 0U;
    while (completed < count) {
        if (!debug_transport_dmi_stream_bound_guard_fast_inline(stream) ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch))
            return (4ULL << 32U) | completed;

        if (clock_frames == NULL) {
            const uint64_t response = write ? probex_wire_jtag_dmi_status_word(write_data + 4U * completed, high, idle) :
                probex_wire_jtag_dmi_data(1U, high, idle);
            if (response == 0U || (response & 3U) != 0U)
                return ((response == 0U ? 4ULL : (response & 3U)) << 32U) | completed;
            if (!write)
                probex_store_le32(read_data + 4U * completed, (uint32_t)(response >> 2U));
            ++completed;
            continue;
        }

        /* A batch bounds the interval with IRQs masked. USB reset and the
         * debug transport generation are checked again before clocking. */
        const unsigned batch = MIN(count - completed, limit);
        lite_sba_frame_t input[LITE_JTAG_BATCH_WORDS + 1U];
        uint32_t output[LITE_JTAG_BATCH_WORDS];
        uint8_t *dest = write ? NULL : read_data + 4U * completed;
        if (write) {
            for (unsigned i = 0; i < batch; ++i) {
                const uint8_t *source = write_data + 4U * (completed + i);
                uint32_t word;
                if (aligned)
                    __builtin_memcpy(&word, __builtin_assume_aligned(source, sizeof(word)), sizeof(word));
                else
                    word = probex_load_le32(source);
                /* The prefix sends bit 0. Rotate the remaining transitions
                 * into PA05, including the last transition back to zero. */
                const uint32_t changes = ((word ^ (word << 1U)) >> 1U) | (word & 0x80000000U);
                input[i] = (lite_sba_frame_t){
                    .tx = (changes << 5U) | (changes >> 27U),
                    .prefix = s_sba_write_prefix[word & 1U],
                };
            }
            /* The final idle pair may prefetch one past the last frame. */
            input[batch] = input[0];
        } else {
            input[0] = (lite_sba_frame_t){ .tx = 0U, .prefix = s_sba_read_prefix };
        }

        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != fgpio_debug_idle || probex_usb_protocol_reset_pending() ||
            !debug_transport_dmi_stream_bound_guard_fast_inline(stream) ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch)) {
            fgpio_irq_restore(irq);
            return (4ULL << 32U) | completed;
        }
        FGPIO_DEBUG_DO.CLEAR = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        const uint64_t result = clock_frames(input, !write && aligned ? (uint32_t *)dest : output,
                                             clocks - 38U, batch, write, s_sba_suffix);
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_irq_restore(irq);

        const unsigned passed = batch - (uint32_t)result;
        const uint32_t status = (uint32_t)(result >> 32U);
        if (!write && !aligned) {
            for (unsigned i = 0; i < passed; ++i)
                probex_store_le32(dest + 4U * i, output[i]);
        }
        completed += passed;
        if (status)
            return ((uint64_t)status << 32U) | completed;
    }
    return completed;
}

/* Four identical 46+12-clock SBDATA0 scans, packed across byte
 * boundaries. The first submits a request. The next three use the
 * existing late-sampling raw shifter for the protected responses. */
static __attribute__((section(".data.jtag_sba"))) uint8_t s_rtt_read_frames[58] = {
    0x57U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x40U, 0x95U, 0x57U,
    0x55U, 0x55U, 0x75U, 0x05U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x54U, 0x79U, 0x55U, 0x55U, 0x55U, 0x57U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x40U, 0x95U, 0x57U, 0x55U, 0x55U, 0x75U, 0x05U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x54U, 0x79U, 0x55U, 0x55U, 0x55U,
};

static __attribute__((section(".data.jtag_sba"))) lite_sba_frame_t s_rtt_burst_request = {
    .tx = 0U,
    .prefix = s_sba_read_prefix,
};

/* Keep the pre-scan setup in XIP to leave room for the RTT guard in ILM. */
static __attribute__((noinline)) bool fgpio_lite_jtag_rtt_capture(
    const debug_transport_dmi_stream_t *stream, uint32_t *capture)
{
    return debug_transport_dmi_stream_bound_guard_fast_inline(stream) &&
        probex_wire_jtag_execute(s_rtt_read_frames, (uint8_t *)capture, 232U, 30000000U);
}

/* The protected frames and the burst use their existing sampling kernels.
 * Inspect every ACK before starting the burst. Unpack the prefix payload
 * after the burst, keeping stores out of the wire handoff. */
PROBER_DEBUG_RAMFUNC PROBER_FUNCTION_OPTIMIZE_O3
uint32_t probex_wire_jtag_rtt_read(const debug_transport_dmi_stream_t *stream,
                                uint8_t *data, size_t count)
{
    if (stream == NULL || data == NULL || count < 3U) {
        return 4U;
    }

    uint32_t capture[8];
    uint32_t unaligned[32];
    const bool aligned = ((uintptr_t)data & 3U) == 0U;
    const size_t remaining = count - 3U;
    /* The unchanged 30 MHz/12 Idle burst allows 32 frames per IRQ window. */
    const unsigned batch = MIN(remaining, LITE_JTAG_BATCH_WORDS);
    uint32_t *const output = aligned ? (uint32_t *)(data + 12U) : unaligned;

    if (!fgpio_lite_jtag_rtt_capture(stream, capture)) {
        jtag_tap_invalidate();
        return 4U;
    }

    /* Response starts at raw TCK offsets 61, 119 and 177. */
    const uint32_t ack0 = (capture[1] >> 29U) & 3U;
    const uint32_t ack1 = (capture[3] >> 23U) & 3U;
    const uint32_t ack2 = (capture[5] >> 17U) & 3U;
    if ((ack0 | ack1 | ack2) != 0U) {
        return ack0 != 0U ? ack0 : (ack1 != 0U ? ack1 : ack2);
    }

    if (batch != 0U) {
        const uint32_t irq = fgpio_irq_mask();
        if (g_fgpio_debug_owner != fgpio_debug_idle || probex_usb_protocol_reset_pending() ||
            !debug_transport_dmi_stream_bound_guard_fast_inline(stream)) {
            fgpio_irq_restore(irq);
            return 4U;
        }
        FGPIO_DEBUG_DO.CLEAR = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        const uint64_t result = fgpio_lite_sba_frames_6(&s_rtt_burst_request, output, 58U - 38U, batch, false, s_sba_suffix);
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_irq_restore(irq);
        if (result != 0U) {
            const uint32_t status = (uint32_t)(result >> 32U);
            return status != 0U ? status : 4U;
        }
        if (!aligned) {
            for (unsigned i = 0; i < batch; ++i) {
                probex_store_le32(data + 12U + i * 4U, unaligned[i]);
            }
        }
    }

    /* Skip each two-bit ACK. The 32 data bits cross one word boundary. */
    probex_store_le32(data, (capture[1] >> 31U) | (capture[2] << 1U));
    probex_store_le32(data + 4U, (capture[3] >> 25U) | (capture[4] << 7U));
    probex_store_le32(data + 8U, (capture[5] >> 19U) | (capture[6] << 13U));
    if (remaining > batch) {
        const size_t rest = remaining - batch;
        const uint64_t result = probex_wire_jtag_sba_burst(NULL, data + (3U + batch) * 4U, rest,
                                                        LITE_SBA_REQUEST_HIGH, 12U, stream, NULL, 0U);
        const uint32_t status = (uint32_t)(result >> 32U);
        if (status != 0U) {
            return status;
        }
        if ((uint32_t)result != rest) {
            return 4U;
        }
    }
    return 0U;
}
