/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

typedef enum {
    fgpio_rvswd_balanced_reply = 0,
    fgpio_rvswd_narrow_reply,
    fgpio_rvswd_narrow_reply_fast,
} fgpio_rvswd_reply_timing_t;

static fgpio_rvswd_reply_timing_t s_fgpio_rvswd_reply_timing;
static uint32_t s_fgpio_rvswd_header_extra_ticks;
static bool s_fgpio_rvswd_fixed_clock;
static uint32_t s_fgpio_rvswd_turnaround_ticks;
static uint32_t s_fgpio_rvswd_reply_release_ticks;
static uint32_t s_fgpio_rvswd_prefix_advance_ticks;
static uint32_t s_fgpio_rvswd_prefix_hold_ticks;
static uint32_t s_fgpio_rvswd_stop_ticks;

static void fgpio_rvswd_set_header_delay(uint32_t cpu_hz)
{
    const uint32_t header_low_ticks = 3U * (cpu_hz / 10000000U);
    s_fgpio_rvswd_header_extra_ticks = header_low_ticks > g_fgpio_debug_ticks
        ? header_low_ticks - g_fgpio_debug_ticks : 0U;
    s_fgpio_rvswd_turnaround_ticks = header_low_ticks;
    s_fgpio_rvswd_reply_release_ticks = cpu_hz / 8000000U;
}

void fgpio_rvswd_on_start(uint32_t hz, uint32_t cpu_hz)
{
    fgpio_rvswd_set_header_delay(cpu_hz);
    const bool hold_read_prefix = hz == 600000U || hz == 700000U;
    s_fgpio_rvswd_prefix_advance_ticks = g_fgpio_debug_ticks / 8U;
    if (hz == 500000U || hold_read_prefix)
        s_fgpio_rvswd_prefix_advance_ticks += cpu_hz / 32000000U;
    s_fgpio_rvswd_prefix_hold_ticks = hold_read_prefix &&
        s_fgpio_rvswd_reply_timing == fgpio_rvswd_balanced_reply ? cpu_hz / 4000000U : 0U;
    s_fgpio_rvswd_stop_ticks = hz < 1000000U &&
        s_fgpio_rvswd_reply_timing == fgpio_rvswd_balanced_reply ? cpu_hz / 1000000U : 0U;
}

#define FGPIO_RVSWD_LITE_TX(mhz, half, odd) FGPIO_TX_KERNEL(rvswd, PROBEX_WCH_RATE_OVERLAY(wch_rvswd, half), 0, half, odd)
WCH_RVSWD_LITE_FAST_CLOCKS(FGPIO_RVSWD_LITE_TX)
#undef FGPIO_RVSWD_LITE_TX

/* The short write body is two host clocks, 32 MSB-first data bits, and
 * parity. Expand one transition in the low phase and shift in the high
 * phase, using the same clock slots as the byte-mask TX kernel. */
#define FGPIO_RVSWD_TX_EDGE(load, prepare, mask, advance, branch) \
    load "sw %[clock], 0(%[fall])\n" prepare \
    "sw " mask ", 0(%[toggle])\n" \
    ".rept %c[low]\n nop\n .endr\n" \
    "sw %[clock], 0(%[rise])\n" advance \
    ".rept %c[high]\n nop\n .endr\n" branch
#define FGPIO_RVSWD_TX_FIXED(mask) \
    FGPIO_RVSWD_TX_EDGE("nop\n", "nop\n", mask, "nop\n nop\n", "nop\n")
#define FGPIO_RVSWD_PAYLOAD_TX(mhz, half, odd) \
    static PROBEX_WCH_RATE_OVERLAY(wch_rvswd, half) void fgpio_rvswd_payload_tx_##half(uint32_t changes, uint32_t parity, uint32_t final_fall) \
    { \
        unsigned count = 32U; \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 4\n" \
            FGPIO_RVSWD_TX_FIXED("zero") \
            FGPIO_RVSWD_TX_FIXED("%[data]") \
            "1:\n" \
            FGPIO_RVSWD_TX_EDGE("srli t0, %[changes], 31\n", "slli t0, t0, %c[data_pin]\n", "t0", \
                              "slli %[changes], %[changes], 1\n addi %[count], %[count], -1\n", "bnez %[count], 1b\n") \
            FGPIO_RVSWD_TX_FIXED("%[parity]") \
            "sw %[final], 0(%[fall])\n.option pop\n" \
            : [changes] "+&r"(changes), [count] "+&r"(count) \
            : [clock] "r"(FGPIO_DEBUG_CLOCK), [data] "r"(FGPIO_DEBUG_DATA), [parity] "r"(parity), [final] "r"(final_fall), \
              [data_pin] "i"(PROBER_JTAG_TMS_PIN), [toggle] "r"(&FGPIO_DEBUG_DO.TOGGLE), \
              [rise] "r"(&FGPIO_CLOCK_DO.SET), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR), \
              [low] "i"(half - (half == 10 || half == 15 ? 3 : 2)), \
              [high] "i"(half - (half == 10 || half == 15 ? 5 : 6) - (odd)) \
            : "t0", "memory"); \
    }
WCH_RVSWD_LITE_FAST_CLOCKS(FGPIO_RVSWD_PAYLOAD_TX)
#undef FGPIO_RVSWD_PAYLOAD_TX
#undef FGPIO_RVSWD_TX_FIXED
#undef FGPIO_RVSWD_TX_EDGE


/* RVSWD sends its payload MSB first. Use the two low-phase slots that
 * stored and advanced the previous GPIO sample to insert it in a word.
 * A 33-clock read leaves the 32-bit payload and parity in separate words. */
#define FGPIO_RVSWD_RX_KERNEL(half, low_ticks, sample_ticks, high_ticks) \
    static PROBEX_WCH_RATE_OVERLAY(wch_rvswd, half) void fgpio_rvswd_rx_##half( \
        uint32_t samples[2], unsigned count, uint32_t release) \
    { \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 4\n" \
            "li t0, 0\n li t1, 0\n" \
            "1: sw %[clock], 0(%[fall])\n" \
            "bexti t0, t0, %c[data_pin]\n" \
            "sh1add t1, t1, t0\n" \
            "addi %[count], %[count], -1\n" \
            ".rept %c[low]\n nop\n .endr\n" \
            "sw %[release], 0(%[oe])\n" \
            "sw %[clock], 0(%[rise])\n" \
            ".rept %c[sample]\n nop\n .endr\n" \
            "lw t0, 0(%[pin])\n" \
            ".rept %c[high]\n nop\n .endr\n" \
            "bnez %[count], 1b\n" \
            "sw %[clock], 0(%[fall])\n" \
            "bexti t0, t0, %c[data_pin]\n" \
            "sw t1, 0(%[samples])\n sw t0, 4(%[samples])\n.option pop\n" \
            : [count] "+&r"(count) \
            : [samples] "r"(samples), [clock] "r"(FGPIO_DEBUG_CLOCK), \
              [pin] "r"(&FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE), \
              [rise] "r"(&FGPIO_CLOCK_DO.SET), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR), \
              [release] "r"(release), [oe] "r"(&FGPIO_DEBUG_OE.CLEAR), \
              [data_pin] "i"(PROBER_JTAG_TMS_PIN), [low] "i"(low_ticks), \
              [sample] "i"(sample_ticks), [high] "i"(high_ticks) \
            : "t0", "t1", "memory"); \
    }


#define FGPIO_RVSWD_LITE_SAMPLE(half) ((half) <= 12 ? (half) - 4 : ((half) + 1) / 2 + 1)
#define FGPIO_RVSWD_LITE_RX(mhz, half, odd) \
    FGPIO_RVSWD_RX_KERNEL(half, (half) - 4 - (odd), FGPIO_RVSWD_LITE_SAMPLE(half), \
                         (half) - 4 - FGPIO_RVSWD_LITE_SAMPLE(half))
WCH_RVSWD_LITE_FAST_CLOCKS(FGPIO_RVSWD_LITE_RX)
#undef FGPIO_RVSWD_LITE_RX
#undef FGPIO_RVSWD_LITE_SAMPLE
#undef FGPIO_RVSWD_RX_KERNEL
/* Emit one instruction in each slot to preserve the ILM loop layout. */
__asm__(
    ".macro probex_rvswd_read_slot sample, pin, fallback=nop\n"
    ".if \\sample\n"
    "lw t0, 0(\\pin)\n"
    ".else\n"
    "\\fallback\n"
    ".endif\n"
    ".endm\n");

/* Pack during the extended high phase after a three-cycle low pulse. */
#define FGPIO_RVSWD_NARROW_HIGH_NOPS(half, odd) (2 * (half) - (odd) - 9)
#define FGPIO_RVSWD_NARROW_SAMPLE_NOPS(half, odd) (FGPIO_RVSWD_NARROW_HIGH_NOPS(half, odd) < 8 ? FGPIO_RVSWD_NARROW_HIGH_NOPS(half, odd) : 8)
/* At 18 MHz the first falling edge samples the prefix. The shift
 * accumulator drops that bit after collecting the 32 data bits, then
 * the high phase supplies parity before the status clocks. */
#define FGPIO_RVSWD_LITE_NARROW_RX(mhz, half, odd) \
    static PROBEX_WCH_RATE_OVERLAY(wch_rvswd, half) void fgpio_rvswd_narrow_rx_##half( \
        uint32_t samples[2], unsigned count, uint32_t final_fall) \
    { \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 4\n" \
            "li t0, 0\n li t1, 0\n" \
            "1: sw %[clock], 0(%[fall])\n probex_rvswd_read_slot %c[next_fall], %[pin]\n nop\n sw %[clock], 0(%[rise])\n" \
            "bexti t0, t0, %c[data_pin]\n sh1add t1, t1, t0\n addi %[count], %[count], -1\n" \
            ".rept %c[sample]\n nop\n .endr\n probex_rvswd_read_slot (1 - %c[next_fall]), %[pin]\n" \
            ".rept %c[hold]\n nop\n .endr\n bnez %[count], 1b\n" \
            "probex_rvswd_read_slot %c[next_fall], %[pin], \"sw %[final], 0(%[fall])\"\n bexti t0, t0, %c[data_pin]\n" \
            "sw t1, 0(%[samples])\n sw t0, 4(%[samples])\n.option pop\n" \
            : [count] "+&r"(count) \
            : [samples] "r"(samples), [clock] "r"(FGPIO_DEBUG_CLOCK), [final] "r"(final_fall), \
              [pin] "r"(&FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE), \
              [rise] "r"(&FGPIO_CLOCK_DO.SET), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR), \
              [data_pin] "i"(PROBER_JTAG_TMS_PIN), [sample] "i"(FGPIO_RVSWD_NARROW_SAMPLE_NOPS(half, odd)), \
              [hold] "i"(FGPIO_RVSWD_NARROW_HIGH_NOPS(half, odd) - FGPIO_RVSWD_NARROW_SAMPLE_NOPS(half, odd)), \
              [next_fall] "i"((half) == 10) \
            : "t0", "t1", "memory"); \
    }
WCH_RVSWD_LITE_FAST_CLOCKS(FGPIO_RVSWD_LITE_NARROW_RX)
#ifdef PROBEX_HSLINK_WCH
/* Short-frame ACK still uses this 6 MHz sampling kernel internally. */
FGPIO_RVSWD_LITE_NARROW_RX(6, 30, 0)
#endif
#undef FGPIO_RVSWD_LITE_NARROW_RX
#undef FGPIO_RVSWD_NARROW_SAMPLE_NOPS
#undef FGPIO_RVSWD_NARROW_HIGH_NOPS

/* Clock the next falling edge, sample the previous bit, then raise
 * SWCLK. Sample the final parity bit separately in the high phase. */
#define FGPIO_RVSWD_NARROW_NEXT_FALL(half, first_nops, hold_nops) \
static PROBEX_WCH_RATE_OVERLAY(wch_rvswd, half) void fgpio_rvswd_narrow_rx_next_fall_##half( \
    uint32_t samples[2], unsigned count, uint32_t final_fall) \
{ \
    __asm__ volatile ( \
        ".option push\n.option norvc\n.balign 4\n" \
        "li t1, 0\n addi %[count], %[count], -1\n" \
        "sw %[clock], 0(%[fall])\n nop\n nop\n sw %[clock], 0(%[rise])\n" \
        ".rept %c[first]\n nop\n .endr\n" \
        "1: nop\n" \
        "sw %[clock], 0(%[fall])\n lw t0, 0(%[pin])\n nop\n sw %[clock], 0(%[rise])\n" \
        "bexti t0, t0, %c[data_pin]\n sh1add t1, t1, t0\n addi %[count], %[count], -1\n" \
        ".rept %c[hold]\n nop\n .endr\n bnez %[count], 1b\n" \
        "lw t0, 0(%[pin])\n sw %[final], 0(%[fall])\n bexti t0, t0, %c[data_pin]\n" \
        "sw t1, 0(%[samples])\n sw t0, 4(%[samples])\n.option pop\n" \
        : [count] "+&r"(count) \
        : [samples] "r"(samples), [clock] "r"(FGPIO_DEBUG_CLOCK), \
          [final] "r"(final_fall), [pin] "r"(&FGPIO_DEBUG_GPIO->DI[GPIO_DI_GPIOA].VALUE), \
          [rise] "r"(&FGPIO_CLOCK_DO.SET), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR), \
          [data_pin] "i"(PROBER_JTAG_TMS_PIN), [first] "i"(first_nops), [hold] "i"(hold_nops) \
        : "t0", "t1", "memory"); \
}
FGPIO_RVSWD_NARROW_NEXT_FALL(8, 10, 6)
FGPIO_RVSWD_NARROW_NEXT_FALL(9, 13, 9)
#undef FGPIO_RVSWD_NARROW_NEXT_FALL

static struct {
    void (*tx)(const uint8_t *, unsigned, uint32_t);
    void (*rx)(uint32_t *, unsigned, uint32_t);
    void (*payload_tx)(uint32_t, uint32_t, uint32_t);
    void (*narrow_rx)(uint32_t *, unsigned, uint32_t);
} s_fgpio_rvswd_clock;

static bool fgpio_rvswd_select_clock(void)
{
    switch (g_fgpio_debug_ticks) {
#define FGPIO_RVSWD_SELECT(mhz, half, odd) \
    case half: \
        s_fgpio_rvswd_clock.tx = fgpio_rvswd_tx_##half; \
        s_fgpio_rvswd_clock.rx = fgpio_rvswd_rx_##half; \
        s_fgpio_rvswd_clock.payload_tx = fgpio_rvswd_payload_tx_##half; \
        s_fgpio_rvswd_clock.narrow_rx = (half) == 8 ? fgpio_rvswd_narrow_rx_next_fall_8 : \
            (half) == 9 ? fgpio_rvswd_narrow_rx_next_fall_9 : fgpio_rvswd_narrow_rx_##half; \
        return true;
    WCH_RVSWD_LITE_FAST_CLOCKS(FGPIO_RVSWD_SELECT)
#undef FGPIO_RVSWD_SELECT
    default:
        return false;
    }
}

enum {
    FGPIO_RVSWD_HEADER_TURNAROUND = 9U,
    FGPIO_RVSWD_HOST_TURNAROUND = 12U,
    FGPIO_RVSWD_READ_TURNAROUND = 14U,
    FGPIO_RVSWD_WRITE_TURNAROUND = 47U,
    FGPIO_RVSWD_STATUS_END = 49U,
};

#ifdef PROBEX_HSLINK_WCH
bool probex_wch_rvswd_can_batch(void)
{
    return s_fgpio_rvswd_fixed_clock && g_fgpio_debug_ticks == 9U;
}

/* Let the translator settle, then end the hold early only when the released
 * wire has risen. A low sample retains the original weak-pull-up deadline. */
static inline ATTR_ALWAYS_INLINE void fgpio_rvswd_wait_release(uint32_t deadline, bool stream)
{
    if (stream) {
        /* Narrow replies need more settling time after switching DIR. */
        const uint32_t settle = s_fgpio_rvswd_reply_timing == fgpio_rvswd_balanced_reply ? 72U : 162U;
        fgpio_wait(probex_mcycle() + settle);
        while ((int32_t)(probex_mcycle() - deadline) < 0 && !fgpio_sample()) {
        }
    } else {
        fgpio_wait(deadline);
    }
}
#endif

PROBEX_WCH_SHARED_RAMFUNC
PROBER_FUNCTION_OPTIMIZE_O3
static void fgpio_rvswd_clock_short_frame(const uint8_t header[9], bool first, const uint32_t *write_payload,
                                         unsigned write_parity, wch_rvswd_capture_t *capture, bool stream)
{
#ifdef PROBEX_HSLINK_WCH
    /* Both reply profiles can batch. Narrow payload sampling stays independent. */
    const bool fast_stream = stream && probex_wch_rvswd_can_batch();
    const bool narrow = false;
#else
    (void)stream;
    const bool narrow = s_fgpio_rvswd_reply_timing != fgpio_rvswd_balanced_reply;
#endif
    const uint8_t read_prefix[2] = {0U, FGPIO_TX_DATA_BIT};
    uint32_t samples[2];
    /* Qualified hold and turnaround intervals in 360 MHz core cycles. */
#ifdef PROBEX_HSLINK_WCH
    /* With a weak target pull-up the released ACK can take over 1 us. */
    const uint32_t status_hold_ticks = 500U;
#else
    const uint32_t status_hold_ticks = 72U;
#endif
    const uint32_t turnaround_ticks = 108U;
    const uint32_t read_prefix_setup_ticks = 51U;
    const uint8_t stop_mask[3] = {0U, 0U, FGPIO_TX_DATA_BIT};
    /* Release low parity with SWCLK low to avoid a spurious STOP. */
    const uint32_t tx_to_rx_fall = FGPIO_DEBUG_CLOCK;
    fgpio_data(false);
    fgpio_rvswd_drive(true);
    fgpio_wait(probex_mcycle() + 4U * g_fgpio_debug_ticks);
    FGPIO_CLOCK_DO.CLEAR = FGPIO_DEBUG_CLOCK;
    fgpio_data(first);
    s_fgpio_rvswd_clock.tx(header, 9U, tx_to_rx_fall);
    fgpio_rvswd_drive(false);
#ifdef PROBEX_HSLINK_WCH
    fgpio_rvswd_wait_release(probex_mcycle() + status_hold_ticks, fast_stream);
#else
    fgpio_wait(probex_mcycle() + (narrow ? turnaround_ticks : s_fgpio_rvswd_header_extra_ticks));
#endif
    s_fgpio_rvswd_clock.rx(samples, 3U, 0U);
    fgpio_data(false);
    fgpio_rvswd_drive(true);
    if (write_payload) {
        const uint32_t value = *write_payload;
        const uint32_t changes = value ^ ((value >> 1U) | 0x80000000U);
        if (narrow)
            fgpio_wait(probex_mcycle() + turnaround_ticks);
        s_fgpio_rvswd_clock.payload_tx(changes, ((value & 1U) ^ write_parity) << PROBER_JTAG_TMS_PIN,
                                     narrow ? 0U : tx_to_rx_fall);
    } else if (narrow) {
        fgpio_wait(probex_mcycle() + turnaround_ticks);
        FGPIO_CLOCK_DO.SET = FGPIO_DEBUG_CLOCK;
        fgpio_wait(probex_mcycle() + g_fgpio_debug_ticks);
        FGPIO_CLOCK_DO.CLEAR = FGPIO_DEBUG_CLOCK;
        fgpio_data(true);
        fgpio_wait(probex_mcycle() + read_prefix_setup_ticks);
        FGPIO_CLOCK_DO.SET = FGPIO_DEBUG_CLOCK;
        fgpio_rvswd_drive(false);
        fgpio_wait(probex_mcycle() + g_fgpio_debug_ticks);
    } else {
#ifdef PROBEX_HSLINK_WCH
        s_fgpio_rvswd_clock.tx(read_prefix, 2U, 0U);
#else
        s_fgpio_rvswd_clock.tx(read_prefix, 2U, tx_to_rx_fall);
#endif
    }

    uint32_t payload = 0U;
    uint8_t parity = 0U;
    uint32_t status_deadline;
    if (!write_payload) {
        if (narrow)
            s_fgpio_rvswd_clock.narrow_rx(samples, 33U, 0U);
#ifdef PROBEX_HSLINK_WCH
        else {
            /* Release PA29 and switch DIR before the first reply clock. */
            fgpio_rvswd_drive(false);
            fgpio_wait(probex_mcycle() + HSLINK_SWDIO_SETTLE_CYCLES);
            if (s_fgpio_rvswd_reply_timing != fgpio_rvswd_balanced_reply && g_fgpio_debug_ticks == 9U) {
                s_fgpio_rvswd_clock.narrow_rx(samples, 33U, FGPIO_DEBUG_CLOCK);
            } else {
                s_fgpio_rvswd_clock.rx(samples, 33U, 0U);
            }
        }
#else
        else
            s_fgpio_rvswd_clock.rx(samples, 33U, FGPIO_DEBUG_DATA);
#endif
        status_deadline = probex_mcycle() + status_hold_ticks;
        payload = samples[0];
        parity = (uint8_t)samples[1];
    } else {
        fgpio_rvswd_drive(false);
        status_deadline = probex_mcycle() + status_hold_ticks;
    }
#ifdef PROBEX_HSLINK_WCH
    fgpio_rvswd_wait_release(status_deadline, fast_stream);
#else
    fgpio_wait(status_deadline);
#endif
    /* Clock the three status slots at 6 MHz to let SWIO reach its
     * released high level before the ACK samples. */
    if (narrow)
        fgpio_rvswd_narrow_rx_30(samples, 3U, FGPIO_DEBUG_CLOCK);
    else
        s_fgpio_rvswd_clock.rx(samples, 3U, 0U);

    fgpio_data(true);
    fgpio_rvswd_drive(true);
    s_fgpio_rvswd_clock.tx(stop_mask, 3U, 0U);
    fgpio_data(true);
    const uint32_t tail = ((uint32_t)parity << 3U) | (samples[0] << 1U) | samples[1];
    *capture = (wch_rvswd_capture_t){.payload = payload, .tail = (uint8_t)(tail << 4U)};
}

static inline __attribute__((always_inline)) void fgpio_rvswd_narrow_low(uint32_t edge)
{
    fgpio_wait(edge);
    /* Two NOPs at 360 MHz yield an 8–10 ns low pulse at the target pad. */
    __asm__ volatile ("sw %[clock], 0(%[fall])\n nop\n nop\n sw %[clock], 0(%[rise])"
                      :: [clock] "r"(FGPIO_DEBUG_CLOCK), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR),
                         [rise] "r"(&FGPIO_CLOCK_DO.SET) : "memory");
}

PROBEX_WCH_SHARED_RAMFUNC
PROBER_FUNCTION_OPTIMIZE_O3
static probex_status_t fgpio_rvswd_frame(const uint8_t *symbols, unsigned clocks, bool stop,
                                         const uint32_t *write_payload, wch_rvswd_capture_t *capture)
{
    if (!fgpio_wch_check_voltage())
        return PROBER_STATUS_SAFETY_INTERLOCK;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!fgpio_wch_active(fgpio_debug_rvswd)) {
        restore_global_irq(irq);
        return PROBER_STATUS_CANCELLED;
    }
    if (s_fgpio_rvswd_fixed_clock && symbols && clocks == WCH_RVSWD_SHORT_FRAME_SLOTS && stop) {
        uint8_t header[9] = {0U};
        unsigned previous = symbols[0] != 0U;
        for (unsigned i = 1U; i < 9U; ++i) {
            const unsigned bit = symbols[i] != 0U;
            header[i] = (previous ^ bit) * FGPIO_TX_DATA_BIT;
            previous = bit;
        }
        fgpio_rvswd_clock_short_frame(header, symbols[0] != 0U, write_payload, symbols[46], capture, false);
        restore_global_irq(irq);
        return probex_usb_protocol_reset_pending() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_OK;
    }
    const uint32_t half = g_fgpio_debug_ticks;
    const bool long_frame = clocks == WCH_RVSWD_FRAME_SLOTS;
    const unsigned tail_start = long_frame ? 81U : 46U;
    const unsigned slots = symbols ? clocks : clocks + !stop;
    const unsigned sample_delay = half / 3U;
    const bool short_frame = symbols && !long_frame;
    const uint32_t turnaround = short_frame ? s_fgpio_rvswd_turnaround_ticks : 0U;
    const uint32_t reply_release = short_frame ? s_fgpio_rvswd_reply_release_ticks : 0U;
    const uint32_t prefix_hold = s_fgpio_rvswd_prefix_hold_ticks;
    const unsigned reply_slot = write_payload ? FGPIO_RVSWD_WRITE_TURNAROUND : FGPIO_RVSWD_READ_TURNAROUND;
    uint32_t tx = write_payload ? *write_payload : 0U;
    uint32_t rx = 0U;
    uint8_t tail = 0U;
    bool drives = true;
    fgpio_data(symbols == NULL);
    fgpio_rvswd_drive(true);
    uint32_t edge = probex_mcycle() + 4U * half;
    for (unsigned bit = 0U; bit < slots + stop; ++bit) {
        const uint8_t symbol = bit == slots ? 0U : symbols ? symbols[bit] : WCH_RVSWD_HOST_HIGH;
        /* A short read can release the final prefix slot without
         * treating that slot as the first payload bit. */
        const bool last_read_prefix = short_frame && !write_payload && bit == FGPIO_RVSWD_READ_TURNAROUND - 1U;
        const bool drive_read_prefix = last_read_prefix && prefix_hold != 0U;
        const bool release_prefix = last_read_prefix && !drive_read_prefix && symbol == WCH_RVSWD_RELEASE;
        const bool drive = drive_read_prefix || symbol != WCH_RVSWD_RELEASE;
        if (release_prefix) {
            uint32_t advance = s_fgpio_rvswd_prefix_advance_ticks;
            if (s_fgpio_rvswd_reply_timing == fgpio_rvswd_narrow_reply_fast)
                advance = half - 8U;
            fgpio_wait(edge - advance);
            fgpio_rvswd_drive(false);
            drives = false;
        }
#ifdef PROBEX_HSLINK_WCH
        if (!drive && drives) {
            fgpio_wait(edge);
            fgpio_rvswd_drive(false);
            edge = probex_mcycle() + HSLINK_SWDIO_SETTLE_CYCLES;
            drives = false;
        }
#endif
        const bool narrow_payload = !write_payload &&
            bit > FGPIO_RVSWD_READ_TURNAROUND && bit <= tail_start;
        const bool narrow_status = bit >= FGPIO_RVSWD_WRITE_TURNAROUND && bit <= FGPIO_RVSWD_STATUS_END;
        /* Raise SWCLK before SWIO changes so a coupled transient cannot
         * clock another bit. The first reply slot still needs turnaround. */
        if (short_frame && !drives && (narrow_payload || narrow_status) &&
            s_fgpio_rvswd_reply_timing != fgpio_rvswd_balanced_reply) {
            fgpio_rvswd_narrow_low(edge);
            uint32_t sample_offset = half + sample_delay;
            if (s_fgpio_rvswd_reply_timing == fgpio_rvswd_narrow_reply_fast)
                sample_offset = 20U;
            fgpio_wait(edge + sample_offset);
            const unsigned sample = fgpio_sample();
            if (bit >= tail_start)
                tail = (tail << 1U) | sample;
            else
                rx = (rx << 1U) | sample;
            edge += 2U * half;
            continue;
        }
        uint32_t middle = fgpio_clock_begin(edge, half);
        if (short_frame) {
            if (bit == FGPIO_RVSWD_HEADER_TURNAROUND)
                middle += turnaround + s_fgpio_rvswd_header_extra_ticks;
            else if (bit == FGPIO_RVSWD_HOST_TURNAROUND || bit == reply_slot)
                middle += turnaround;
        }
        if (drive) {
            if (symbol == WCH_RVSWD_PAYLOAD_BIT) {
                fgpio_data(tx >> 31U);
                tx <<= 1U;
            } else {
                fgpio_data(symbol != 0U);
            }
            if (!drives)
                fgpio_rvswd_drive(true);
        } else if (drives) {
            if (bit == reply_slot && short_frame)
                fgpio_wait(edge + reply_release);
            fgpio_rvswd_drive(false);
        }
        drives = drive;
        fgpio_clock_high(middle + 2U);
        if (drive_read_prefix) {
            /* Present the final prefix bit with SWCLK low, then hand SWIO
             * over before the target starts driving on the next falling edge. */
            fgpio_wait(middle + prefix_hold);
            fgpio_rvswd_drive(false);
            drives = false;
        }
        if (!drive && !release_prefix) {
            fgpio_wait(middle + sample_delay);
            const unsigned sample = fgpio_sample();
            if (bit >= tail_start)
                tail = (tail << 1U) | sample;
            else
                rx = (rx << 1U) | sample;
        }
        edge = middle + half;
    }
    fgpio_wait(edge);
    fgpio_data(true);
    if (s_fgpio_rvswd_stop_ticks)
        fgpio_wait(probex_mcycle() + s_fgpio_rvswd_stop_ticks);
    if (capture)
        *capture = (wch_rvswd_capture_t){
            .payload = rx, .tail = tail << (long_frame ? 5U : 4U),
        };
    restore_global_irq(irq);
    return probex_usb_protocol_reset_pending() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_OK;
}

probex_status_t probex_wch_rvswd_start(uint32_t hz, bool narrow_reply)
{
    if (!wch_rvswd_clock_supported(hz))
        return PROBER_STATUS_UNAVAILABLE;
    const fgpio_rvswd_reply_timing_t previous_timing = s_fgpio_rvswd_reply_timing;
    s_fgpio_rvswd_reply_timing = fgpio_rvswd_balanced_reply;
    if (narrow_reply)
        s_fgpio_rvswd_reply_timing = hz >= 5000000U ? fgpio_rvswd_narrow_reply_fast : fgpio_rvswd_narrow_reply;
    const probex_status_t status = fgpio_debug_start(fgpio_debug_rvswd, hz);
    if (status == PROBER_STATUS_OK) {
#ifdef PROBEX_HSLINK_WCH
        s_fgpio_rvswd_fixed_clock = fgpio_rvswd_select_clock();
        if (!scan_overlay_select_rate(SCAN_OVERLAY_WCH_RVSWD,
                                      s_fgpio_rvswd_fixed_clock ? g_fgpio_debug_ticks : 0U)) {
            fgpio_debug_stop(fgpio_debug_rvswd);
            s_fgpio_rvswd_reply_timing = previous_timing;
            return PROBER_STATUS_BUSY;
        }
#else
        s_fgpio_rvswd_fixed_clock = fgpio_rvswd_select_clock() && (!narrow_reply || hz >= 8000000U);
#endif
    } else {
        s_fgpio_rvswd_reply_timing = previous_timing;
    }
    return status;
}

void probex_wch_rvswd_stop(void)
{
    fgpio_debug_stop(fgpio_debug_rvswd);
}

probex_status_t probex_wch_rvswd_run(const uint8_t *symbols, unsigned clocks, bool stop,
                                 const uint32_t *write_payload, wch_rvswd_capture_t *capture)
{
    if (!symbols || !capture || clocks != WCH_RVSWD_SHORT_FRAME_SLOTS || !stop)
        return PROBER_STATUS_INVALID_ARGUMENT;
    return fgpio_rvswd_frame(symbols, clocks, stop, write_payload, capture);
}

/* Header transitions for DATA0, DATA1 and ABSTRACTCS. The last bit is
 * header parity. All five headers start low. */
#define RVSWD_HEADER_TOGGLE(bits, shift) ((((bits) ^ ((bits) >> 1U)) >> (shift) & 1U) * FGPIO_TX_DATA_BIT)
#define RVSWD_HEADER(bits) {0U, RVSWD_HEADER_TOGGLE(bits, 7U), RVSWD_HEADER_TOGGLE(bits, 6U), \
    RVSWD_HEADER_TOGGLE(bits, 5U), RVSWD_HEADER_TOGGLE(bits, 4U), RVSWD_HEADER_TOGGLE(bits, 3U), \
    RVSWD_HEADER_TOGGLE(bits, 2U), RVSWD_HEADER_TOGGLE(bits, 1U), RVSWD_HEADER_TOGGLE(bits, 0U)}
static uint8_t s_rvswd_data1_headers[2][2][9] = {
    {RVSWD_HEADER(17U), RVSWD_HEADER(20U)},
    {RVSWD_HEADER(18U), RVSWD_HEADER(23U)},
};
static uint8_t s_rvswd_abstractcs_header[9] = RVSWD_HEADER(89U);
#undef RVSWD_HEADER
#undef RVSWD_HEADER_TOGGLE

PROBEX_WCH_SHARED_RAMFUNC
PROBER_FUNCTION_OPTIMIZE_O3
probex_status_t probex_wch_rvswd_data1_triple(uint32_t data[2], bool write, bool allow_pullup_ack,
                                             uint32_t *abstractcs)
{
    if (!s_fgpio_rvswd_fixed_clock)
        return PROBER_STATUS_UNAVAILABLE;
#ifdef PROBEX_HSLINK_WCH
    if (!abstractcs && !probex_wch_rvswd_can_batch())
        return PROBER_STATUS_INVALID_ARGUMENT;
#else
    if (!abstractcs)
        return PROBER_STATUS_INVALID_ARGUMENT;
#endif
    if (!fgpio_wch_check_voltage())
        return PROBER_STATUS_SAFETY_INTERLOCK;

    const uint32_t irq = fgpio_irq_mask();
    probex_status_t status = PROBER_STATUS_OK;
    const unsigned frames = abstractcs ? 3U : 2U;
    for (unsigned i = 0U; i < frames; ++i) {
        if (!fgpio_wch_active(fgpio_debug_rvswd)) {
            status = PROBER_STATUS_CANCELLED;
            break;
        }
        const bool data_write = i < 2U && write;
        const uint8_t *header = i < 2U ? s_rvswd_data1_headers[write][i] : s_rvswd_abstractcs_header;
        wch_rvswd_capture_t capture;
        fgpio_rvswd_clock_short_frame(header, false, data_write ? &data[i] : NULL,
                                     data_write ? __builtin_parity(data[i]) : 0U, &capture, true);
        status = wch_rvswd_short_status(&capture, data_write, allow_pullup_ack);
        if (status != PROBER_STATUS_OK)
            break;
        if (i == 2U)
            *abstractcs = capture.payload;
        else if (!write)
            data[i] = capture.payload;
    }
#ifdef PROBEX_HSLINK_WCH
    /* Reading DATA1 starts the next pair. Without the intervening status
     * frame, allow the hart to refill DATA0 before its next read. */
    if (!write && !abstractcs && status == PROBER_STATUS_OK)
        fgpio_wait(probex_mcycle() + 720U);
#endif
    fgpio_irq_restore(irq);
    return probex_usb_protocol_reset_pending() ? PROBER_STATUS_CANCELLED : status;
}
