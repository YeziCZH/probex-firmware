/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/* TAP.7 control-level sequence derived from CherryDAP:
 * Copyright (c) 2025 runcheng,lu
 */
#include "cjtag_gpio.h"

#if PROBEX_ENABLE_CJTAG
#include "cjtag_internal.h"
#include "cjtag_scan.h"

#include <string.h>

#include "debug_transport_stream.h"
#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "lite_debug_clocks.h"
#include "scan_overlay.h"
#include "probex_layout.h"
#include "probex_usb.h"
#include "probex_watchdog.h"


/*
 * IEEE 1149.7 two-wire Star-2 link, Class T4 with scan format OScan1.
 *
 * Physical layer
 * --------------
 * TCKC is an ordinary push-pull output on the board's TCK pin. TMSC is the
 * TMS pin used bidirectionally: the probe drives it while TCKC is low for its
 * own bit slots and tri-states it for the slot where the target returns TDO.
 * TDI and TDO are not used by the narrow link, so TDI is left high-Z.
 *
 * Bit encoding
 * ------------
 * One scan bit costs three TCKC periods, one low phase each:
 *
 *   slot 1  probe drives TMSC = !TDI
 *   slot 2  probe drives TMSC = TMS
 *   slot 3  probe releases TMSC; the target drives TDO, the probe samples
 *
 * The default samples late in the low phase of slot 3 while the target drives.
 * TMSC is released before the falling edge that starts that slot.
 *
 * Provenance of the constants below
 * ---------------------------------
 * ADR-0006 records these from implementation-level vendor documentation
 * (SEGGER J-Link cJTAG specifics, MIPS cJTAG Adapter manual) rather than from
 * the paid IEEE 1149.7 text, which was not available. The escape edge counts
 * and the OAC/EC/CP values are therefore assumptions to falsify on a real
 * target, not transcribed standard values. Changing them is expected to be
 * part of bring-up.
 */

/*
 * Entry sequence shape, taken from OpenOCD's cJTAG driver
 * (src/jtag/drivers/ftdi.c, cjtag_reset_online_activate) rather than from
 * ADR-0006's summary of it.
 *
 * The ADR recorded the reset escape and the online-selection escape as
 * alternatives and described a two-step entry. Both working implementations
 * that could be checked run them in sequence, with the TMSC baseline and three
 * padding clocks in between:
 *
 *   drive TMSC to 0  ->  reset escape (TCKC high)  ->  3 padding clocks
 *     ->  select escape (TCKC high)  ->  OAC/EC/CP
 *
 * Sending only "escape then command" leaves the TAPC offline, which is a
 * failure that looks exactly like a target that does not answer at all.
 */
#define CJTAG_ESCAPE_RESET_EDGES_DEFAULT 10U
/* Online-selection escape: the second escape, with TCKC held high. */
/*
 * Idle TCKC pulses between the two escapes, with TMSC held at 0. This is the
 * least agreed part of the sequence: OpenOCD sends 3 clocks, an STM32 cJTAG
 * port sends 24 TMS bits (0xFFFF), and a third implementation describes it as
 * a five-clock TAP reset with TMSC held high. ADR-0006's correction records
 * that spread; this knob is what makes it sweepable instead of guessed.
 */

#define CJTAG_OSCAN1_OAC            0x0CU
#define CJTAG_OSCAN1_EC             0x08U
#define CJTAG_OSCAN1_CP             0x00U
#define CJTAG_ENTRY_COMMAND_BITS    12U
#define CJTAG_DEFAULT_CLOCK_HZ      1000000U
#define CJTAG_MAX_CLOCK_HZ          PROBER_BOARD_CJTAG_MAX_CLOCK_HZ
#define CJTAG_GENERIC_CLOCK_STEP_HZ 1000000U
#define CJTAG_ESCAPE_EDGES          10U
#define CJTAG_SELECT_EDGES          6U
#define CJTAG_PADDING_CLOCKS        3U
#define CJTAG_DRIVE_HIGH_PHASE      1U
#define CJTAG_SAMPLE_POINT          2U
#define CJTAG_ENTRY_VARIANT         5U
#define CJTAG_FAST_MIN_CLOCK_HZ     100000U

#ifdef PROBER_BOARD_CJTAG_FREQUENCY_BITMAP_WORD0
static const uint32_t s_cjtag_frequency_bitmap[4] = {
    PROBER_BOARD_CJTAG_FREQUENCY_BITMAP_WORD0, 0U, 0U, WCH_SUB_MHZ_BITMAP_WORD3,
};
#else
static const uint32_t s_cjtag_frequency_bitmap[4] = {
    LITE_DEBUG_CLOCK_BITMAP, 0U, 0U, WCH_SUB_MHZ_BITMAP_WORD3,
};
#endif

typedef struct cjtag_gpio_state {
    uint32_t clock_hz;
    uint32_t half_period_cycles;
    volatile bool acquired;
    bool oscan1;
    uint8_t reserved[2];
} cjtag_gpio_state_t;

PROBER_LAYOUT_ASSERT_SIZE(cjtag_gpio_state_t, 12U);
PROBER_LAYOUT_ASSERT_ALIGN(cjtag_gpio_state_t, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(cjtag_gpio_state_t, clock_hz, 0U);
PROBER_LAYOUT_ASSERT_OFFSET(cjtag_gpio_state_t, half_period_cycles, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(cjtag_gpio_state_t, acquired, 8U);
PROBER_LAYOUT_ASSERT_OFFSET(cjtag_gpio_state_t, oscan1, 9U);
PROBER_LAYOUT_ASSERT_NO_TAIL_PADDING(cjtag_gpio_state_t, reserved);

static cjtag_gpio_state_t s_cjtag;
static volatile bool s_fast_scan;
static uint32_t s_fast_period_cycles;

bool cjtag_internal_raw_active(void)
{
    return s_fast_scan && s_cjtag.acquired && s_cjtag.oscan1;
}

extern uint32_t probex_board_cjtag_d25_shift_scheduled(uint32_t tdi, uint32_t bits, uint32_t tms, const volatile bool *drive_allowed, uint32_t period_cycles);
extern uint64_t probex_board_cjtag_d25_dmi_scheduled(uint32_t low, uint32_t high, uint32_t idle, const volatile bool *drive_allowed, uint32_t period_cycles);

#ifndef PROBER_BOARD_CJTAG_TMSC_DRIVE
extern uint32_t probex_board_cjtag_d25_shift_20mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
extern uint64_t probex_board_cjtag_d25_dmi_20mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
extern uint32_t probex_board_cjtag_d25_shift_18mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
extern uint64_t probex_board_cjtag_d25_dmi_18mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 25000000U
extern uint32_t probex_board_cjtag_d25_shift_25mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
extern uint64_t probex_board_cjtag_d25_dmi_25mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
#endif
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 30000000U
extern uint32_t probex_board_cjtag_d25_shift_30mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
extern uint64_t probex_board_cjtag_d25_dmi_30mhz(uint32_t, uint32_t, uint32_t, const volatile bool *);
#endif

#endif

PROBEX_SCAN_SHARED_RAMFUNC
static uint32_t cjtag_fast_shift(uint32_t tdi, uint32_t bits, uint32_t tms)
{
#ifndef PROBER_BOARD_CJTAG_TMSC_DRIVE
    switch (s_cjtag.clock_hz) {
    case 20000000U:
        return probex_board_cjtag_d25_shift_20mhz(tdi, bits, tms, &s_fast_scan);
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 25000000U
    case 25000000U:
        return probex_board_cjtag_d25_shift_25mhz(tdi, bits, tms, &s_fast_scan);
#endif
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 30000000U
    case 30000000U:
        return probex_board_cjtag_d25_shift_30mhz(tdi, bits, tms, &s_fast_scan);
#endif
    case 18000000U:
        return probex_board_cjtag_d25_shift_18mhz(tdi, bits, tms, &s_fast_scan);
    default:
        break;
    }
#endif
    return probex_board_cjtag_d25_shift_scheduled(tdi, bits, tms, &s_fast_scan, s_fast_period_cycles);
}

PROBER_DEBUG_RAMFUNC
static inline void cjtag_tck_low(void)
{
    PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].CLEAR = CJTAG_TCKC_MASK;
}

PROBER_DEBUG_RAMFUNC
static inline void cjtag_tck_high(void)
{
    PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].SET = CJTAG_TCKC_MASK;
}

PROBER_DEBUG_RAMFUNC
static inline void cjtag_tmsc_level(bool high)
{
    if (high) {
        PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].SET = CJTAG_TMSC_MASK;
    } else {
        PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TMSC_PORT].CLEAR = CJTAG_TMSC_MASK;
    }
}

/*
 * The pin stays routed to the board's core-local FGPIO controller. The generic
 * path retains writes to both OE windows for conservative low-speed bring-up.
 * The qualified assembly path switches FGPIO OE alone; hardware capture and
 * checked target reads verify that it releases TMSC correctly on HPM6280.
 */
PROBER_DEBUG_RAMFUNC
static inline void cjtag_pin_drive_enable(uint32_t port, uint32_t pin, bool enable)
{
    if (enable) {
        gpio_set_pin_output(PROBER_JTAG_GPIO_CTRL, port, (uint8_t)pin);
        gpio_set_pin_output(HPM_GPIO0, port, (uint8_t)pin);
    } else {
        gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, port, (uint8_t)pin);
        gpio_set_pin_input(HPM_GPIO0, port, (uint8_t)pin);
    }
}

PROBER_DEBUG_RAMFUNC
static inline void cjtag_tmsc_drive_enable(bool enable)
{
#ifdef PROBER_BOARD_CJTAG_TMSC_DRIVE
    PROBER_BOARD_CJTAG_TMSC_DRIVE(enable);
#else
    cjtag_pin_drive_enable(PROBER_BOARD_CJTAG_TMSC_PORT, PROBER_BOARD_CJTAG_TMSC_PIN, enable);
#endif
}

PROBEX_SCAN_SHARED_RAMFUNC
static inline bool cjtag_tmsc_sense(void)
{
    return (PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE & CJTAG_TMSC_MASK) != 0U;
}

PROBEX_SCAN_SHARED_RAMFUNC
static inline void cjtag_phase_delay(void)
{
    uint32_t deadline = read_csr(CSR_MCYCLE) + s_cjtag.half_period_cycles;

    /* Signed subtraction stays valid for every supported half period. */
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
        /* The CSR dependency and taken branch define the wait. */
    }
}

/*
 * Sampling settle after TCKC rises, in CPU cycles. Matches the four-wire
 * fixed kernels, which read TDO a few cycles after the edge rather than at the
 * end of the high phase.
 */
#define CJTAG_SAMPLE_SETTLE_CYCLES 24U

PROBEX_SCAN_SHARED_RAMFUNC
static inline void cjtag_short_delay(void)
{
    uint32_t deadline = read_csr(CSR_MCYCLE) + CJTAG_SAMPLE_SETTLE_CYCLES;

    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

/*
 * GPIO timing used for cJTAG entry. PWM controls the following OScan1 scans.
 *
 *   s_drive_mode   0 = hold the driver through the high phase as well
 *                  1 = drive only while TCKC is low, release for the high
 *                      phase (the strict reading of ADR-0006 fact five:
 *                      "whoever drives TMSC drives only during TCKC low")
 *
 *   s_sample_point 0 = end of the high phase (keeper holds the target's bit)
 *                  1 = just after the rising edge, after a short settle
 *                  2 = end of the low phase, while the target still drives
 */

static uint8_t s_drive_mode;
static uint8_t s_sample_point;
static uint8_t s_entry_variant;

/* Probe bit slot: the level is set while TCKC is low, then TCKC completes the
 * period. */
PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_drive_slot(bool level)
{
    cjtag_tck_low();
    /*
     * Level first, while the pad is still high-Z, then enable the driver. The
     * other order would push the previous slot's level onto TMSC for the
     * instant between the output-enable write and the level write, which is a
     * glitch the target would count as a bit.
     */
    cjtag_tmsc_level(level);
    cjtag_tmsc_drive_enable(true);
    cjtag_phase_delay();
    cjtag_tck_high();
    if (s_drive_mode == 1U) {
        /* Hand the line back for the high phase so only the target's keeper
         * owns it, per the "drive only while TCKC is low" rule. */
        cjtag_tmsc_drive_enable(false);
    }
    cjtag_phase_delay();
}

/* Target bit slot: release TMSC, let the target drive, and sample it. */
PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_sample_slot(void)
{
    bool tdo = false;

    cjtag_tmsc_drive_enable(false);
    cjtag_tck_low();
    cjtag_phase_delay();
    if (s_sample_point == 2U) {
        tdo = cjtag_tmsc_sense();
    }
    cjtag_tck_high();
    if (s_sample_point != 2U) {
        if (s_sample_point == 1U) {
            cjtag_short_delay();
        } else {
            cjtag_phase_delay();
        }
        tdo = cjtag_tmsc_sense();
    }
    cjtag_phase_delay();
    return tdo;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_clock(bool tms, bool tdi, bool *tdo)
{
    if (!s_cjtag.acquired || !s_cjtag.oscan1) {
        return false;
    }
    if (s_fast_scan) {
        uint32_t result = cjtag_fast_shift(tdi ? 1U : 0U, 1U, tms ? 1U : 0U);
        if ((result & 0x80000000U) != 0U) {
            return false;
        }
        if (tdo != NULL) {
            *tdo = (result & 1U) != 0U;
        }
        return true;
    }
    cjtag_drive_slot(!tdi);
    cjtag_drive_slot(tms);
    if (tdo != NULL) {
        *tdo = cjtag_sample_slot();
    } else {
        (void)cjtag_sample_slot();
    }
    return true;
}

PROBEX_SCAN_SHARED_RAMFUNC
bool cjtag_gpio_execute(const uint8_t *cycles, uint8_t *tdo, size_t bit_count)
{
    size_t position;

    if (!s_cjtag.acquired || !s_cjtag.oscan1 || (cycles == NULL) || (tdo == NULL) || (bit_count == 0U)) {
        return false;
    }
#ifndef PROBER_BOARD_CJTAG_TMSC_DRIVE
    if (s_fast_scan && s_cjtag.clock_hz >= 1000000U) {
        return cjtag_raw_execute(cycles, tdo, bit_count, s_cjtag.clock_hz, s_fast_period_cycles);
    }
#endif
    memset(tdo, 0, (bit_count + 7U) / 8U);
    for (position = 0U; position < bit_count;) {
        size_t count = bit_count - position;
        uint32_t input = 0U;
        uint32_t tms = 0U;
        uint32_t output = 0U;
        size_t bit;

        if (count > 8U) {
            count = 8U;
        }
        for (bit = 0U; bit < count; ++bit) {
            size_t index = position + bit;
            uint8_t symbol = (cycles[index / 4U] >> ((index % 4U) * 2U)) & 3U;
            input |= (uint32_t)(symbol & 1U) << bit;
            tms |= (uint32_t)(symbol >> 1U) << bit;
        }
        if (s_fast_scan) {
            output = cjtag_fast_shift(input, (uint32_t)count, tms);
            if ((output & 0x80000000U) != 0U) {
                return false;
            }
        } else {
            for (bit = 0U; bit < count; ++bit) {
                bool sampled;
                if (!cjtag_clock(((tms >> bit) & 1U) != 0U, ((input >> bit) & 1U) != 0U, &sampled)) {
                    return false;
                }
                output |= (uint32_t)sampled << bit;
            }
        }
        for (bit = 0U; bit < count; ++bit) {
            size_t index = position + bit;
            tdo[index / 8U] |= (uint8_t)(((output >> bit) & 1U) << (index % 8U));
        }
        position += count;
    }
    return true;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_shift(const uint8_t *tdi, uint8_t *tdo, size_t bit_count, bool exit_on_last)
{
    size_t i;

    if (!s_cjtag.acquired || !s_cjtag.oscan1 || (bit_count == 0U)) {
        return false;
    }
    if (tdo != NULL) {
        memset(tdo, 0, (bit_count + 7U) / 8U);
    }

    if (s_fast_scan) {
        for (i = 0U; i < bit_count;) {
            uint32_t input = 0U;
            uint32_t count = (uint32_t)((bit_count - i > 8U) ? 8U : bit_count - i);
            uint32_t output;
            uint32_t tms = exit_on_last && i + count == bit_count ? (1UL << (count - 1U)) : 0U;
            /* i advances by whole bytes; the final byte may be partial. */
            input = (tdi != NULL) ? tdi[i >> 3U] : 0U;
            output = cjtag_fast_shift(input, count, tms);
            if ((output & 0x80000000U) != 0U) {
                return false;
            }
            if (tdo != NULL) {
                tdo[i >> 3U] = (uint8_t)(output & ((1U << count) - 1U));
            }
            i += count;
        }
        return true;
    }
    for (i = 0U; i < bit_count; ++i) {
        bool tms = exit_on_last && ((i + 1U) == bit_count);
        bool tdi_bit = (tdi != NULL) && (((tdi[i >> 3U] >> (i & 7U)) & 1U) != 0U);
        bool tdo_bit;

        if (!cjtag_clock(tms, tdi_bit, &tdo_bit)) {
            return false;
        }
        if ((tdo != NULL) && tdo_bit) {
            tdo[i >> 3U] |= (uint8_t)(1U << (i & 7U));
        }
    }
    return true;
}

/*
 * Escape: TCKC is held high while TMSC is toggled for the target to count.
 * Entered with TCKC low and TMSC low; left the same way, because that is what
 * the next phase expects.
 */
PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_escape(uint32_t edges)
{
    uint32_t i;

    cjtag_tmsc_drive_enable(true);
    cjtag_tck_high();
    cjtag_phase_delay();

    for (i = 0U; i < edges; ++i) {
        /* The first edge is a rising one, so the line has to be low already. */
        cjtag_tmsc_level((i & 1U) == 0U);
        /* A full period per edge, not a half period: the target has to see each
         * edge as its own event, and the escape is not a bandwidth path. */
        cjtag_phase_delay();
        cjtag_phase_delay();
    }

    cjtag_tck_low();
    cjtag_tmsc_level(false);
    cjtag_phase_delay();
}

PROBEX_SCAN_SHARED_RAMFUNC
bool cjtag_gpio_escape_sequence(uint8_t edges)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    const bool active = s_cjtag.acquired && !probex_usb_protocol_reset_pending();
    if (active) {
        cjtag_tck_low();
        cjtag_tmsc_level(false);
        cjtag_escape(edges);
        /* The host must establish the scan format after an escape. */
        s_fast_scan = false;
        s_cjtag.oscan1 = false;
    }
    restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
    return active;
}

PROBEX_SCAN_SHARED_RAMFUNC
bool cjtag_gpio_zero_bit_scans(uint16_t count)
{
    /* Select-DR, Capture-DR, Exit1-DR, Update-DR, Run-Test/Idle. */
    const unsigned tms = 0x0dU;
    while (count-- != 0U) {
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        bool ok = !probex_usb_protocol_reset_pending();
        for (unsigned i = 0U; ok && i < 5U; ++i)
            ok = cjtag_clock(((tms >> i) & 1U) != 0U, false, NULL);
        restore_global_irq(irq & CSR_MSTATUS_MIE_MASK);
        if (!ok)
            return false;
        probex_watchdog_progress();
    }
    return true;
}

/* OAC, EC, then CP, sent least-significant bit first as 12 TCKC pulses. */
PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_send_entry_command(void)
{
    uint32_t command = (uint32_t)CJTAG_OSCAN1_OAC | ((uint32_t)CJTAG_OSCAN1_EC << 4) | ((uint32_t)CJTAG_OSCAN1_CP << 8);
    uint32_t bit;

    for (bit = 0U; bit < CJTAG_ENTRY_COMMAND_BITS; ++bit) {
        cjtag_drive_slot(((command >> bit) & 1U) != 0U);
    }
}

/*
 * The whole 2-wire entry, in the order the reference implementations use:
 * TMSC baseline, reset escape, three padding clocks, select escape, then the
 * OScan1 activation command. A target that only ever receives the reset escape
 * and the command stays offline, and offline looks exactly like silent.
 */
/*
 * Entry variants. The standard describes the entry as an escape sequence
 * followed by the OScan1 activation command; OpenOCD's driver interposes a
 * padding stretch and a second escape between them. Which of those the target
 * actually wants cannot be read off the sources, because they disagree, so the
 * shape is a build input and a sweep axis rather than a guess:
 *
 *   0  reset escape, padding, select escape, command   (OpenOCD's shape)
 *   1  reset escape, command                           (the minimal two-step)
 *   2  reset escape, padding, command
 *   3  reset escape, 24 reset clocks, idle, select escape, short command
 *   4  CherryDAP HPM control-level sequence
 *   5  CherryDAP HPM standard sequence (qualified default)
 */
/* TAP.7 command packets count Shift-DR states, rather than serializing an
 * opcode. Derived from CherryDAP CJTAG_DP (BSD-3-Clause, runcheng,lu 2025). */
PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_raw_bits(uint32_t bits, uint32_t count)
{
    while (count-- != 0U) {
        cjtag_drive_slot((bits & 1U) != 0U);
        bits >>= 1U;
    }
}

PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_command(uint8_t opcode, uint8_t operand, bool oscan)
{
    uint32_t packet;
    for (packet = 0U; packet < 2U; ++packet) {
        uint32_t shifts = (packet == 0U) ? opcode : operand;
        uint32_t i;
        const uint32_t prefix = 1U; /* Select-DR, Capture-DR */
        if (oscan) {
            cjtag_clock(true, false, NULL);
            cjtag_clock(false, false, NULL);
        } else {
            cjtag_raw_bits(prefix, 2U);
        }
        for (i = 0U; i < shifts; ++i) {
            if (oscan) {
                cjtag_clock(false, false, NULL);
            } else {
                cjtag_drive_slot(false);
            }
        }
        if (oscan) {
            cjtag_clock(true, false, NULL);
            cjtag_clock(true, false, NULL);
            cjtag_clock(false, false, NULL);
        } else {
            cjtag_raw_bits(3U, 3U); /* Exit1-DR, Update-DR, Idle */
        }
    }
}

PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_control_level_entry(bool standard)
{
    uint32_t i;
    cjtag_raw_bits(0xffffffffU, standard ? 22U : 25U);
    cjtag_raw_bits(0U, standard ? 2U : 16U);
    if (standard) {
        /* Selection and long-form global register initialization. */
        cjtag_escape(7U);
        cjtag_raw_bits(0U, 32U);
        cjtag_raw_bits(0U, 4U);
    }
    /* Two zero-bit DR scans, then lock the count with one Shift-DR state. */
    cjtag_raw_bits(0x0dU, 5U);
    cjtag_raw_bits(0x0dU, 5U);
    cjtag_raw_bits(0x19U, 6U);
    if (standard) {
        cjtag_command(1U, 1U, false); /* STC1.SREDGE */
    }
    cjtag_command(3U, 9U, false); /* STFMT = OScan1 */
    cjtag_raw_bits(0U, standard ? 4U : 5U);
    s_cjtag.oscan1 = true;
    if (standard) {
        cjtag_command(7U, 0U, true);     /* MSC */
        cjtag_clock(false, false, NULL); /* SPA -> CPA */
        cjtag_raw_bits(0U, 4U);
    }
    for (i = 0U; i < 6U; ++i) {
        cjtag_clock(((0x1bU >> i) & 1U) != 0U, false, NULL);
    }
}

PROBEX_SCAN_SHARED_RAMFUNC
static void cjtag_enter(uint32_t reset_edges, uint8_t variant)
{
    uint32_t i;

    /* Baseline: TCKC low with TMSC driven to 0. */
    cjtag_tck_low();
    cjtag_tmsc_level(false);
    cjtag_tmsc_drive_enable(true);
    cjtag_phase_delay();

    cjtag_escape(reset_edges);

    if ((variant == 4U) || (variant == 5U)) {
        cjtag_control_level_entry(variant == 5U);
        return;
    }

    if (variant == 3U) {
        /* SEGGER short activation: establish Reset, then Run-Test/Idle. */
        for (i = 0U; i < 24U; ++i) {
            cjtag_drive_slot(true);
        }
        cjtag_drive_slot(false);
    } else if (variant != 1U) {
        for (i = 0U; i < CJTAG_PADDING_CLOCKS; ++i) {
            cjtag_drive_slot(false);
        }
    }

    if ((variant == 0U) || (variant == 3U)) {
        cjtag_escape(CJTAG_SELECT_EDGES);
    }

    cjtag_send_entry_command();
}

PROBEX_SCAN_SHARED_RAMFUNC
bool cjtag_gpio_reenter(void)
{
    if (!s_cjtag.acquired) {
        return false;
    }

    uint32_t scan_half_period = s_cjtag.half_period_cycles;
    if (s_cjtag.clock_hz >= 1000000U) {
        s_cjtag.half_period_cycles = probex_board_jtag_half_period_cycles(100000U);
    }
    s_fast_scan = false;
    s_cjtag.oscan1 = false;
    cjtag_enter(CJTAG_ESCAPE_EDGES, s_entry_variant);
    s_cjtag.half_period_cycles = scan_half_period;
    s_cjtag.oscan1 = true;
    s_fast_period_cycles = (PROBER_BOARD_CPU_CLOCK_HZ + s_cjtag.clock_hz / 2U) / s_cjtag.clock_hz;
    s_fast_scan = (s_cjtag.clock_hz >= CJTAG_FAST_MIN_CLOCK_HZ) && (clock_get_frequency(clock_cpu0) == PROBER_BOARD_CPU_CLOCK_HZ);
    return true;
}

static bool cjtag_clock_supported(uint32_t clock_hz)
{
#ifdef PROBER_BOARD_CJTAG_TMSC_DRIVE
    if (clock_hz >= 1000000U) {
        return clock_hz <= CJTAG_MAX_CLOCK_HZ && clock_hz % 1000000U == 0U &&
            (PROBER_BOARD_CJTAG_FREQUENCY_BITMAP_WORD0 & (1U << (clock_hz / 1000000U))) != 0U;
    }
#endif
    return lite_debug_clock_supported(clock_hz);
}

bool cjtag_gpio_is_available(void)
{
    return probex_board_debug_gpio_available();
}

bool cjtag_gpio_is_acquired(void)
{
    return s_cjtag.acquired;
}

bool cjtag_gpio_acquire(uint32_t clock_hz)
{
    if (!cjtag_gpio_is_available()) {
        return false;
    }
    if (clock_hz == 0U) {
        clock_hz = CJTAG_DEFAULT_CLOCK_HZ;
    }
    if ((clock_hz > CJTAG_MAX_CLOCK_HZ) || !cjtag_clock_supported(clock_hz)) {
        return false;
    }
    const unsigned half = (PROBER_BOARD_CPU_CLOCK_HZ + clock_hz) / (2U * clock_hz);
    if (!scan_overlay_select_rate(SCAN_OVERLAY_CJTAG, clock_hz >= 5000000U ? half : 0U))
        return false;
    if (clock_hz > 1000000U && clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ) {
        return false;
    }
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    if (!probex_board_two_wire_pins_acquire(true)) {
        return false;
    }
#else
    if (!probex_board_debug_pins_acquire(clock_hz)) {
        return false;
    }
    /* The standard four-wire acquire drives TDI. Release both unused pins. */
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDO_PORT, PROBER_JTAG_TDO_PIN);
    gpio_set_pin_input(PROBER_JTAG_GPIO_CTRL, PROBER_JTAG_TDI_PORT, PROBER_JTAG_TDI_PIN);
#endif

    s_cjtag.clock_hz = clock_hz;
    s_cjtag.half_period_cycles = probex_board_jtag_half_period_cycles(clock_hz);
    s_cjtag.acquired = true;
    s_cjtag.oscan1 = false;

    s_drive_mode = (CJTAG_DRIVE_HIGH_PHASE != 0U) ? 0U : 1U;
    s_sample_point = (uint8_t)CJTAG_SAMPLE_POINT;
    s_entry_variant = (uint8_t)CJTAG_ENTRY_VARIANT;

    /* Idle line state before the entry sequence: TCKC low, TMSC driven low. */
    cjtag_tck_low();
    cjtag_tmsc_level(false);
    cjtag_tmsc_drive_enable(true);

    return cjtag_gpio_reenter();
}

void cjtag_gpio_release(void)
{
    if (s_cjtag.acquired) {
        cjtag_tmsc_drive_enable(false);
        probex_board_debug_pins_release();
    }
    s_fast_scan = false;
    memset(&s_cjtag, 0, sizeof(s_cjtag));
}

void cjtag_gpio_emergency_disable(void)
{
    cjtag_tmsc_drive_enable(false);
    probex_board_debug_pins_emergency_disable();
    s_fast_scan = false;
    s_cjtag.acquired = false;
    s_cjtag.oscan1 = false;
}

uint32_t cjtag_gpio_get_clock_hz(void)
{
    return s_cjtag.clock_hz;
}

void cjtag_gpio_get_supported_frequency_bitmap(uint32_t words[4])
{
    if (words == NULL) {
        return;
    }
    memcpy(words, s_cjtag_frequency_bitmap, sizeof(s_cjtag_frequency_bitmap));
    if (clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ) {
        words[0] &= 3U;
        words[1] = words[2] = words[3] = 0U;
    }
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_backend_clock(bool tms, bool tdi, bool *tdo)
{
    return cjtag_clock(tms, tdi, tdo);
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_backend_reset(void)
{
    uint32_t i;
    if (!cjtag_gpio_reenter()) {
        return false;
    }
    if (s_entry_variant < 4U) {
        /* Legacy short forms leave TAP synchronization to the caller. */
        for (i = 0U; i < 6U; ++i) {
            cjtag_clock(true, true, NULL);
        }
        cjtag_clock(false, true, NULL);
    }
    return true;
}

/* Fixed-width scans reuse the calibrated byte waveform without per-clock
 * TAP traversal. Packed results avoid byte buffers in the DMI hot path. */
PROBEX_SCAN_SHARED_RAMFUNC
static uint32_t cjtag_scan_shift(uint32_t input, uint32_t count, uint32_t tms)
{
    if (s_fast_scan) {
        return cjtag_fast_shift(input, count, tms);
    }
    uint32_t result = 0U;
    uint32_t i;
    for (i = 0U; i < count; ++i) {
        bool bit;
        if (!cjtag_clock(((tms >> i) & 1U) != 0U, ((input >> i) & 1U) != 0U, &bit)) {
            return 0x80000000U;
        }
        result |= (uint32_t)bit << i;
    }
    return result;
}

PROBEX_SCAN_SHARED_RAMFUNC
static uint64_t cjtag_scan_packed(uint32_t low, uint32_t high, uint32_t idle)
{
    uint64_t result;
    if (!s_cjtag.acquired || !s_cjtag.oscan1) {
        return 0U;
    }
    if (s_fast_scan) {
#ifdef PROBER_BOARD_CJTAG_TMSC_DRIVE
        result = probex_board_cjtag_d25_dmi_scheduled(low, high, idle, &s_fast_scan, s_fast_period_cycles);
#else
        switch (s_cjtag.clock_hz) {
        case 20000000U:
            result = probex_board_cjtag_d25_dmi_20mhz(low, high, idle, &s_fast_scan);
            break;
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 25000000U
        case 25000000U:
            result = probex_board_cjtag_d25_dmi_25mhz(low, high, idle, &s_fast_scan);
            break;
#endif
#if PROBER_BOARD_CJTAG_MAX_CLOCK_HZ >= 30000000U
        case 30000000U:
            result = probex_board_cjtag_d25_dmi_30mhz(low, high, idle, &s_fast_scan);
            break;
#endif
        case 18000000U:
            result = probex_board_cjtag_d25_dmi_18mhz(low, high, idle, &s_fast_scan);
            break;
        default:
            result = probex_board_cjtag_d25_dmi_scheduled(low, high, idle, &s_fast_scan, s_fast_period_cycles);
            break;
        }
#endif
    } else {
        result = cjtag_scan_41(low, high, idle, cjtag_scan_shift);
    }
    if ((result & (UINT64_C(1) << 63U)) == 0U) {
        jtag_tap_invalidate();
    }
    return result;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_scan_dr_41(const uint8_t tdi[6], uint8_t tdo[6], uint32_t idle)
{
    uint64_t result;
    uint32_t low;
    uint32_t high;
    if (tdi == NULL) {
        return false;
    }
    low = (uint32_t)tdi[0] | ((uint32_t)tdi[1] << 8U) | ((uint32_t)tdi[2] << 16U) | ((uint32_t)tdi[3] << 24U);
    high = (uint32_t)tdi[4] | ((uint32_t)(tdi[5] & 1U) << 8U);
    result = cjtag_scan_packed(low, high, idle);
    if ((result & (UINT64_C(1) << 63U)) == 0U) {
        return false;
    }
    if (tdo != NULL) {
        uint32_t result_low = (uint32_t)result;
        uint16_t result_high = (uint16_t)(result >> 32U);
        memcpy(tdo, &result_low, sizeof(result_low));
        memcpy(tdo + 4U, &result_high, sizeof(result_high));
    }
    return true;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_scan_dr_41_data(const uint8_t tdi[6], uint8_t tdo[5], uint32_t idle)
{
    uint8_t full[6];
    if ((tdo == NULL) || !cjtag_scan_dr_41(tdi, full, idle)) {
        return false;
    }
    memcpy(tdo, full, 5U);
    tdo[4] &= 3U;
    return true;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_scan_dr_41_status(const uint8_t tdi[6], uint8_t *tdo, uint32_t idle)
{
    uint8_t full[6];
    if ((tdo == NULL) || !cjtag_scan_dr_41(tdi, full, idle)) {
        return false;
    }
    *tdo = full[0] & 3U;
    return true;
}

PROBEX_SCAN_SHARED_RAMFUNC
static uint64_t cjtag_dmi_data_packed(uint32_t low, uint32_t high, uint32_t idle)
{
    uint64_t result = cjtag_scan_packed(low, high, idle);
    return (result & (UINT64_C(1) << 63U)) ? jtag_dmi_pack_data(result) : 0U;
}

PROBEX_SCAN_SHARED_RAMFUNC
static uint32_t cjtag_dmi_status_packed(uint32_t low, uint32_t high, uint32_t idle)
{
    uint64_t result = cjtag_scan_packed(low, high, idle);
    return (result & (UINT64_C(1) << 63U)) ? (((uint32_t)result & 3U) | 4U) : 0U;
}

PROBEX_SCAN_SHARED_RAMFUNC
static uint32_t cjtag_dmi_status_word(const uint8_t *data, uint32_t high, uint32_t idle)
{
    uint32_t value;
    memcpy(&value, data, sizeof(value));
    return cjtag_dmi_status_packed((value << 2U) | 2U, high | (value >> 30U), idle);
}


#define CJTAG_SBA_REGISTER (0x3cU << 2U)
#define CJTAG_SBA_FRAME_BITS 46U
#define CJTAG_SBA_MAX_IDLE 18U
#define CJTAG_SBA_MAX_FRAMES 8U

typedef uint64_t (*cjtag_clock_frame_fn)(uint32_t, uint32_t, unsigned, uint32_t);

#if PROBER_CJTAG_SAME_PORT_PA06_PA07
/* The TMS pattern is fixed. Keep its byte loads in DLM for the TCKC schedule. */
static __attribute__((section(".data.cjtag_sba"))) uint8_t s_sba_tms[65] = {
    [0] = CJTAG_TMSC_MASK,
    [43] = CJTAG_TMSC_MASK,
    [44] = CJTAG_TMSC_MASK,
};

_Static_assert(CJTAG_TCKC_MASK == 0x40U && CJTAG_TMSC_MASK == 0x80U,
               "The OScan1 schedule uses the Lite PA06/PA07 port bits");

/* Keep the qualified D25 phase order. Sample delayed TDO three issue slots
 * after the following nTDI rising edge. Shift TDO into registers across
 * the nTDI high and TDO low phases. Advance the packed nTDI request
 * and prepare the next pin levels during the current TMS and TDO phases. */
#define CJTAG_SBA_CLOCK(mhz, half, odd) \
    static PROBEX_SCAN_RATE_OVERLAY(cjtag, half) uint64_t cjtag_sba_clock_##half( \
        uint32_t tx_lo, uint32_t tx_hi, unsigned bits, uint32_t base) \
    { \
        /* The delayed first DMI status sample arrives in logical slot 4. */ \
        const unsigned shift = 64U - bits + 4U; \
        uint32_t low = 0U, high = 0U; \
        const uint8_t *tms = s_sba_tms; \
        __asm__ volatile( \
            ".option push\n.option norvc\n.balign 8\n" \
            "andi t2, %[tx_lo], 128\n" \
            "lbu t3, 0(%[tms])\n" \
            "or t2, t2, %[base]\n" \
            "or t3, t3, %[base]\n" \
            ".balign 8\n" \
            "1: sw t2, 0(%[out])\n" \
            "ori t4, t2, 64\n" \
            "ori t5, t3, 64\n" \
            "addi %[tms], %[tms], 1\n" \
            ".rept %c[low] - 5\n nop\n .endr\n" \
            "sw %[drive], 0(%[oe])\n" \
            "sw t4, 0(%[out])\n" \
            "nop\n nop\n" \
            "lw t0, 0(%[in])\n" \
            "slli t1, %[capture_hi], 31\n" \
            "srli %[capture_lo], %[capture_lo], 1\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw t3, 0(%[out])\n" \
            "srli %[tx_lo], %[tx_lo], 1\n" \
            "andi t2, %[tx_lo], 128\n" \
            "lbu t3, 0(%[tms])\n" \
            "or t2, t2, %[base]\n" \
            ".rept %c[low] - 5\n nop\n .endr\n" \
            "sw t5, 0(%[out])\n" \
            "sw %[drive], 4(%[oe])\n" \
            "addi %[bits], %[bits], -1\n" \
            "or t3, t3, %[base]\n" \
            "slli t6, %[tx_hi], 31\n" \
            "or %[tx_lo], %[tx_lo], t6\n" \
            ".rept %c[high] - 6\n nop\n .endr\n" \
            "sw %[base], 0(%[out])\n" \
            "or %[capture_lo], %[capture_lo], t1\n" \
            "srli %[capture_hi], %[capture_hi], 1\n" \
            "bexti t0, t0, 7\n" \
            "slli t0, t0, 31\n" \
            "or %[capture_hi], %[capture_hi], t0\n" \
            ".rept %c[low] - 6\n nop\n .endr\n" \
            "sw %[clock_high], 0(%[out])\n" \
            "srai %[tx_hi], %[tx_hi], 1\n" \
            ".rept %c[high] - 3\n nop\n .endr\n" \
            "bnez %[bits], 1b\n" \
            "sw %[base], 0(%[out])\n" \
            ".option pop\n" \
            : [tms] "+&r"(tms), [bits] "+&r"(bits), \
              [tx_lo] "+&r"(tx_lo), [tx_hi] "+&r"(tx_hi), \
              [capture_lo] "+&r"(low), [capture_hi] "+&r"(high) \
            : [base] "r"(base), [clock_high] "r"(base | CJTAG_TCKC_MASK), \
              [out] "r"(&PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE), \
              [oe] "r"(&PROBER_JTAG_GPIO_CTRL->OE[PROBER_BOARD_CJTAG_TMSC_PORT].SET), \
              [in] "r"(&PROBER_JTAG_GPIO_CTRL->DI[PROBER_BOARD_CJTAG_TMSC_PORT].VALUE), \
              [drive] "r"(CJTAG_TMSC_MASK), [low] "i"(half), [high] "i"(half - odd) \
            : "t0", "t1", "t2", "t3", "t4", "t5", "t6", "memory"); \
        return (((uint64_t)high << 32U) | low) >> shift; \
    }

LITE_DEBUG_FAST_CLOCKS(CJTAG_SBA_CLOCK)
#undef CJTAG_SBA_CLOCK

static PROBEX_SCAN_SHARED_RAMFUNC __attribute__((optimize("Os"), noinline))
cjtag_clock_frame_fn cjtag_select_continuous_clock(void)
{
    switch (s_fast_period_cycles) {
#define CJTAG_CLOCK_PROFILE(mhz, half, odd) case 2U * (half) - (odd): return cjtag_sba_clock_##half;
    LITE_DEBUG_FAST_CLOCKS(CJTAG_CLOCK_PROFILE)
#undef CJTAG_CLOCK_PROFILE
    default: return NULL;
    }
}
#else
static cjtag_clock_frame_fn cjtag_select_continuous_clock(void)
{
    return NULL;
}
#endif

/* RTT and periodic control scans use the continuous OScan1 waveform.
 * Only the 34 response bits needed by DMI status/data are returned. */
static PROBEX_SCAN_SHARED_RAMFUNC __attribute__((optimize("Os"))) uint64_t cjtag_continuous_scan_data(uint32_t low, uint32_t high, uint32_t idle)
{
    const cjtag_clock_frame_fn clock_frame = cjtag_select_continuous_clock();
    if (clock_frame == NULL || idle > CJTAG_SBA_MAX_IDLE) {
        return cjtag_dmi_data_packed(low, high, idle);
    }

    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK) & CSR_MSTATUS_MIE_MASK;
    if (!s_fast_scan || !s_cjtag.acquired || !s_cjtag.oscan1 || probex_usb_protocol_reset_pending()) {
        restore_global_irq(irq);
        return 0U;
    }
    const uint32_t base = PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE & ~(CJTAG_TCKC_MASK | CJTAG_TMSC_MASK);
    const uint32_t tx_lo = ~(low << 10U);
    const uint32_t tx_hi = ~((low >> 22U) | (high << 10U));
    const uint64_t data = clock_frame(tx_lo, tx_hi, CJTAG_SBA_FRAME_BITS + idle, base);
    restore_global_irq(irq);
    return jtag_dmi_pack_data(data);
}

static PROBEX_SCAN_SHARED_RAMFUNC uint32_t cjtag_continuous_scan_status(uint32_t low, uint32_t high, uint32_t idle)
{
    const uint64_t response = cjtag_continuous_scan_data(low, high, idle);
    return ((uint32_t)(response >> 32U) & 4U) | ((uint32_t)response & 3U);
}

void cjtag_gpio_bind_continuous_scanner(jtag_dmi_stream_backend_t *backend, bool periodic)
{
    if (s_fast_scan && s_cjtag.clock_hz >= (periodic ? 8000000U : 30000000U)) {
        backend->scan_data_packed = cjtag_continuous_scan_data;
        backend->scan_status_packed = cjtag_continuous_scan_status;
    }
}

static PROBEX_SCAN_SHARED_RAMFUNC uint64_t cjtag_sba_burst(
    const uint8_t *write_data, uint8_t *read_data, size_t count, uint32_t high, uint32_t idle,
    const debug_transport_dmi_stream_t *stream,
    const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
#ifdef PROBER_BOARD_CJTAG_DMI_BURST
    if (s_cjtag.clock_hz >= 8000000U && idle <= CJTAG_SBA_MAX_IDLE)
        return PROBER_BOARD_CJTAG_DMI_BURST(write_data, read_data, count, high, idle, stream, abort_generation, epoch, &s_fast_scan, s_fast_period_cycles);
#endif
    const bool write = write_data != NULL;
    const cjtag_clock_frame_fn clock_frame = (high == CJTAG_SBA_REGISTER && idle <= CJTAG_SBA_MAX_IDLE) ?
        cjtag_select_continuous_clock() : NULL;

    const unsigned clocks = CJTAG_SBA_FRAME_BITS + idle;
    const unsigned budget = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 70U;
    const unsigned limit = clock_frame ?
        MIN(CJTAG_SBA_MAX_FRAMES, budget / (3U * s_fast_period_cycles * clocks + 160U)) : 1U;
    size_t done = 0U;
    while (done < count) {
        if (!debug_transport_dmi_stream_bound_guard_fast_inline(stream) || probex_usb_protocol_reset_pending() ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch))
            return (4ULL << 32U) | done;

        if (clock_frame == NULL) {
            uint64_t response = write ? cjtag_dmi_status_word(write_data + 4U * done, high, idle) : cjtag_dmi_data_packed(1U, high, idle);
            uint32_t status = response ? ((uint32_t)response & 3U) : 4U;
            if (status)
                return ((uint64_t)status << 32U) | done;
            if (!write)
                probex_store_le32(read_data + 4U * done, (uint32_t)(response >> 2U));
            ++done;
            continue;
        }

        const unsigned frames = MIN(count - done, limit);
        uint32_t values[CJTAG_SBA_MAX_FRAMES];
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK) & CSR_MSTATUS_MIE_MASK;
        if (!s_fast_scan || !debug_transport_dmi_stream_bound_guard_fast_inline(stream) || probex_usb_protocol_reset_pending() ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch)) {
            restore_global_irq(irq);
            return (4ULL << 32U) | done;
        }
        const uint32_t base = PROBER_JTAG_GPIO_CTRL->DO[PROBER_BOARD_CJTAG_TCKC_PORT].VALUE & ~(CJTAG_TCKC_MASK | CJTAG_TMSC_MASK);
        unsigned passed = 0U;
        uint32_t status = 0U;
        for (; passed < frames; ++passed) {
            const uint32_t word = write ? probex_load_le32(write_data + 4U * (done + passed)) : 0U;
            /* Shift past three TAP entry bits and align nTDI to PA07. */
            const uint32_t tx_lo = ~((word << 12U) | ((write ? 2U : 1U) << 10U));
            const uint32_t tx_hi = ~((word >> 20U) | (CJTAG_SBA_REGISTER << 10U));
            const uint64_t response = clock_frame(tx_lo, tx_hi, clocks, base);
            status = (uint32_t)response & 3U;
            if (status)
                break;
            if (!write)
                values[passed] = (uint32_t)(response >> 2U);
        }
        restore_global_irq(irq);
        if (!write) {
            for (unsigned i = 0; i < passed; ++i)
                probex_store_le32(read_data + 4U * (done + i), values[i]);
        }
        done += passed;
        if (status)
            return ((uint64_t)status << 32U) | done;
    }
    return done;
}

static const jtag_tap_backend_t s_cjtag_tap_backend = {
    .reset = cjtag_backend_reset,
    .clock = cjtag_backend_clock,
    .shift = cjtag_shift,
    .scan_ir_5 = NULL,
    .scan_dr_8 = NULL,
    .scan_dr_41_idle = cjtag_scan_dr_41,
    .scan_dr_41_idle_data = cjtag_scan_dr_41_data,
    .scan_dr_41_idle_status = cjtag_scan_dr_41_status,
};

const jtag_tap_backend_t *cjtag_gpio_tap_backend(void)
{
    return &s_cjtag_tap_backend;
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_dmi_scan_data(const uint8_t tdi[6], uint8_t tdo[6], uint32_t additional_idle_cycles)
{
    return jtag_tap_scan_dr_41_idle(tdi, tdo, additional_idle_cycles);
}

PROBEX_SCAN_SHARED_RAMFUNC
static bool cjtag_dmi_scan_status(const uint8_t tdi[6], uint8_t *response, uint32_t additional_idle_cycles)
{
    return jtag_tap_scan_dr_41_idle_status(tdi, response, additional_idle_cycles);
}

bool cjtag_gpio_bind_dmi_stream_backend(jtag_dmi_stream_backend_t *backend)
{
    if (!s_cjtag.acquired || (backend == NULL)) {
        return false;
    }
    memset(backend, 0, sizeof(*backend));
    backend->scan_data = cjtag_dmi_scan_data;
    backend->scan_status = cjtag_dmi_scan_status;
    backend->scan_data_packed = cjtag_dmi_data_packed;
    backend->scan_status_packed = cjtag_dmi_status_packed;
    backend->scan_status_packed_word = cjtag_dmi_status_word;
#ifdef PROBER_BOARD_CJTAG_DMI_BURST
    if (s_fast_scan)
#else
    if (s_fast_scan && s_cjtag.clock_hz >= 8000000U)
#endif
        backend->burst = cjtag_sba_burst;
    return true;
}
#endif /* PROBEX_ENABLE_CJTAG */
