/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "cjtag_internal.h"
#include "cjtag_scan.h"

#include "hpm_csr_drv.h"
#include "hpm_interrupt.h"
#include "probex_layout.h"

static inline __attribute__((always_inline)) void cjtag_ob_wait(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

static uint32_t probex_board_cjtag_d25_shift_12mhz(uint32_t tdi, uint32_t bits, uint32_t tms,
                                                   const volatile bool *drive_allowed);
static uint32_t probex_board_cjtag_d25_shift_15mhz(uint32_t tdi, uint32_t bits, uint32_t tms,
                                                   const volatile bool *drive_allowed);

__attribute__((section(".fast.probex_ob_cjtag")))
uint32_t probex_board_cjtag_d25_shift_scheduled(uint32_t tdi, uint32_t bits, uint32_t tms,
                                                const volatile bool *drive_allowed, uint32_t period_cycles)
{
    if (period_cycles == 24U) {
        return probex_board_cjtag_d25_shift_15mhz(tdi, bits, tms, drive_allowed);
    }
    if (period_cycles == 30U) {
        return probex_board_cjtag_d25_shift_12mhz(tdi, bits, tms, drive_allowed);
    }
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK) & CSR_MSTATUS_MIE_MASK;
    if ((bits == 0U) || (bits > 8U) || (drive_allowed == NULL) || !*drive_allowed || (period_cycles < 2U)) {
        restore_global_irq(irq);
        return 0x80000000U;
    }

    volatile uint32_t *tckc_set = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].SET;
    volatile uint32_t *tckc_clr = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].CLEAR;
    volatile uint32_t *tmsc_set = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].SET;
    volatile uint32_t *tmsc_clr = &PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].CLEAR;
    volatile uint32_t *oe = &PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET;
    volatile const uint32_t *in = &PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE;

    const uint32_t half = period_cycles / 2U;
    const uint32_t high = period_cycles - half;
    const uint32_t ntdi_bits = ~tdi;
    uint32_t edge = read_csr(CSR_MCYCLE);
    uint32_t capture = 0U;

    for (uint32_t bit = 0U; bit < bits; ++bit) {
        const bool ntdi_high = ((ntdi_bits >> bit) & 1U) != 0U;
        const bool tms_high = ((tms >> bit) & 1U) != 0U;

        cjtag_ob_wait(edge);
        *tckc_clr = CJTAG_TCKC_MASK;
        *(ntdi_high ? tmsc_set : tmsc_clr) = CJTAG_TMSC_MASK;
        oe[0] = CJTAG_TMSC_MASK;
        cjtag_ob_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;

        cjtag_ob_wait(edge += high);
        *tckc_clr = CJTAG_TCKC_MASK;
        *(tms_high ? tmsc_set : tmsc_clr) = CJTAG_TMSC_MASK;
        cjtag_ob_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;
        oe[1] = CJTAG_TMSC_MASK;

        cjtag_ob_wait(edge += high);
        *tckc_clr = CJTAG_TCKC_MASK;
        cjtag_ob_wait(edge += half);
        *tckc_set = CJTAG_TCKC_MASK;
        cjtag_ob_wait(edge + (high > 30U ? 24U : (high - 6U)));
        if ((*in & CJTAG_TMSC_MASK) != 0U) {
            capture |= (1U << bit);
        }
        edge += high;
    }

    cjtag_ob_wait(edge);
    *tckc_clr = CJTAG_TCKC_MASK;
    restore_global_irq(irq);
    return capture;
}

#define PROBEX_OB_CJTAG_FIXED(suffix, low, high) \
    __attribute__((section(".fast.probex_ob_cjtag"))) \
    uint32_t probex_board_cjtag_d25_shift_##suffix(uint32_t tdi, uint32_t bits, uint32_t tms, \
                                                   const volatile bool *drive_allowed) \
    { \
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK) & CSR_MSTATUS_MIE_MASK; \
        if ((bits == 0U) || (bits > 8U) || (drive_allowed == NULL) || !*drive_allowed) { \
            restore_global_irq(irq); \
            return 0x80000000U; \
        } \
        uint32_t ntdi = ~tdi; \
        uint32_t count = bits; \
        uint32_t capture = 0U; \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 8\n" \
            "andi t2, %[ntdi], 1\n" \
            "xori t2, t2, 1\n" \
            "sh2add t2, t2, %[tmsc]\n" \
            "andi t3, %[tms], 1\n" \
            "xori t3, t3, 1\n" \
            "sh2add t3, t3, %[tmsc]\n" \
            ".balign 8\n" \
            "1: sw %[tckc_mask], 4(%[tckc])\n" \
            "sw %[drive], 0(t2)\n" \
            "srli %[ntdi], %[ntdi], 1\n" \
            "srli %[tms], %[tms], 1\n" \
            ".rept %c[low_cyc] - 5\n nop\n .endr\n" \
            "sw %[drive], 0(%[oe])\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            "andi t2, %[ntdi], 1\n" \
            "xori t2, t2, 1\n" \
            "lw t0, 0(%[in])\n" \
            "srli %[capture], %[capture], 1\n" \
            "bexti t0, t0, %[tmsc_pin]\n" \
            ".rept %c[high_cyc] - 6\n nop\n .endr\n" \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            "sw %[drive], 0(t3)\n" \
            "slli t0, t0, 31\n" \
            "or %[capture], %[capture], t0\n" \
            "sh2add t2, t2, %[tmsc]\n" \
            "andi t3, %[tms], 1\n" \
            ".rept %c[low_cyc] - 6\n nop\n .endr\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            "sw %[drive], 4(%[oe])\n" \
            "xori t3, t3, 1\n" \
            "sh2add t3, t3, %[tmsc]\n" \
            "addi %[count], %[count], -1\n" \
            ".rept %c[high_cyc] - 5\n nop\n .endr\n" \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            ".rept %c[low_cyc] - 1\n nop\n .endr\n" \
            "sw %[tckc_mask], 0(%[tckc])\n" \
            ".rept %c[high_cyc] - 3\n nop\n .endr\n" \
            "bnez %[count], 1b\n" \
            "sw %[tckc_mask], 4(%[tckc])\n" \
            "nop\n nop\n nop\n" \
            "lw t0, 0(%[in])\n" \
            "bexti t0, t0, %[tmsc_pin]\n" \
            "slli t0, t0, 31\n" \
            "srli %[capture], %[capture], 1\n" \
            "or %[capture], %[capture], t0\n" \
            ".option pop\n" \
            : [ntdi] "+&r"(ntdi), [tms] "+&r"(tms), [count] "+&r"(count), [capture] "+&r"(capture) \
            : [tckc] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].SET), \
              [tckc_mask] "r"(CJTAG_TCKC_MASK), \
              [tmsc] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [oe] "r"(&PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [in] "r"(&PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE), \
              [drive] "r"(CJTAG_TMSC_MASK), [tmsc_pin] "i"(PROBER_BOARD_CJTAG_TMSC_PIN), \
              [low_cyc] "i"(low), [high_cyc] "i"(high) \
            : "t0", "t2", "t3", "memory"); \
        restore_global_irq(irq); \
        return capture >> (32U - bits); \
    }

PROBEX_OB_CJTAG_FIXED(12mhz, 15, 15)
PROBEX_OB_CJTAG_FIXED(15mhz, 12, 12)
PROBEX_OB_CJTAG_FIXED(18mhz, 10, 10)
PROBEX_OB_CJTAG_FIXED(20mhz, 9, 9)
PROBEX_OB_CJTAG_FIXED(24mhz, 8, 7)
PROBEX_OB_CJTAG_FIXED(25mhz, 7, 7)
#undef PROBEX_OB_CJTAG_FIXED

static const volatile bool *s_dmi_drive_allowed;
static uint32_t s_dmi_period_cycles;

__attribute__((section(".fast.probex_ob_cjtag")))
static uint32_t cjtag_ob_dmi_shift_scheduled_cb(uint32_t tdi, uint32_t bits, uint32_t tms)
{
    return probex_board_cjtag_d25_shift_scheduled(tdi, bits, tms, s_dmi_drive_allowed, s_dmi_period_cycles);
}

#define PROBEX_OB_CJTAG_DMI_CB(suffix) \
    __attribute__((section(".fast.probex_ob_cjtag"))) \
    static uint32_t cjtag_ob_dmi_shift_##suffix##_cb(uint32_t tdi, uint32_t bits, uint32_t tms) \
    { \
        return probex_board_cjtag_d25_shift_##suffix(tdi, bits, tms, s_dmi_drive_allowed); \
    }

PROBEX_OB_CJTAG_DMI_CB(12mhz)
PROBEX_OB_CJTAG_DMI_CB(15mhz)
PROBEX_OB_CJTAG_DMI_CB(18mhz)
PROBEX_OB_CJTAG_DMI_CB(20mhz)
PROBEX_OB_CJTAG_DMI_CB(24mhz)
PROBEX_OB_CJTAG_DMI_CB(25mhz)
#undef PROBEX_OB_CJTAG_DMI_CB

__attribute__((section(".fast.probex_ob_cjtag")))
uint64_t probex_board_cjtag_d25_dmi_scheduled(uint32_t low, uint32_t high, uint32_t idle,
                                              const volatile bool *drive_allowed, uint32_t period_cycles)
{
    s_dmi_drive_allowed = drive_allowed;
    if (period_cycles == 24U) {
        return cjtag_scan_41(low, high, idle, cjtag_ob_dmi_shift_15mhz_cb);
    }
    if (period_cycles == 30U) {
        return cjtag_scan_41(low, high, idle, cjtag_ob_dmi_shift_12mhz_cb);
    }
    s_dmi_period_cycles = period_cycles;
    return cjtag_scan_41(low, high, idle, cjtag_ob_dmi_shift_scheduled_cb);
}

#define PROBEX_OB_CJTAG_DMI(suffix) \
    __attribute__((section(".fast.probex_ob_cjtag"))) \
    uint64_t probex_board_cjtag_d25_dmi_##suffix(uint32_t low, uint32_t high, uint32_t idle, \
                                                 const volatile bool *drive_allowed) \
    { \
        s_dmi_drive_allowed = drive_allowed; \
        return cjtag_scan_41(low, high, idle, cjtag_ob_dmi_shift_##suffix##_cb); \
    }

PROBEX_OB_CJTAG_DMI(18mhz)
PROBEX_OB_CJTAG_DMI(20mhz)
PROBEX_OB_CJTAG_DMI(24mhz)
PROBEX_OB_CJTAG_DMI(25mhz)
#undef PROBEX_OB_CJTAG_DMI
