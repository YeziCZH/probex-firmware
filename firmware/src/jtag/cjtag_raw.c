/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "cjtag_gpio.h"

#if PROBEX_ENABLE_CJTAG
#include "cjtag_internal.h"

#include "hpm_board_hw.h"
#include "hpm_csr_drv.h"
#include "hpm_interrupt.h"
#include "lite_debug_clocks.h"
#include "scan_overlay.h"
#include "probex_layout.h"
#include "probex_usb.h"

#if PROBER_CJTAG_SAME_PORT_PA06_PA07
_Static_assert(CJTAG_TCKC_MASK == 0x40U && CJTAG_TMSC_MASK == 0x80U,
               "The raw OScan1 schedule uses PA06/PA07");

/* The TDI, TMS and TDO slots use the same phase order as the SBA
 * scanner. Sample the previous TDO three slots after nTDI rises,
 * with the same FGPIO input synchronization delay. */
#define CJTAG_RAW_CLOCK(mhz, half, odd) \
    static PROBEX_SCAN_RATE_OVERLAY(cjtag, half) uint32_t cjtag_raw_clock_##half( \
        uint32_t tx, uint32_t upper, unsigned count, uint32_t base) \
    { \
        const unsigned shift = 32U - count; \
        uint32_t capture = 0U; \
        /* Even symbols are TDI, odd symbols are TMS. OScan1 drives nTDI. */ \
        tx ^= 0x55555555U; \
        upper ^= 0x55555555U; \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 8\n" \
            "andi t2, %[tx], 1\n" \
            "andi t3, %[tx], 2\n" \
            "slli t2, t2, 7\n" \
            "slli t3, t3, 6\n" \
            "or t2, t2, %[base]\n" \
            "or t3, t3, %[base]\n" \
            ".balign 8\n" \
            "1: sw t2, 0(%[out])\n" \
            "ori t4, t2, 64\n" \
            "ori t5, t3, 64\n" \
            "srli %[tx], %[tx], 2\n" \
            "slli t6, %[upper], 30\n" \
            ".rept %c[low] - 6\n nop\n .endr\n" \
            "sw %[drive], 0(%[oe])\n" \
            "sw t4, 0(%[out])\n" \
            "nop\n nop\n" \
            "lw t0, 0(%[in])\n" \
            "or %[tx], %[tx], t6\n" \
            "srli %[capture], %[capture], 1\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw t3, 0(%[out])\n" \
            "andi t2, %[tx], 1\n" \
            "slli t2, t2, 7\n" \
            "or t2, t2, %[base]\n" \
            "andi t3, %[tx], 2\n" \
            ".rept %c[low] - 5\n nop\n .endr\n" \
            "sw t5, 0(%[out])\n" \
            "sw %[drive], 4(%[oe])\n" \
            "slli t3, t3, 6\n" \
            "or t3, t3, %[base]\n" \
            "addi %[count], %[count], -1\n" \
            "nop\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw %[base], 0(%[out])\n" \
            "bexti t0, t0, 7\n" \
            "slli t0, t0, 31\n" \
            "or %[capture], %[capture], t0\n" \
            "nop\n nop\n" \
            ".rept %c[low] - 6\n nop\n .endr\n" \
            "sw %[clock_high], 0(%[out])\n" \
            "srli %[upper], %[upper], 2\n" \
            ".rept %c[high] - 3\n nop\n .endr\n" \
            "bnez %[count], 1b\n" \
            /* Drain the final response without another nTDI clock. */ \
            "sw %[base], 0(%[out])\n" \
            "nop\n nop\n nop\n" \
            "lw t0, 0(%[in])\n" \
            "bexti t0, t0, 7\n" \
            "slli t0, t0, 31\n" \
            "srli %[capture], %[capture], 1\n" \
            "or %[capture], %[capture], t0\n" \
            ".option pop\n" \
            : [tx] "+&r"(tx), [upper] "+&r"(upper), [count] "+&r"(count), [capture] "+&r"(capture) \
            : [base] "r"(base), [clock_high] "r"(base | CJTAG_TCKC_MASK), \
              [out] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE), \
              [oe] "r"(&PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [in] "r"(&PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE), \
              [drive] "r"(CJTAG_TMSC_MASK), [low] "i"(half), [high] "i"(half - odd) \
            : "t0", "t2", "t3", "t4", "t5", "t6", "memory"); \
        return capture >> shift; \
    }
#define CJTAG_RAW_CLOCKS(X) X(5, 36, 0) X(6, 30, 0) LITE_DEBUG_FAST_CLOCKS(X)
CJTAG_RAW_CLOCKS(CJTAG_RAW_CLOCK)
#undef CJTAG_RAW_CLOCK

static inline __attribute__((always_inline)) void cjtag_raw_wait(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

/* Through 4 MHz, sample in the target-owned TDO slot. At 4 MHz the
 * delayed reader can catch the probe's nTDI drive at a packet boundary. */
static PROBEX_SCAN_SHARED_RAMFUNC uint32_t cjtag_raw_deadline(uint32_t tx, uint32_t upper,
                                                          unsigned count, uint32_t base,
                                                          uint32_t half)
{
    volatile uint32_t *out = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE;
    volatile uint32_t *oe = &PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET;
    volatile const uint32_t *in = &PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE;
    uint32_t edge = read_csr(CSR_MCYCLE) + half;
    uint32_t capture = 0U;
    tx ^= 0x55555555U;
    upper ^= 0x55555555U;
    for (unsigned bit = 0U; bit < count; ++bit) {
        const uint32_t ntdi = base | ((tx & 1U) << 7U);
        const uint32_t tms = base | ((tx & 2U) << 6U);
        cjtag_raw_wait(edge);
        *out = ntdi;
        oe[0] = CJTAG_TMSC_MASK;
        cjtag_raw_wait(edge += half);
        *out = ntdi | CJTAG_TCKC_MASK;
        cjtag_raw_wait(edge += half);
        *out = tms;
        tx = (tx >> 2U) | (upper << 30U);
        upper >>= 2U;
        cjtag_raw_wait(edge += half);
        *out = tms | CJTAG_TCKC_MASK;
        oe[1] = CJTAG_TMSC_MASK;
        cjtag_raw_wait(edge += half);
        *out = base;
        cjtag_raw_wait(edge + half - 8U);
        const uint32_t sample = !!(*in & CJTAG_TMSC_MASK);
        cjtag_raw_wait(edge += half);
        *out = base | CJTAG_TCKC_MASK;
        capture |= sample << bit;
        edge += half;
    }
    cjtag_raw_wait(edge);
    *out = base;
    return capture;
}
#else
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 30000000U
#define CJTAG_RAW_CLOCKS(X) X(5, 36, 0) X(6, 30, 0) LITE_DEBUG_FAST_CLOCKS(X)
#elif PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 25000000U
#define CJTAG_RAW_CLOCKS(X) \
    X(5, 36, 0) X(6, 30, 0) X(8, 23, 1) X(9, 20, 0) X(10, 18, 0) \
    X(12, 15, 0) X(15, 12, 0) X(18, 10, 0) X(20, 9, 0) X(25, 7, 0)
#else
#define CJTAG_RAW_CLOCKS(X) \
    X(5, 36, 0) X(6, 30, 0) X(8, 23, 1) X(9, 20, 0) X(10, 18, 0) \
    X(12, 15, 0) X(15, 12, 0) X(18, 10, 0) X(20, 9, 0)
#endif

#define CJTAG_RAW_CLOCK(mhz, half, odd) \
    static PROBEX_SCAN_RATE_OVERLAY(cjtag, half) uint32_t cjtag_raw_clock_##half( \
        uint32_t tx, uint32_t upper, unsigned count, uint32_t base) \
    { \
        (void)base; \
        const unsigned shift = 32U - count; \
        uint32_t capture = 0U; \
        /* Even symbols are TDI, odd symbols are TMS. OScan1 drives nTDI. */ \
        tx ^= 0x55555555U; \
        upper ^= 0x55555555U; \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 8\n" \
            "andi t2, %[tx], 1\n" \
            "xori t2, t2, 1\n" \
            "sh2add t2, t2, %[tmsc]\n" \
            "andi t3, %[tx], 2\n" \
            "xori t3, t3, 2\n" \
            "sh1add t3, t3, %[tmsc]\n" \
            ".balign 8\n" \
            "1: sw %[tckc_mask], 4(%[tckc])\n" \
            "sw %[drive], 0(t2)\n" \
            "srli %[tx], %[tx], 2\n" \
            "slli t6, %[upper], 30\n" \
            ".rept %c[low] - 5\n nop\n .endr\n" \
            "sw %[drive], 0(%[oe])\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            "or %[tx], %[tx], t6\n" \
            "srli %[upper], %[upper], 2\n" \
            "lw t0, 0(%[in])\n" \
            "srli %[capture], %[capture], 1\n" \
            "bexti t0, t0, %[tmsc_pin]\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            "sw %[drive], 0(t3)\n" \
            "slli t0, t0, 31\n" \
            "or %[capture], %[capture], t0\n" \
            "andi t2, %[tx], 1\n" \
            "xori t2, t2, 1\n" \
            ".rept %c[low] - 6\n nop\n .endr\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            "sw %[drive], 4(%[oe])\n" \
            "sh2add t2, t2, %[tmsc]\n" \
            "andi t3, %[tx], 2\n" \
            "xori t3, t3, 2\n" \
            "addi %[count], %[count], -1\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            "sh1add t3, t3, %[tmsc]\n" \
            ".rept %c[low] - 2\n nop\n .endr\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            ".rept %c[high] - 3\n nop\n .endr\n" \
            "bnez %[count], 1b\n" \
            /* Drain the final response without another nTDI clock. */ \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            "nop\n nop\n nop\n" \
            "lw t0, 0(%[in])\n" \
            "bexti t0, t0, %[tmsc_pin]\n" \
            "slli t0, t0, 31\n" \
            "srli %[capture], %[capture], 1\n" \
            "or %[capture], %[capture], t0\n" \
            ".option pop\n" \
            : [tx] "+&r"(tx), [upper] "+&r"(upper), [count] "+&r"(count), [capture] "+&r"(capture) \
            : [tckc] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].SET), \
              [tckc_mask] "r"(CJTAG_TCKC_MASK), \
              [tmsc] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [oe] "r"(&PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [in] "r"(&PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE), \
              [drive] "r"(CJTAG_TMSC_MASK), [tmsc_pin] "i"(PROBER_BOARD_CJTAG_TMSC_PIN), \
              [low] "i"(half), [high] "i"(half - odd) \
            : "t0", "t2", "t3", "t6", "memory"); \
        return capture >> shift; \
    }
CJTAG_RAW_CLOCKS(CJTAG_RAW_CLOCK)
#undef CJTAG_RAW_CLOCK

static inline __attribute__((always_inline)) void cjtag_raw_wait(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

static PROBEX_SCAN_SHARED_RAMFUNC uint32_t cjtag_raw_deadline(uint32_t tx, uint32_t upper,
                                                          unsigned count, uint32_t base,
                                                          uint32_t half)
{
    (void)base;
    volatile uint32_t *tckc_set = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].SET;
    volatile uint32_t *tckc_clr = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].CLEAR;
    volatile uint32_t *tmsc_set = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].SET;
    volatile uint32_t *tmsc_clr = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].CLEAR;
    volatile uint32_t *oe = &PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET;
    volatile const uint32_t *in = &PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE;
    uint32_t edge = read_csr(CSR_MCYCLE) + half;
    uint32_t capture = 0U;
    tx ^= 0x55555555U;
    upper ^= 0x55555555U;
    for (unsigned bit = 0U; bit < count; ++bit) {
        const bool ntdi_high = (tx & 1U) != 0U;
        const bool tms_high = (tx & 2U) != 0U;
        cjtag_raw_wait(edge);
        *tckc_clr = CJTAG_TCKC_MASK;
        *(ntdi_high ? tmsc_set : tmsc_clr) = CJTAG_TMSC_MASK;
        oe[0] = CJTAG_TMSC_MASK;
        cjtag_raw_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;
        cjtag_raw_wait(edge += half);
        *tckc_clr = CJTAG_TCKC_MASK;
        *(tms_high ? tmsc_set : tmsc_clr) = CJTAG_TMSC_MASK;
        tx = (tx >> 2U) | (upper << 30U);
        upper >>= 2U;
        cjtag_raw_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;
        oe[1] = CJTAG_TMSC_MASK;
        cjtag_raw_wait(edge += half);
        *tckc_clr = CJTAG_TCKC_MASK;
        cjtag_raw_wait(edge + (half > 32U ? 24U : (half - 8U)));
        const uint32_t sample = !!(*in & CJTAG_TMSC_MASK);
        cjtag_raw_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;
        capture |= sample << bit;
        edge += half;
    }
    cjtag_raw_wait(edge);
    *tckc_clr = CJTAG_TCKC_MASK;
    return capture;
}
#endif

static uint32_t cjtag_raw_load(const uint8_t *data, unsigned bytes)
{
    if (bytes == 4U) {
        if (((uintptr_t)data & 3U) == 0U) {
            uint32_t word;
            __builtin_memcpy(&word, __builtin_assume_aligned(data, 4U), sizeof(word));
            return word;
        }
        return probex_load_le32(data);
    }
    uint32_t word = 0U;
    for (unsigned byte = 0U; byte < bytes; ++byte)
        word |= (uint32_t)data[byte] << (8U * byte);
    return word;
}

static inline void cjtag_raw_store(uint8_t *data, uint32_t word, unsigned bytes)
{
    if (bytes == 4U && ((uintptr_t)data & 3U) == 0U) {
        __builtin_memcpy(__builtin_assume_aligned(data, 4U), &word, sizeof(word));
        return;
    }
    if (bytes == 4U && ((uintptr_t)data & 1U) == 0U) {
        const uint16_t low = (uint16_t)word;
        const uint16_t high = (uint16_t)(word >> 16U);
        __builtin_memcpy(__builtin_assume_aligned(data, 2U), &low, sizeof(low));
        __builtin_memcpy(__builtin_assume_aligned(data + 2U, 2U), &high, sizeof(high));
        return;
    }
    for (unsigned byte = 0U; byte < bytes; ++byte)
        data[byte] = (uint8_t)(word >> (8U * byte));
}

typedef uint32_t (*cjtag_raw_clock_fn)(uint32_t tx, uint32_t upper, unsigned count, uint32_t base);

PROBEX_SCAN_SHARED_RAMFUNC
bool cjtag_raw_execute(const uint8_t *tx, uint8_t *rx, size_t count,
                       uint32_t clock_hz, uint32_t period_cycles)
{
    cjtag_raw_clock_fn clock_bits = NULL;
    switch (clock_hz) {
#define CJTAG_RAW_SELECT(mhz, half, odd) case mhz * 1000000U: clock_bits = cjtag_raw_clock_##half; break;
    CJTAG_RAW_CLOCKS(CJTAG_RAW_SELECT)
#undef CJTAG_RAW_SELECT
    default:
        break;
    }
    enum { bits_per_byte = 8U, symbols_per_word = 16U };
    _Static_assert(bits_per_byte <= symbols_per_word, "A split cJTAG group fits in one symbol word");
    /* Three TCKC clocks per logical bit. Group complete output bytes even
     * when a byte takes more than one IRQ slice at low clock rates. */
    const unsigned slice_bits = MAX(1U, MIN(clock_hz / 40000U, 32U));
    const unsigned group_bits = MAX(bits_per_byte, slice_bits & ~(bits_per_byte - 1U));
    const unsigned half = period_cycles / 2U;
    while (count != 0U) {
        const unsigned bits = MIN(count, group_bits);
        const unsigned bytes = (bits + 3U) / 4U;
        const uint32_t lower = cjtag_raw_load(tx, MIN(bytes, 4U));
        const uint32_t upper = bytes > 4U ? cjtag_raw_load(tx + 4U, bytes - 4U) : 0U;
        uint32_t capture = 0U;
        for (unsigned offset = 0U; offset < bits;) {
            const unsigned slice = MIN(bits - offset, slice_bits);
            const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK) & CSR_MSTATUS_MIE_MASK;
            if (!cjtag_internal_raw_active() || probex_usb_protocol_reset_pending()) {
                restore_global_irq(irq);
                return false;
            }
#if PROBER_CJTAG_SAME_PORT_PA06_PA07
            const uint32_t base = PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE &
                                  ~(CJTAG_TCKC_MASK | CJTAG_TMSC_MASK);
#else
            const uint32_t base = 0U;
#endif
            /* Multiple slices occur only in a single-byte group, whose symbols
             * are all in lower. A wider group uses both words at offset zero. */
            const unsigned shift = 2U * (offset % symbols_per_word);
            const uint32_t word_capture = clock_bits != NULL
                ? clock_bits(lower >> shift, upper, slice, base)
                : cjtag_raw_deadline(lower >> shift, upper, slice, base, half);
            capture |= word_capture << offset;
            restore_global_irq(irq);
            offset += slice;
        }
        const unsigned rx_bytes = (bits + 7U) / 8U;
        cjtag_raw_store(rx, capture, rx_bytes);
        tx += bytes;
        rx += rx_bytes;
        count -= bits;
    }
    return true;
}
#undef CJTAG_RAW_CLOCKS
#endif /* PROBEX_ENABLE_CJTAG */
