/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "cjtag_internal.h"
#include "scan.h"
#include "scan_overlay.h"

#include "hpm_board_hw.h"
#include "hpm_csr_drv.h"
#include "hpm_interrupt.h"
#include "probex_usb.h"
#include "probex_watchdog.h"


#define TCK PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT]
#define TMSC PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT]

static inline __attribute__((always_inline)) void wait_edge(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

static inline __attribute__((always_inline)) void set_tmsc(bool high)
{
    if (high) {
        TMSC.SET = CJTAG_TMSC_MASK;
    } else {
        TMSC.CLEAR = CJTAG_TMSC_MASK;
    }
}


/* nTDI changes DIR before enabling PA29 output. After the TMS rising
 * edge, release PA29 and turn PA30 to receive during the TMS high phase.
 * Scheduled scans read TDO before the rising edge of its own slot.
 * Fixed clocks read the previous TDO through the FGPIO input pipeline
 * in the next nTDI low phase, then drain the final bit with TCKC low. */
#define HSLINK_CJTAG_SHIFT_REGS "t0", "t2", "t3", "memory"
#define HSLINK_CJTAG_SHIFT(half, high_cycles, tdo_low_cycles, scheduled_half, sample_cycle, ...) \
    uint32_t tx = (sample_cycle) ? tdi : ~tdi; \
    uint32_t capture = 0; \
    __asm__ volatile( \
        ".option push\n.option norvc\n" \
        ".macro cjtag_phase cycles, lead=1\n" \
        ".if %c[low] == 0\n" \
        "add t4, t4, %[half_cycles]\n addi t5, t4, -\\lead\n" \
        "2: csrr t6, mcycle\n sub t6, t6, t5\n bltz t6, 2b\n" \
        ".else\n" \
        ".rept \\cycles\n" \
        ".if %c[next_read] != 0 && %c[low] == 6\n nop\n .else\n" \
        ".option push\n.option rvc\n c.nop\n.option pop\n" \
        ".endif\n.endr\n.endif\n.endm\n" \
        "andi t2, %[tx], 1\n" \
        ".if %c[next_read] == 0\n xori t2, t2, 1\n .endif\n" \
        "sh2add t2, t2, %[out]\n" \
        "andi t3, %[tms], 1\n xori t3, t3, 1\n sh2add t3, t3, %[out]\n" \
        ".if %c[low] == 0\n csrr t4, mcycle\n .endif\n" \
        ".if %c[next_read] != 0\n li t0, 0\n .endif\n" \
        ".balign 8\n" \
        "1: sw %[clock], 4(%[ck])\n" \
        "sw %[dir], 0(%[out])\n" \
        "sw %[data], 0(t2)\n" \
        "srli %[tx], %[tx], 1\n" \
        "srli %[tms], %[tms], 1\n" \
        ".if %c[next_read] != 0\n" \
        "sw %[data], 0(%[oe])\n" \
        "cjtag_phase (%c[next_read] - 6)\n" \
        "lw t0, 0(%[in])\n" \
        "cjtag_phase %c[ntdi_wait]\n" \
        ".elseif %c[low] == 0\n" \
        "sw %[data], 0(%[oe])\n" \
        "cjtag_phase 0\n" \
        ".else\n" \
        "cjtag_phase (%c[low] - 6), 2\n" \
        "sw %[data], 0(%[oe])\n" \
        ".endif\n" \
        "sw %[clock], 0(%[ck])\n" \
        "andi t2, %[tx], 1\n" \
        ".if %c[next_read] != 0\n" \
        "sh2add t2, t2, %[out]\n" \
        "cjtag_phase (%c[low] + %c[high] - 12 - %c[ntdi_wait])\n" \
        ".else\n" \
        "xori t2, t2, 1\n sh2add t2, t2, %[out]\n" \
        "cjtag_phase (%c[high] - 4)\n" \
        ".endif\n" \
        "sw %[clock], 4(%[ck])\n" \
        "sw %[data], 0(t3)\n" \
        "andi t3, %[tms], 1\n xori t3, t3, 1\n sh2add t3, t3, %[out]\n" \
        ".if %c[next_read] != 0\n" \
        "cjtag_phase (%c[low] + 3 - %c[next_read])\n" \
        ".else\n" \
        "addi %[count], %[count], -1\n" \
        "cjtag_phase (%c[low] - 6)\n" \
        ".endif\n" \
        "sw %[clock], 0(%[ck])\n" \
        ".if %c[next_read] != 0\n bexti t0, t0, %[pin]\n .else\n nop\n .endif\n" \
        "sw %[data], 4(%[oe])\n" \
        "sw %[dir], 4(%[out])\n" \
        ".if %c[next_read] != 0\n" \
        "slli t0, t0, 31\n or %[capture], %[capture], t0\n" \
        "cjtag_phase (%c[high] - 6)\n" \
        "sw %[clock], 4(%[ck])\n" \
        "srli %[capture], %[capture], 1\n" \
        "cjtag_phase (%c[tdo_low] - 2)\n" \
        "sw %[clock], 0(%[ck])\n" \
        "addi %[count], %[count], -1\n" \
        "cjtag_phase (%c[high] - 3)\n" \
        ".else\n" \
        "cjtag_phase (%c[high] - 4)\n" \
        "sw %[clock], 4(%[ck])\n" \
        "cjtag_phase (%c[tdo_low] - 2)\n" \
        "sw %[clock], 0(%[ck])\n" \
        "srli %[capture], %[capture], 1\n" \
        "nop\n nop\n lw t0, 0(%[in])\n nop\n" \
        "bexti t0, t0, %[pin]\n slli t0, t0, 31\n or %[capture], %[capture], t0\n" \
        "cjtag_phase (%c[high] - 6), 2\n" \
        ".endif\n" \
        "bnez %[count], 1b\n" \
        "sw %[clock], 4(%[ck])\n" \
        ".if %c[next_read] != 0\n" \
        "cjtag_phase 8\n" \
        "lw t0, 0(%[in])\n nop\n bexti t0, t0, %[pin]\n slli t0, t0, 31\n" \
        "or %[capture], %[capture], t0\n" \
        ".endif\n" \
        ".purgem cjtag_phase\n" \
        ".option pop\n" \
        : [tx] "+&r"(tx), [tms] "+&r"(tms), [count] "+&r"(count), [capture] "+&r"(capture) \
        : [ck] "r"(&TCK.SET), [out] "r"(&TMSC.SET), \
          [oe] "r"(&PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
          [in] "r"(&PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE), \
          [clock] "r"(CJTAG_TCKC_MASK), [data] "r"(CJTAG_TMSC_MASK), \
          [dir] "r"(PROBER_BOARD_CJTAG_TMSC_DIR_MASK), [pin] "i"(PROBER_BOARD_CJTAG_TMSC_PIN), \
          [low] "i"(half), [high] "i"(high_cycles), [tdo_low] "i"(tdo_low_cycles), \
          [half_cycles] "r"(scheduled_half), [next_read] "i"(sample_cycle), \
          [ntdi_wait] "i"(MAX(0, (half) - (sample_cycle) - 1)) \
        : __VA_ARGS__); \
    return capture

#if PROBEX_USE_SCAN_OVERLAY
#define CJTAG_KERNEL(half) PROBEX_SCAN_RATE_OVERLAY(cjtag, half)
#else
#define CJTAG_KERNEL(half) PROBER_DEBUG_RAMFUNC
#endif
#define HSLINK_CJTAG_NEXT_LOW(half, high, tdo_low, read_cycle) \
static CJTAG_KERNEL(half) uint32_t shift_##half(uint32_t tdi, uint32_t count, uint32_t tms) \
{ \
    HSLINK_CJTAG_SHIFT(half, high, tdo_low, 0U, read_cycle, HSLINK_CJTAG_SHIFT_REGS); \
}

/* Read cycles are relative to the nTDI falling edge. Allow one more
 * receive cycle at 30 MHz while keeping the three-slot scan bit at 36 cycles. */
HSLINK_CJTAG_NEXT_LOW(6, 6, 6, 9)
/* 43 core cycles per scan bit is closer to 25 MHz than 42. */
HSLINK_CJTAG_NEXT_LOW(7, 7, 8, 8)
HSLINK_CJTAG_NEXT_LOW(9, 9, 9, 8)
HSLINK_CJTAG_NEXT_LOW(10, 10, 10, 8)
HSLINK_CJTAG_NEXT_LOW(12, 12, 12, 8)
HSLINK_CJTAG_NEXT_LOW(15, 15, 15, 8)
HSLINK_CJTAG_NEXT_LOW(18, 18, 18, 8)
HSLINK_CJTAG_NEXT_LOW(20, 20, 20, 8)
HSLINK_CJTAG_NEXT_LOW(23, 22, 23, 8)
#undef HSLINK_CJTAG_NEXT_LOW

/* 1–6 MHz share the same waveform, with MCYCLE deadlines instead of padding. */
static PROBER_DEBUG_RAMFUNC uint32_t shift_scheduled(uint32_t tdi, uint32_t count, uint32_t tms, uint32_t half_cycles)
{
    HSLINK_CJTAG_SHIFT(0, 0, 0, half_cycles, 0, HSLINK_CJTAG_SHIFT_REGS, "t4", "t5", "t6");
}
#undef HSLINK_CJTAG_SHIFT
#undef HSLINK_CJTAG_SHIFT_REGS

#define HSLINK_CJTAG_1MHZ_PERIOD (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U)

typedef uint32_t (*cjtag_shift_fn)(uint32_t tdi, uint32_t bits, uint32_t tms);

static cjtag_shift_fn fixed_shift(uint32_t period)
{
    switch (period) {
    case 12U: return shift_6;
    case 14U: return shift_7;
    case 18U: return shift_9;
    case 20U: return shift_10;
    case 24U: return shift_12;
    case 30U: return shift_15;
    case 36U: return shift_18;
    case 40U: return shift_20;
    case 45U: return shift_23;
    default: return NULL;
    }
}

PROBER_DEBUG_RAMFUNC
uint32_t probex_board_cjtag_d25_shift_scheduled(uint32_t tdi, uint32_t bits, uint32_t tms,
                                                const volatile bool *drive_allowed, uint32_t period_cycles)
{
    if (bits == 0U || bits > 8U) {
        return 0x80000000U;
    }
    const cjtag_shift_fn shift = fixed_shift(period_cycles);
    if (shift || period_cycles <= HSLINK_CJTAG_1MHZ_PERIOD) {
        if (!hslink_debug_check_voltage()) {
            return 0x80000000U;
        }
        const uint32_t irq = hslink_scan_irq_save();
        uint32_t result = 0x80000000U;
        if (*drive_allowed && !probex_usb_protocol_reset_pending() && hslink_debug_active()) {
            const uint32_t sample = shift ? shift(tdi, bits, tms) : shift_scheduled(tdi, bits, tms, period_cycles / 2U);
            result = sample >> (32U - bits);
        }
        hslink_scan_irq_restore(irq);
        return result;
    }

    uint32_t capture = 0U;
    for (uint32_t bit = 0U; bit < bits; ++bit) {
        if (!hslink_debug_check_voltage())
            return 0x80000000U;
        const uint32_t irq = hslink_scan_irq_save();
        if (!*drive_allowed || probex_usb_protocol_reset_pending() || !hslink_debug_active()) {
            hslink_scan_irq_restore(irq);
            return 0x80000000U;
        }
        capture |= hslink_cjtag_timed_bits_locked(tdi >> bit, tms >> bit, 1U, period_cycles) << bit;
        hslink_scan_irq_restore(irq);
    }
    probex_watchdog_progress();
    return capture;
}

/* The caller bounds the slice and owns its IRQ and voltage guards. */
PROBER_DEBUG_RAMFUNC
uint32_t hslink_cjtag_timed_bits_locked(uint32_t tdi, uint32_t tms, unsigned bits, unsigned period_cycles)
{
    if (period_cycles <= HSLINK_CJTAG_1MHZ_PERIOD) {
        return shift_scheduled(tdi, bits, tms, period_cycles / 2U) >> (32U - bits);
    }
    uint32_t capture = 0;
    const uint32_t low = period_cycles / 2U;
    const uint32_t high = period_cycles - low;

    uint32_t edge = read_csr(CSR_MCYCLE);
    for (uint32_t bit = 0U; bit < bits; ++bit) {
        TCK.CLEAR = CJTAG_TCKC_MASK;
        set_tmsc((tdi & 1U) == 0U);
        hslink_swdio_drive(true);
        edge += low;
        const uint32_t ready = read_csr(CSR_MCYCLE);
        /* If direction setup ran past the deadline, preserve the first high phase. */
        if ((int32_t)(ready - edge) > 0) {
            edge = ready;
        }
        wait_edge(edge);
        TCK.SET = CJTAG_TCKC_MASK;
        wait_edge(edge += high);

        TCK.CLEAR = CJTAG_TCKC_MASK;
        set_tmsc((tms & 1U) != 0U);
        wait_edge(edge += low);
        TCK.SET = CJTAG_TCKC_MASK;
        hslink_swdio_direction(false);
        wait_edge(edge += high);

        TCK.CLEAR = CJTAG_TCKC_MASK;
        wait_edge(edge += low);
        const uint32_t sample = PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE;
        TCK.SET = CJTAG_TCKC_MASK;
        wait_edge(edge += high);

        capture |= (uint32_t)((sample & CJTAG_TMSC_MASK) != 0U) << bit;
        tdi >>= 1U;
        tms >>= 1U;
    }
    TCK.CLEAR = CJTAG_TCKC_MASK;
    return capture;
}

/* The caller owns the clock and transceiver for a checked IRQ-off group.
 * The first three clocks enter Shift-DR. The tail returns the TAP to Idle. */
static PROBER_DEBUG_RAMFUNC __attribute__((noinline, noclone))
uint64_t cjtag_frame(cjtag_shift_fn shift, uint32_t low, uint32_t high, unsigned idle)
{
    const uint32_t first = shift(low << 3U, 32U, 1U);
    const unsigned tail = 14U + idle;
    const uint32_t last = shift((low >> 29U) | ((high & 0x1ffU) << 3U),
                                  tail, (1U << 11U) | (1U << 12U)) >> (32U - tail);
    return ((uint64_t)(last & 0xfffU) << 29U) | (first >> 3U);
}

uint64_t hslink_cjtag_paced_word_locked(uint32_t low, uint32_t high, uint32_t idle)
{
    /* The foreground board poll checks voltage between bounded wire slices. */
    if (!hslink_debug_active() || probex_usb_protocol_reset_pending())
        return 0U;
    return jtag_dmi_pack_data(cjtag_frame(shift_6, low, high, idle));
}

uint64_t hslink_cjtag_chunk_locked(uint32_t *words, size_t count, uint32_t high, uint32_t idle, bool write, uint32_t period)
{
    const cjtag_shift_fn shift = fixed_shift(period);
    if (!shift)
        return 4ULL << 32U;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t value = write ? words[i] : 0U;
        const uint64_t response = cjtag_frame(shift, write ? (value << 2U) | 2U : 1U, high | (value >> 30U), idle);
        if ((response & 3U) != 0U)
            return ((response & 3U) << 32U) | i;
        if (!write)
            words[i] = (uint32_t)(response >> 2U);
    }
    return count;
}

PROBER_DEBUG_RAMFUNC
uint64_t probex_board_cjtag_d25_dmi_scheduled(uint32_t low, uint32_t high, uint32_t idle,
                                              const volatile bool *drive_allowed, uint32_t period_cycles)
{
    const cjtag_shift_fn shift = fixed_shift(period_cycles);
    if (!shift) {
        const uint64_t request = ((uint64_t)(high & 0x1ffU) << 32U) | low;
        return hslink_timed_dmi(request, idle, period_cycles, drive_allowed);
    }
    if (!hslink_debug_check_voltage())
        return 0U;
    const uint32_t irq = hslink_scan_irq_save();
    if (!*drive_allowed || probex_usb_protocol_reset_pending() || !hslink_debug_active()) {
        hslink_scan_irq_restore(irq);
        return 0U;
    }
    const unsigned inline_idle = MIN(idle, 18U);
    const uint64_t response = cjtag_frame(shift, low, high, inline_idle);
    hslink_scan_irq_restore(irq);
    for (idle -= inline_idle; idle != 0U;) {
        const unsigned clocks = MIN(idle, 8U);
        if (probex_board_cjtag_d25_shift_scheduled(0U, clocks, 0U, drive_allowed, period_cycles) >> 31U)
            return 0U;
        idle -= clocks;
    }
    return (UINT64_C(1) << 63U) | response;
}
