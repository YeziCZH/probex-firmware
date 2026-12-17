/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "jtag_scan.h"

#include <stddef.h>

#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_interrupt.h"
#include "board_pins.h"
#include "jtag_clocks.h"
#include "jtag_paced.h"
#include "probex_memory.h"
#include "probex_usb.h"
#include "debug_transport.h"
#include "debug_transport_stream.h"
#include "riscv_sba.h"

_Static_assert(HPM_FGPIO_BASE == PROBEX_OB_FGPIO_BASE, "ProbeX OB FGPIO base");
_Static_assert(PROBER_JTAG_TCK_PORT == GPIO_DO_GPIOB && PROBER_JTAG_TCK_PIN == PROBEX_OB_TCK_PIN, "ProbeX OB TCK");
_Static_assert(PROBER_JTAG_TDI_PORT == GPIO_DO_GPIOB && PROBER_JTAG_TDI_PIN == PROBEX_OB_TDI_PIN, "ProbeX OB TDI");
_Static_assert(PROBER_JTAG_TDO_PORT == GPIO_DI_GPIOB && PROBER_JTAG_TDO_PIN == PROBEX_OB_TDO_PIN, "ProbeX OB TDO");
_Static_assert(PROBER_JTAG_TMS_PORT == GPIO_DO_GPIOA && PROBER_JTAG_TMS_PIN == PROBEX_OB_TMS_PIN, "ProbeX OB TMS");
_Static_assert(offsetof(GPIO_Type, DI[GPIO_DI_GPIOB].VALUE) == PROBEX_OB_GPIOB_DI &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].TOGGLE) == PROBEX_OB_GPIOA_TOGGLE &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOB].SET) == PROBEX_OB_GPIOB_SET &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOB].CLEAR) == PROBEX_OB_GPIOB_CLEAR &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOB].TOGGLE) == PROBEX_OB_GPIOB_TOGGLE,
               "ProbeX OB FGPIO register offsets");

_Static_assert((PROBEX_OB_JTAG_CLOCK_BITMAP & (1U << 30U)) != 0U,
               "ProbeX OB 30 MHz JTAG clock step is missing from the release bitmap");

#define TCK (1U << PROBEX_OB_TCK_PIN)
#define TDI (1U << PROBEX_OB_TDI_PIN)
#define TMS (1U << PROBEX_OB_TMS_PIN)
#define DO_A HPM_FGPIO->DO[GPIO_DO_GPIOA]
#define DO_B HPM_FGPIO->DO[GPIO_DO_GPIOB]

typedef uint32_t (*jtag_kernel_t)(const uint8_t *transitions, unsigned count);
typedef uint64_t (*jtag_dmi_kernel_t)(uint32_t low, uint32_t high, uint32_t tms_toggle, uint32_t idle);

extern uint64_t probex_ob_dmi_burst_25(uint32_t *words, size_t count, uint32_t address, bool write);

#define DECLARE_JTAG(mhz, low, high) \
    extern uint32_t probex_ob_jtag_##mhz(const uint8_t *, unsigned); \
    extern uint64_t probex_ob_dmi_##mhz(uint32_t, uint32_t, uint32_t, uint32_t);
PROBEX_OB_JTAG_FIXED_CLOCKS(DECLARE_JTAG)
#undef DECLARE_JTAG

typedef struct {
    uint32_t hz;
    jtag_kernel_t jtag;
    jtag_dmi_kernel_t dmi;
    unsigned slots;
} jtag_fixed_clock_t;

static const jtag_fixed_clock_t s_fixed_clocks[] = {
#define JTAG_CLOCK(mhz, low, high) \
    { (mhz) * 1000000U, probex_ob_jtag_##mhz, probex_ob_dmi_##mhz, PROBEX_OB_SCAN_SLOTS(mhz) },
    PROBEX_OB_JTAG_FIXED_CLOCKS(JTAG_CLOCK)
#undef JTAG_CLOCK
};
static const jtag_fixed_clock_t *s_jtag_clock;
static uint32_t s_jtag_half;
static volatile bool s_jtag_active;

static const jtag_fixed_clock_t *fixed_clock(uint32_t hz)
{
    for (unsigned i = 0U; i < ARRAY_SIZE(s_fixed_clocks); ++i) {
        if (s_fixed_clocks[i].hz == hz) {
            return &s_fixed_clocks[i];
        }
    }
    return NULL;
}

static bool jtag_fgpio_rate_supported(uint32_t hz)
{
    if (hz < 1000000U) {
#define MATCH_RATE(khz, bit) || hz == (khz) * 1000U
        return false PROBEX_OB_JTAG_SUB_MHZ_CLOCKS(MATCH_RATE);
#undef MATCH_RATE
    }
    return hz <= PROBEX_OB_FGPIO_JTAG_MAX_HZ && hz % 1000000U == 0U &&
           (PROBEX_OB_JTAG_CLOCK_BITMAP & (1U << (hz / 1000000U))) != 0U;
}

bool probex_ob_jtag_rate_supported(uint32_t hz)
{
    return jtag_fgpio_rate_supported(hz);
}

static inline ATTR_ALWAYS_INLINE void wait_until(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

static inline ATTR_ALWAYS_INLINE bool scan_active(void)
{
    return s_jtag_active && !probex_usb_protocol_reset_pending();
}

PROBER_DEBUG_RAMFUNC
bool probex_hpm_paced_jtag_active(void)
{
    return s_jtag_active;
}

PROBER_DEBUG_RAMFUNC
bool probex_hpm_paced_jtag_voltage_safe(void)
{
    return true;
}

static probex_status_t ob_paced_stream_start(const debug_transport_dmi_stream_t *stream, uint32_t idle,
                                            uint32_t address, uint32_t period_us, uint32_t total, uint16_t frame)
{
    const debug_transport_status_t transport = debug_transport_get_status();
    if (transport.type == DEBUG_TRANSPORT_CJTAG_GPIO)
        return jtag_paced_cjtag_stream_start(stream, transport.clock_hz, idle, address, period_us, total, frame);
    /* Reserve two microseconds per tick for ISR work outside the DMI frame. */
    if (s_jtag_clock == NULL || period_us < 5U || period_us > 250U ||
        (46U + idle) * UINT64_C(1000000) > (uint64_t)s_jtag_clock->hz * (period_us - 2U))
        return PROBER_STATUS_UNAVAILABLE;
    return jtag_paced_stream_start(stream, s_jtag_clock->dmi, idle, address, period_us, total, frame);
}

const probex_paced_stream_t probex_ob_paced_stream = {
    .slot_bytes = PROBEX_PACED_SLOT_BYTES,
    .start_word = ob_paced_stream_start,
    .start_set = jtag_paced_set_start,
    .stop = jtag_paced_stream_stop,
    .rt_source = {jtag_paced_poll, jtag_paced_runway_cycles},
#ifdef PROBEX_OB_FGPIO_PACED
    .timer_preempt = jtag_paced_is_preempting,
    .cdc_out_hold = jtag_paced_cdc_out_hold,
#endif
    .ready = jtag_paced_stream_ready,
    .take = jtag_paced_stream_take,
};

void probex_ob_scan_set_active(bool active)
{
    s_jtag_active = active;
}

bool probex_wire_jtag_prepare(uint32_t hz)
{
    if (!probex_ob_jtag_rate_supported(hz) || clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ) {
        return false;
    }
    s_jtag_clock = fixed_clock(hz);
    s_jtag_half = probex_board_jtag_half_period_cycles(hz);
    return true;
}


static PROBER_DEBUG_RAMFUNC uint32_t jtag_scheduled(const uint8_t *transitions, unsigned count, uint32_t half)
{
    uint32_t edge = read_csr(CSR_MCYCLE);
    uint32_t samples = 0U;
    for (unsigned bit = 0U; bit < count; ++bit) {
        const uint32_t delta = transitions[bit];
        DO_B.TOGGLE = (delta << PROBEX_OB_TDI_PIN) & TDI;
        DO_A.TOGGLE = (delta << (PROBEX_OB_TMS_PIN - 1U)) & TMS;
        edge += half;
        wait_until(edge);
        DO_B.SET = TCK;
        wait_until(edge + half / 2U);
        samples |= gpio_read_pin(HPM_FGPIO, PROBER_JTAG_TDO_PORT, PROBEX_OB_TDO_PIN) << bit;
        edge += half;
        wait_until(edge);
        DO_B.CLEAR = TCK;
    }
    return samples;
}

static inline ATTR_ALWAYS_INLINE unsigned jtag_slice_limit(void)
{
    /* At slow rates give USB an interrupt opportunity roughly every 80 us. */
    return MIN(128U, MAX(8U, (14400U / s_jtag_half) & ~7U));
}

PROBER_DEBUG_RAMFUNC bool probex_wire_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, uint32_t hz)
{
    (void)hz;
    if (!s_jtag_half) {
        return false;
    }
    while (count != 0U) {
        const unsigned limit = MIN(count, jtag_slice_limit());
        uint8_t transitions[129];
        unsigned previous = 0U;
        for (unsigned bit = 0U; bit < limit; bit += 4U) {
            const unsigned symbols = cycles[bit / 4U];
            const unsigned changes = symbols ^ ((symbols << 2U) | previous);
            transitions[bit] = changes & 3U;
            transitions[bit + 1U] = (changes >> 2U) & 3U;
            transitions[bit + 2U] = (changes >> 4U) & 3U;
            transitions[bit + 3U] = (changes >> 6U) & 3U;
            previous = symbols >> 6U;
        }
        transitions[limit] = 0U;

        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!scan_active()) {
            restore_global_irq(irq);
            return false;
        }
        transitions[0] ^= ((DO_B.VALUE >> PROBEX_OB_TDI_PIN) & 1U) |
            ((DO_A.VALUE >> (PROBEX_OB_TMS_PIN - 1U)) & 2U);
        const jtag_fixed_clock_t *clock = s_jtag_clock;
        const unsigned slots = clock ? clock->slots : 16U;
        for (unsigned offset = 0U; offset < limit; offset += slots) {
            const unsigned chunk = MIN(limit - offset, slots);
            const uint32_t samples = clock
                ? clock->jtag(transitions + offset, chunk) >> (32U - chunk)
                : jtag_scheduled(transitions + offset, chunk, s_jtag_half);
            uint8_t *destination = tdo + offset / 8U;
            if (chunk == 32U) {
                probex_store_le32(destination, samples);
            } else {
                for (unsigned byte = 0U; byte < (chunk + 7U) / 8U; ++byte) {
                    destination[byte] = (uint8_t)(samples >> (byte * 8U));
                }
            }
        }
        restore_global_irq(irq);
        count -= limit;
        cycles += (limit + 3U) / 4U;
        tdo += (limit + 7U) / 8U;
    }
    return true;
}

PROBER_DEBUG_RAMFUNC bool probex_ob_jtag_repeat(bool tms, bool tdi, size_t count)
{
    if (!s_jtag_half || !count) {
        return false;
    }
    while (count != 0U) {
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!scan_active()) {
            restore_global_irq(irq);
            return false;
        }
        if (tms) {
            DO_A.SET = TMS;
        } else {
            DO_A.CLEAR = TMS;
        }
        if (tdi) {
            DO_B.SET = TDI;
        } else {
            DO_B.CLEAR = TDI;
        }
        const unsigned limit = MIN(count, jtag_slice_limit());
        if (s_jtag_clock) {
            for (unsigned remaining = limit; remaining != 0U;) {
                const unsigned chunk = MIN(remaining, s_jtag_clock->slots);
                const uint8_t idle_transitions[32] = { 0 };
                (void)s_jtag_clock->jtag(idle_transitions, chunk);
                remaining -= chunk;
            }
        } else {
            uint32_t edge = read_csr(CSR_MCYCLE);
            for (unsigned i = 0U; i < limit; ++i) {
                edge += s_jtag_half;
                wait_until(edge);
                DO_B.SET = TCK;
                edge += s_jtag_half;
                wait_until(edge);
                DO_B.CLEAR = TCK;
            }
        }
        restore_global_irq(irq);
        count -= limit;
    }
    return true;
}

static inline ATTR_ALWAYS_INLINE uint32_t spread_tdi(uint32_t bits)
{
    bits = (bits | (bits << 8U)) & 0x00ff00ffU;
    bits = (bits | (bits << 4U)) & 0x0f0f0f0fU;
    bits = (bits | (bits << 2U)) & 0x33333333U;
    return (bits | (bits << 1U)) & 0x55555555U;
}

/* One 41-bit DMI frame in a single register-only kernel for 8-30 MHz. */
static PROBER_DEBUG_RAMFUNC bool jtag_dr_frame_fast(uint64_t request, uint32_t idle, uint64_t *response)
{
    const uint64_t tdi = request << 3U;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active()) {
        restore_global_irq(irq);
        return false;
    }
    const uint32_t current_tdi = (DO_B.VALUE >> PROBEX_OB_TDI_PIN) & 1U;
    const uint32_t tms_toggle = (DO_A.VALUE & TMS) != 0U ? 0U : TMS;
    const uint64_t transitions = tdi ^ ((tdi << 1U) | current_tdi);
    const uint64_t raw = s_jtag_clock->dmi((uint32_t)transitions, (uint32_t)(transitions >> 32U), tms_toggle, idle);
    restore_global_irq(irq);
    *response = raw & ((UINT64_C(1) << 41U) - 1U);
    return true;
}

static PROBER_DEBUG_RAMFUNC bool jtag_dr_frame(uint64_t request, unsigned width, uint32_t idle, uint64_t *response)
{
    if (width == 41U && idle <= 80U && s_jtag_clock != NULL) {
        return jtag_dr_frame_fast(request, idle, response);
    }
    const uint64_t tdi = request << 3U;
    const uint32_t inline_idle = MIN(idle, 18U);
    uint32_t packed[4] = {
        spread_tdi((uint16_t)tdi) | 2U,
        spread_tdi((uint16_t)(tdi >> 16U)),
        spread_tdi((uint16_t)(tdi >> 32U)),
        0U,
    };
    uint8_t *cycles = (uint8_t *)packed;
    uint8_t raw[8] = {0};
    const unsigned last = width + 2U;
    cycles[last / 4U] |= (uint8_t)(2U << (2U * (last % 4U)));
    cycles[(last + 1U) / 4U] |= (uint8_t)(2U << (2U * ((last + 1U) % 4U)));
    if (!probex_wire_jtag_execute(cycles, raw, width + 5U + inline_idle, 0U) ||
        (idle > inline_idle && !probex_ob_jtag_repeat(false, false, idle - inline_idle))) {
        return false;
    }
    const uint64_t sampled = (uint64_t)probex_load_le32(raw) |
        ((uint64_t)probex_load_le32(raw + 4U) << 32U);
    *response = (sampled >> 3U) & ((UINT64_C(1) << width) - 1U);
    return true;
}

PROBER_DEBUG_RAMFUNC bool probex_ob_jtag_dmi_full(const uint8_t request[6], uint8_t response[6], uint32_t idle)
{
    const uint64_t wire = (uint64_t)probex_load_le32(request) |
        ((uint64_t)request[4] << 32U) | ((uint64_t)(request[5] & 1U) << 40U);
    uint64_t captured;
    if (!jtag_dr_frame(wire, 41U, idle, &captured)) {
        return false;
    }
    probex_store_le32(response, (uint32_t)captured);
    response[4] = (uint8_t)(captured >> 32U);
    response[5] = (uint8_t)(captured >> 40U);
    return true;
}

static PROBER_DEBUG_RAMFUNC uint64_t jtag_dmi_data(uint32_t low, uint32_t high, uint32_t idle)
{
    uint64_t response;
    const uint64_t request = ((uint64_t)(high & 0x1ffU) << 32U) | low;
    if (!jtag_dr_frame(request, 41U, idle, &response)) {
        return 0U;
    }
    return jtag_dmi_pack_data(response);
}

static PROBER_DEBUG_RAMFUNC uint32_t jtag_dmi_status(uint32_t low, uint32_t high, uint32_t idle)
{
    const uint64_t result = jtag_dmi_data(low, high, idle);
    return result ? (uint32_t)(result & 3U) | 4U : 0U;
}

static PROBER_DEBUG_RAMFUNC bool jtag_dmi_status_bytes(const uint8_t request[6], uint8_t *response, uint32_t idle)
{
    const uint32_t high = request[4] | ((uint32_t)(request[5] & 1U) << 8U);
    const uint32_t result = jtag_dmi_status(probex_load_le32(request), high, idle);
    if (!result) {
        return false;
    }
    *response = (uint8_t)(result & 3U);
    return true;
}

static uint32_t jtag_dmi_status_word(const uint8_t *data, uint32_t high, uint32_t idle)
{
    const uint32_t value = probex_load_le32(data);
    return jtag_dmi_status(2U | (value << 2U), high | (value >> 30U), idle);
}

static inline ATTR_ALWAYS_INLINE bool jtag_burst_active(const debug_transport_dmi_stream_t *stream,
    const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
    return scan_active() && debug_transport_dmi_stream_bound_guard_fast_inline(stream) &&
        (abort_generation == NULL || atomic_load_explicit(abort_generation, memory_order_acquire) == epoch);
}

static PROBER_DEBUG_RAMFUNC uint64_t jtag_dmi_burst(const uint8_t *write, uint8_t *read, size_t count,
    uint32_t high, uint32_t idle, const debug_transport_dmi_stream_t *stream,
    const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
    size_t done = 0U;
    const jtag_fixed_clock_t *clock = s_jtag_clock;
    if (clock == NULL || idle > 18U) {
        for (; done < count; ++done) {
            if (!jtag_burst_active(stream, abort_generation, epoch))
                return (4ULL << 32U) | done;
            const uint32_t value = write ? probex_load_le32(write + 4U * done) : 0U;
            const uint64_t result = jtag_dmi_data((value << 2U) | (write ? 2U : 1U),
                                                 high | (value >> 30U), idle);
            const uint32_t status = result == 0U ? 4U : (uint32_t)result & 3U;
            if (status != 0U)
                return ((uint64_t)status << 32U) | done;
            if (read)
                probex_store_le32(read + 4U * done, (uint32_t)(result >> 2U));
        }
        return done;
    }
    /* Bound the time on the wire with interrupts masked, including idle. */
    const unsigned max_frames = MIN(16U, (clock->hz / 1000000U) * 64U / (46U + idle));
    const uint32_t address = (high & 0x1ffU) << 3U;
    /* The fused waveform has 11 explicit idle slots per frame. Other DTM
     * requirements and BUSY backoff continue to use the variable-idle kernel. */
    const bool fused = clock->hz == 25000000U && idle == 11U && ((write == NULL) != (read == NULL));
    while (done < count) {
        const size_t end = done + MIN(count - done, max_frames);
        uint32_t words[16];
        if (fused) {
            const size_t bytes = (end - done) * sizeof(*words);
            if (write)
                probex_memcpy(words, write + done * 4U, bytes);
            else
                probex_memset(words, 0, bytes);
        }
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!jtag_burst_active(stream, abort_generation, epoch)) {
            restore_global_irq(irq);
            return (4ULL << 32U) | done;
        }
        /* The kernel ends in Idle with TDI and TMS low. */
        DO_B.CLEAR = TDI;
        DO_A.CLEAR = TMS;
        if (fused) {
            const uint64_t result = probex_ob_dmi_burst_25(words, end - done, address, write != NULL);
            restore_global_irq(irq);
            const unsigned passed = (uint32_t)result;
            if (read)
                probex_memcpy(read + done * 4U, words, passed * sizeof(*words));
            done += passed;
            if ((result >> 32U) != 0U)
                return (result & UINT64_C(0xffffffff00000000)) | done;
            continue;
        }
        for (; done < end; ++done) {
            const uint32_t value = write ? probex_load_le32(write + 4U * done) : 0U;
            const uint32_t low = (value << 5U) | (write ? 16U : 8U);
            const uint32_t upper = address | (value >> 27U);
            const uint64_t result = clock->dmi(low ^ (low << 1U),
                upper ^ ((upper << 1U) | (low >> 31U)), TMS, idle);
            const uint32_t status = (uint32_t)result & 3U;
            if (status != 0U) {
                restore_global_irq(irq);
                return ((uint64_t)status << 32U) | done;
            }
            if (read)
                probex_store_le32(read + 4U * done, (uint32_t)(result >> 2U));
        }
        restore_global_irq(irq);
    }
    return done;
}

static __attribute__((noinline)) uint32_t jtag_multiword_batch(const debug_transport_dmi_stream_t *stream,
    const debug_dmi_sample_region_t *regions, uint8_t region_count, uint16_t words, uint8_t width,
    uint8_t *records, uint32_t stride, uint16_t count, uint32_t idle);

/* Each SBDATA0 read triggers the next read at the fixed address. Leave
 * only the final DMI response pending for the caller to drain. */
static uint32_t jtag_fixed_word_batch(const debug_transport_dmi_stream_t *stream,
    const debug_dmi_sample_region_t *regions, uint8_t region_count, uint16_t words, uint8_t width,
    uint8_t *records, uint32_t stride, uint16_t count, uint32_t idle, uint32_t period_cycles, bool *late)
{
    const bool fixed_word = s_jtag_clock != NULL && s_jtag_clock->dmi != NULL && idle <= 18U &&
                            region_count == 1U && words == 1U && width == 4U && count >= 2U;
    if (period_cycles != 0U) {
        if (!fixed_word || s_jtag_clock->hz != 30000000U || period_cycles != PROBER_BOARD_CPU_CLOCK_HZ / 200000U ||
            late == NULL)
            return UINT32_MAX;
    } else if (!fixed_word) {
        return jtag_multiword_batch(stream, regions, region_count, words, width, records, stride, count, idle);
    }

    enum { SBCS = 0x38U, SBADDRESS0 = 0x39U, SBDATA0 = 0x3cU };
    const uint32_t access = 2U << SBCS_SBACCESS_SHIFT;
    const uint32_t initial = access | SBCS_SBREADONADDR;
    const uint32_t config = initial | SBCS_SBREADONDATA;
    const uint32_t mask = (7U << SBCS_SBACCESS_SHIFT) | SBCS_AUTONOMOUS_MASK |
                          SBCS_SBBUSY | SBCS_SBBUSYERROR | SBCS_SBERROR_MASK;
    uint64_t response;
    uint16_t point = 0U;
    uint8_t *data = records + 8U;

#define SCAN(op, reg, value) do { \
    const uint64_t request = ((uint64_t)(reg) << 34U) | ((uint64_t)(value) << 2U) | (op); \
    if (probex_usb_protocol_reset_pending() || !debug_transport_dmi_stream_bound_guard_fast_inline(stream)) \
        return (1U << 16U) | point; \
    if (!jtag_dr_frame_fast(request, idle, &response)) \
        return (1U << 16U) | point; \
    if ((response & 3U) != 0U) \
        return (1U << 17U) | ((uint32_t)(response & 3U) << 18U) | point; \
} while (0)

    SCAN(2U, SBCS, config);
    SCAN(1U, SBCS, 0U);
    SCAN(0U, 0U, 0U);
    const uint32_t configured = (uint32_t)(response >> 2U) & mask;
    if (configured != config)
        return configured == initial ? UINT32_MAX : 1U << 16U;

    if (period_cycles != 0U) {
        const uint32_t result = jtag_paced_capture(stream, s_jtag_clock->dmi, regions[0].address,
                                                   records, stride, count, idle, late);
        if (result != 0U)
            return result;
        /* The timer filled count - 2 records. Disarming SBA returns the
         * penultimate word, and the DTM caller collects the last one. */
        data += (count - 2U) * stride;
        point = count;
    } else {
        probex_store_le64(records, probex_pal_cycles_now());
        SCAN(2U, SBADDRESS0, regions[0].address);
        for (point = 1U; point < count; ++point) {
            records += stride;
            probex_store_le64(records, probex_pal_cycles_now());
            SCAN(1U, SBDATA0, 0U);
            if (point >= 2U) {
                probex_store_le32(data, (uint32_t)(response >> 2U));
                data += stride;
            }
        }
    }
    SCAN(2U, SBCS, access);
    probex_store_le32(data, (uint32_t)(response >> 2U));
    SCAN(1U, SBCS, 0U);
    SCAN(0U, 0U, 0U);
    if (((uint32_t)(response >> 2U) & mask) != access)
        return (1U << 16U) | point;
    SCAN(1U, SBDATA0, 0U);
#undef SCAN
    return count;
}

/* The shared sampler calls this only for the 25 MHz, 11-idle waveform.
 * Its response array is aligned and spans at most 16 frames. */
static uint64_t ob_sample_head(const debug_transport_dmi_stream_t *stream, uint32_t *responses,
                               uint16_t count, uint32_t idle)
{
    (void)idle;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active() || !debug_transport_dmi_stream_bound_guard_fast_inline(stream)) {
        restore_global_irq(irq);
        return 4ULL << 32U;
    }
    DO_B.CLEAR = TDI;
    DO_A.CLEAR = TMS;
    const uint64_t result = probex_ob_dmi_burst_25(responses, count, 0x3cU << 5U, false);
    restore_global_irq(irq);
    return result;
}

/* Batch read-on-address pairs with the calibrated DMI kernel. Each pair has
 * a bounded IRQ guard. The next address write returns the preceding value. */
static uint32_t jtag_address_batch(const debug_transport_dmi_stream_t *stream,
                                  const debug_dmi_sample_region_t *regions, uint8_t region_count,
                                  uint8_t width, uint8_t *records, uint32_t stride, uint16_t count,
                                  uint32_t idle)
{
    const dmi_kernel_t scan = s_jtag_clock->dmi;
    uint8_t *previous = NULL;
    uint32_t complete = 0U;
    for (uint16_t sample = 0U; sample < count; ++sample, records += stride) {
        probex_store_le64(records, probex_pal_cycles_now());
        uint8_t *data = records + 8U;
        for (uint8_t region = 0U; region < region_count; ++region) {
            uint32_t address = regions[region].address;
            for (uint16_t word = 0U; word < regions[region].words; ++word, address += width, data += width) {
                uint32_t irq;
                if (!jtag_sample_slice_begin(stream, &irq, false))
                    return (1U << 16U) | complete;
                const uint64_t response = jtag_sample_write(scan, 0x39U, address, idle);
                const uint32_t ack = (uint32_t)response & 3U;
                const uint32_t read_ack = ack == 0U ? (uint32_t)jtag_sample_read(scan, 0x3cU, idle) & 3U : 0U;
                restore_global_irq(irq);
                if (ack != 0U)
                    return (ack << 18U) | complete;
                if (read_ack != 0U)
                    return (1U << 17U) | (read_ack << 18U) | complete;
                if (previous != NULL)
                    debug_dmi_sample_store(previous, width, (uint32_t)(response >> 2U));
                previous = data;
                ++complete;
            }
        }
    }
    return complete;
}

static uint32_t jtag_multiword_batch(const debug_transport_dmi_stream_t *stream,
                                     const debug_dmi_sample_region_t *regions, uint8_t region_count,
                                     uint16_t words, uint8_t width, uint8_t *records, uint32_t stride,
                                     uint16_t count, uint32_t idle)
{
    if (region_count == 1U && width == 4U && words > 1U) {
        const bool fused = s_jtag_clock != NULL && s_jtag_clock->hz == 25000000U && idle == 11U;
        const uint32_t result = debug_dmi_sample_contiguous(stream, regions[0].address, words, records,
                                                           stride, count, idle, fused ? ob_sample_head : NULL);
        if (result != UINT32_MAX)
            return result;
    }
    if (s_jtag_clock == NULL || idle > 18U)
        return UINT32_MAX;
    return jtag_address_batch(stream, regions, region_count, width, records, stride, count, idle);
}

bool probex_ob_jtag_bind_dmi(jtag_dmi_stream_backend_t *backend)
{
    *backend = (jtag_dmi_stream_backend_t){
        .scan_data = probex_ob_jtag_dmi_full,
        .scan_status = jtag_dmi_status_bytes,
        .scan_data_packed = jtag_dmi_data,
        .scan_status_packed = jtag_dmi_status,
        .scan_status_packed_word = jtag_dmi_status_word,
        .burst = jtag_dmi_burst,
        .periodic_batch = jtag_fixed_word_batch,
    };
    return true;
}

void probex_wire_emergency_disable(void)
{
    s_jtag_active = false;
    s_jtag_half = 0U;
}
