/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_io.h"
#include "scan.h"
#include "scan_clocks.h"

#include <string.h>

#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_interrupt.h"
#include "hpm_board_hw.h"
#include "jtag_paced.h"
#include <board_pins.h>
#include "cdc_uart_bridge.h"
#include "swd_wire.h"
#include "cjtag_gpio.h"
#include "debug_transport.h"
#include "debug_transport_stream.h"
#include "lite_debug_clocks.h"
#include "fgpio/fgpio_timing.h"
#include "riscv_sba.h"
#include "wch_clocks.h"
#include "probex_memory.h"
#include "probex_usb.h"
#include "probex_watchdog.h"
#include "scan_overlay.h"

/* The assembly touches only these four pins and never changes direction. */
_Static_assert(HPM_FGPIO_BASE == HSLINK_FGPIO_BASE, "HSLink FGPIO base");
_Static_assert(PROBER_JTAG_TCK_PIN == HSLINK_TCK_PIN, "HSLink TCK");
_Static_assert(PROBER_JTAG_TDI_PORT == PROBER_JTAG_TCK_PORT && PROBER_JTAG_TDI_PIN == HSLINK_TDI_PIN, "HSLink TDI");
_Static_assert(PROBER_JTAG_TDO_PIN == HSLINK_TDO_PIN, "HSLink TDO");
_Static_assert(PROBER_JTAG_TMS_PORT == GPIO_DO_GPIOA && PROBER_JTAG_TMS_PIN == HSLINK_TMS_PIN, "HSLink TMS/SWDIO");
_Static_assert(offsetof(GPIO_Type, DI[GPIO_DI_GPIOA].VALUE) == HSLINK_GPIOA_DI &&
               offsetof(GPIO_Type, DI[PROBER_JTAG_TDO_PORT].VALUE) == HSLINK_TDO_DI &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].TOGGLE) == HSLINK_GPIOA_TOGGLE &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].SET) == HSLINK_GPIOA_SET &&
               offsetof(GPIO_Type, DO[GPIO_DO_GPIOA].CLEAR) == HSLINK_GPIOA_CLEAR &&
               offsetof(GPIO_Type, OE[GPIO_DO_GPIOA].SET) == HSLINK_GPIOA_OE_SET &&
               offsetof(GPIO_Type, OE[GPIO_DO_GPIOA].CLEAR) == HSLINK_GPIOA_OE_CLEAR &&
               offsetof(GPIO_Type, DO[PROBER_JTAG_TCK_PORT].SET) == HSLINK_TCK_SET &&
               offsetof(GPIO_Type, DO[PROBER_JTAG_TCK_PORT].CLEAR) == HSLINK_TCK_CLEAR &&
               offsetof(GPIO_Type, DO[PROBER_JTAG_TCK_PORT].TOGGLE) == HSLINK_TCK_TOGGLE, "HSLink FGPIO register offsets");

#define TCK (1U << HSLINK_TCK_PIN)
#define TDI (1U << HSLINK_TDI_PIN)
#define TMS (1U << HSLINK_TMS_PIN)
#define DO_A HPM_FGPIO->DO[GPIO_DO_GPIOA]
#define DO_CLOCK HPM_FGPIO->DO[PROBER_JTAG_TCK_PORT]
#define HSLINK_JTAG_SLICE_CLOCKS 128U

typedef uint32_t (*jtag_kernel_t)(const uint8_t *transitions, unsigned count);
typedef uint32_t (*swd_kernel_t)(uint32_t transitions, unsigned count);

#define DECLARE_JTAG(mhz, low, high) extern uint32_t hslink_jtag_##mhz(const uint8_t *, unsigned);
#define DECLARE_SWD_TX(mhz, low, high) extern uint32_t hslink_swd_tx_##mhz(uint32_t, unsigned);
#define DECLARE_SWD_RX(mhz, low, high) extern uint32_t hslink_swd_rx_##mhz(uint32_t, unsigned);
HSLINK_JTAG_SCAN_CLOCKS(DECLARE_JTAG)
extern uint32_t hslink_jtag_masks_30(const uint32_t *, unsigned);
#define DECLARE_DMI(mhz, low, high) extern uint64_t hslink_jtag_dmi_##mhz(uint32_t, uint32_t, uint32_t, uint32_t);
HSLINK_JTAG_FIXED_CLOCKS(DECLARE_DMI)
#undef DECLARE_DMI
extern uint32_t hslink_swd_tx_25(uint32_t, unsigned);
HSLINK_SWD_FIXED_CLOCKS(DECLARE_SWD_TX)
HSLINK_SWD_FIXED_CLOCKS(DECLARE_SWD_RX)
#undef DECLARE_JTAG
#undef DECLARE_SWD_TX
#undef DECLARE_SWD_RX

static PROBER_DEBUG_RAMFUNC uint32_t hslink_jtag_30(const uint8_t *transitions, unsigned count)
{
    uint32_t masks[2U * (32U + 1U)];
    for (unsigned i = 0U; i < count; ++i) {
        masks[2U * i] = ((uint32_t)transitions[i] << HSLINK_TDI_PIN) & TDI;
        masks[2U * i + 1U] = ((uint32_t)transitions[i] << (HSLINK_TMS_PIN - 1U)) & TMS;
    }
    masks[2U * count] = 0U;
    masks[2U * count + 1U] = 0U;
    return hslink_jtag_masks_30(masks, count);
}

typedef struct {
    uint32_t hz;
    jtag_kernel_t jtag;
    swd_kernel_t tx;
    swd_kernel_t rx;
    unsigned slots;
    dmi_kernel_t dmi;
} scan_clock_t;

static const scan_clock_t s_fixed_clocks[] = {
#define JTAG_CLOCK(mhz, low, high) { (mhz) * 1000000U, hslink_jtag_##mhz, hslink_swd_tx_##mhz, hslink_swd_rx_##mhz, HSLINK_SCAN_SLOTS(mhz), hslink_jtag_dmi_##mhz },
#define SWD_CLOCK(mhz, low, high) { (mhz) * 1000000U, NULL, hslink_swd_tx_##mhz, hslink_swd_rx_##mhz, HSLINK_SCAN_SLOTS(mhz), NULL },
#ifdef PROBEX_AKALINK_LITE
    { 8000000U, hslink_jtag_8, NULL, NULL, HSLINK_SCAN_SLOTS(8), hslink_jtag_dmi_8 },
    JTAG_CLOCK(10, 18, 18)
    JTAG_CLOCK(12, 15, 15)
    JTAG_CLOCK(15, 12, 12)
    JTAG_CLOCK(18, 10, 10)
#else
    JTAG_CLOCK(10, 18, 18)
    SWD_CLOCK(12, 15, 15)
    JTAG_CLOCK(15, 12, 12)
    SWD_CLOCK(18, 10, 10)
#endif
    { 20000000U, hslink_jtag_20, hslink_swd_tx_20, hslink_swd_rx_20, HSLINK_SCAN_SLOTS(20), hslink_jtag_dmi_20 },
#ifndef PROBEX_AKALINK_LITE
    { 25000000U, NULL, hslink_swd_tx_25, NULL, HSLINK_SCAN_SLOTS(25), NULL },
#endif
    { 30000000U, hslink_jtag_30, hslink_swd_tx_30, hslink_swd_rx_30, HSLINK_SCAN_SLOTS(30), hslink_jtag_dmi_30 },
#undef JTAG_CLOCK
#undef SWD_CLOCK
};

static const scan_clock_t *s_jtag_clock;
static const scan_clock_t *s_swd_clock;
static uint32_t s_jtag_half;
static volatile uint32_t s_swd_half;
static volatile uint32_t s_swd_hz;
static volatile bool s_arm_jtag;
static bool s_swd_driving;

static const scan_clock_t *fixed_clock(uint32_t hz)
{
    for (unsigned i = 0U; i < ARRAY_SIZE(s_fixed_clocks); ++i)
        if (s_fixed_clocks[i].hz == hz)
            return &s_fixed_clocks[i];
    return NULL;
}

static bool rate_supported(uint32_t hz, uint32_t bitmap, uint32_t max_hz)
{
    if (hz < 1000000U)
        return wch_clock_supported(hz);
    return hz <= max_hz && hz % 1000000U == 0U && (bitmap & (1U << (hz / 1000000U))) != 0U;
}

bool hslink_jtag_fgpio_rate_supported(uint32_t hz)
{
    if (hz < 1000000U)
        return hz == 100000U || hz == 500000U;
    return rate_supported(hz, HSLINK_JTAG_CLOCK_BITMAP, HSLINK_JTAG_MAX_HZ);
}

bool hslink_jtag_rate_supported(uint32_t hz)
{
    return hslink_jtag_fgpio_rate_supported(hz);
}


bool probex_swd_rate_supported(uint32_t hz)
{
    return rate_supported(hz, HSLINK_SWD_CLOCK_BITMAP, HSLINK_SWD_MAX_HZ);
}

static inline ATTR_ALWAYS_INLINE void wait_until(uint32_t deadline)
{
    while ((int32_t)(read_csr(CSR_MCYCLE) - deadline) < 0) {
    }
}

static inline ATTR_ALWAYS_INLINE bool scan_active(void)
{
    return hslink_debug_active() && !probex_usb_protocol_reset_pending();
}

/* Service endpoint/DMA progress between slow wire slices. The command owns
 * SWJ until it returns, so USB must not dispatch another debug request here. */
static void service_slow_wire(void)
{
    static uint32_t last_service;
    const uint32_t now = read_csr(CSR_MCYCLE);
    if (now - last_service < PROBER_BOARD_CPU_CLOCK_HZ / 8000U ||
        !(read_csr(CSR_MSTATUS) & CSR_MSTATUS_MIE_MASK) ||
        probex_hpm_sampling_irq_active() || probex_usb_protocol_reset_pending())
        return;
    last_service = now;
    probex_usb_poll_during_transfer();
    probex_hpm_cdc_uart_poll_during_transfer();
    probex_watchdog_progress();
}

static inline ATTR_ALWAYS_INLINE void set_swdio(uint32_t high)
{
    if (high)
        DO_A.SET = TMS;
    else
        DO_A.CLEAR = TMS;
}

/* At slow clocks sample SWDIO at the end of the low phase, before rising. */
static PROBER_DEBUG_RAMFUNC uint32_t swd_scheduled(unsigned count, uint32_t tx, bool drive, uint32_t half)
{
    uint32_t result = 0U;
    uint32_t edge = read_csr(CSR_MCYCLE);
    for (unsigned bit = 0U; bit < count; ++bit) {
        if (drive)
            set_swdio((tx >> bit) & 1U);
        edge += half;
        wait_until(edge);
        if (!drive) {
            result |= gpio_read_pin(HPM_FGPIO, PROBER_JTAG_TMS_PORT, HSLINK_TMS_PIN) << bit;
        }
        DO_CLOCK.SET = TCK;
        edge += half;
        wait_until(edge);
        DO_CLOCK.CLEAR = TCK;
    }
    return result;
}

static PROBER_DEBUG_RAMFUNC uint32_t swd_read_bits(const scan_clock_t *clock, unsigned count, uint32_t half)
{
    if (!clock)
        return swd_scheduled(count, 0U, false, half);
    uint32_t value = 0U;
    for (unsigned offset = 0U; offset < count;) {
        const unsigned chunk = MIN(count - offset, clock->slots);
        value |= (clock->rx(0U, chunk) >> (32U - chunk)) << offset;
        offset += chunk;
    }
    return value;
}

static PROBER_DEBUG_RAMFUNC void swd_write_bits(const scan_clock_t *clock, uint32_t tx, unsigned count, uint32_t half)
{
    set_swdio(tx & 1U);
    if (!clock) {
        (void)swd_scheduled(count, tx, true, half);
        return;
    }
    const uint32_t transitions = (tx ^ (tx << 1U)) & ~1U;
    for (unsigned offset = 0U; offset < count;) {
        const unsigned chunk = MIN(count - offset, clock->slots);
        (void)clock->tx(transitions >> offset, chunk);
        offset += chunk;
    }
}

/* A block contains at most 32 clocks. Slow clocks can need several IRQ
 * slices within that block. Fixed clocks run it in one bounded slice. */
static inline ATTR_ALWAYS_INLINE bool swd_phase_block(const scan_clock_t *clock, unsigned period,
                                                      bool scheduled, unsigned count, bool drive, uint32_t tx,
                                                      uint32_t *result, uint32_t *irq)
{
    const unsigned limit = scheduled ? fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, period) : count;
    uint32_t value = 0U;
    for (unsigned offset = 0U; offset < count;) {
        const unsigned chunk = MIN(count - offset, limit);
        if (drive)
            swd_write_bits(clock, tx >> offset, chunk, period);
        else
            value |= swd_read_bits(clock, chunk, period) << offset;

        offset += chunk;
        if (scheduled && offset < count) {
            restore_global_irq(*irq);
            service_slow_wire();
            *irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
            if (!scan_active())
                return false;
        }
    }
    if (result)
        *result = value;
    return true;
}

/* Specialize interrupt scheduling at the timing layer. The protocol
 * phase, direction and framing rules below are shared. */
static inline ATTR_ALWAYS_INLINE bool swd_phase(const scan_clock_t *clock, unsigned period,
                                                bool scheduled, unsigned clocks, bool drive,
                                                uint32_t tx, uint32_t *capture, uint32_t *prefix)
{
    uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active()) {
        restore_global_irq(irq);
        return false;
    }
    if (drive != s_swd_driving) {
        if (drive)
            set_swdio(tx & 1U);
        hslink_swdio_drive(drive);
        s_swd_driving = drive;
        wait_until(read_csr(CSR_MCYCLE) + MAX(period, HSLINK_SWDIO_SETTLE_CYCLES));
    }

    /* Both generators use the same packet boundaries. Hand time back
     * only when the next block does not fit the current slow slice. */
    bool ok = true;
    const bool split_read = !drive && (prefix || clocks > 32U);
    if (!drive && prefix) {
        ok = swd_phase_block(clock, period, scheduled, 2U, false, 0U, prefix, &irq);
        clocks -= 2U;
    } else if (!drive && clocks > 32U) {
        ok = swd_phase_block(clock, period, scheduled, 32U, false, 0U, NULL, &irq);
        clocks -= 32U;
    }
    if (ok && scheduled && split_read) {
        restore_global_irq(irq);
        service_slow_wire();
        irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        ok = scan_active();
    }

    if (ok) {
        ok = swd_phase_block(clock, period, scheduled, MIN(clocks, 32U), drive, tx, capture, &irq);
        if (ok && drive && clocks > 32U) {
            if (scheduled) {
                restore_global_irq(irq);
                service_slow_wire();
                irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
                ok = scan_active();
            }
            if (ok)
                ok = swd_phase_block(clock, period, scheduled, clocks - 32U, true,
                                     __builtin_parity(tx), NULL, &irq);
        }
    }
    restore_global_irq(irq);
    return ok;
}


PROBER_DEBUG_RAMFUNC
bool swd_wire_phase(unsigned period, unsigned clocks, bool drive, uint32_t tx,
                    uint32_t *capture, uint32_t *prefix)
{
    if (!period)
        return false;
    const scan_clock_t *clock = s_swd_clock;
    return clock ? swd_phase(clock, period, false, clocks, drive, tx, capture, prefix) :
        swd_phase(NULL, period, true, clocks, drive, tx, capture, prefix);
}

bool probex_board_swd_prepare_clock(uint32_t hz)
{
    return probex_swd_rate_supported(hz) && clock_get_frequency(clock_cpu0) == PROBER_BOARD_CPU_CLOCK_HZ;
}

static bool swd_start(uint32_t hz, bool drive_data)
{
    if (!probex_board_swd_prepare_clock(hz))
        return false;
    const scan_clock_t *clock = fixed_clock(hz);
    const uint32_t half = probex_board_jtag_half_period_cycles(hz);
#if PROBEX_USE_SCAN_OVERLAY
    /* 8 MHz has a batch reader even though its ordinary phases are timed. */
    if (hz >= 8000000U && !scan_overlay_select_rate(SCAN_OVERLAY_SWD, half))
        return false;
#else
    if (!scan_overlay_select(SCAN_OVERLAY_HSLINK_SWD))
        return false;
#endif
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    if (!probex_board_two_wire_pins_acquire(drive_data))
#else
    if (!hslink_debug_pins_acquire(drive_data))
#endif
        return false;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    const bool active = scan_active();
    if (active) {
        s_swd_driving = drive_data;
        s_swd_clock = clock && clock->tx ? clock : NULL;
        s_swd_half = half;
        s_swd_hz = hz;
    }
    restore_global_irq(irq);
    return active;
}

bool probex_swd_start(uint32_t hz)
{
    return swd_start(hz, true);
}

bool probex_swd_start_sequence(uint32_t hz)
{
    return swd_start(hz, false);
}

void probex_swd_stop(void)
{
    if (s_swd_half) {
        s_swd_half = 0U;
        s_swd_hz = 0U;
        probex_board_debug_pins_release();
    }
}

void hslink_swd_finish_memory(void)
{
    if (!s_swd_half || !scan_active()) {
        probex_swd_stop();
        return;
    }

    s_swd_half = 0U;
    s_swd_hz = 0U;
    hslink_swd_park();
    probex_board_debug_pins_park();
}

bool probex_swd_sequence(unsigned bits, bool drive, uint64_t tx, uint64_t *rx)
{
    return s_swd_half && hslink_debug_check_voltage() &&
        swd_wire_sequence(s_swd_half, bits, drive, tx, rx);
}

static bool swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack, unsigned idle, unsigned attempts)
{
    *ack = SWD_NO_ACK;
    for (unsigned attempt = 0U; attempt < attempts; ++attempt) {
        if (!hslink_debug_check_voltage() || !swd_wire_packet(s_swd_half, request, data, ack, idle, false))
            return false;
        if (s_swd_half >= PROBER_BOARD_CPU_CLOCK_HZ / 1000000U)
            service_slow_wire();
        if (*ack != SWD_ACK_WAIT || (request & SWD_REQ_ORUN))
            return true;
    }
    return true;
}

enum {
    HSLINK_SWD_BAD_PARITY = 8U,
    HSLINK_SWD_TRANSPORT_ERROR = 256U,
};

extern unsigned hslink_swd_write_words_30(unsigned *remaining, uintptr_t buffer, unsigned transitions);
#define DECLARE_FIXED_WRITE_WORDS(mhz) \
    extern unsigned hslink_swd_write_words_##mhz(unsigned *remaining, uintptr_t buffer, unsigned transitions)
#ifdef PROBEX_AKALINK_LITE
DECLARE_FIXED_WRITE_WORDS(8);
#endif
DECLARE_FIXED_WRITE_WORDS(10);
DECLARE_FIXED_WRITE_WORDS(12);
DECLARE_FIXED_WRITE_WORDS(15);
DECLARE_FIXED_WRITE_WORDS(18);
DECLARE_FIXED_WRITE_WORDS(20);
#undef DECLARE_FIXED_WRITE_WORDS

static unsigned swd_header(unsigned request)
{
    return 0x81U | (request << 1U) | ((unsigned)__builtin_parity(request) << 5U);
}

extern unsigned hslink_swd_read_words_30(unsigned *remaining, uintptr_t buffer, unsigned transitions);
#define DECLARE_FIXED_READ_WORDS(mhz) \
    extern unsigned hslink_swd_read_words_##mhz(unsigned *remaining, uintptr_t buffer, unsigned transitions)
DECLARE_FIXED_READ_WORDS(8);
DECLARE_FIXED_READ_WORDS(10);
DECLARE_FIXED_READ_WORDS(12);
DECLARE_FIXED_READ_WORDS(15);
DECLARE_FIXED_READ_WORDS(18);
DECLARE_FIXED_READ_WORDS(20);
#undef DECLARE_FIXED_READ_WORDS
extern unsigned hslink_swd_read_words_scheduled(unsigned *remaining, uintptr_t buffer, unsigned header);

/* Timing primitives for the shared DRW read loop. Leave ACK decoding
 * at the ACK boundary, and leave data unpacking and parity to the loop. */
unsigned hslink_swd_batch_read_ack(unsigned header)
{
    uint32_t ack;
    if (!swd_wire_phase(s_swd_half, 8U, true, header, NULL, NULL) ||
        !swd_wire_phase(s_swd_half, 4U, false, 0U, &ack, NULL))
        return HSLINK_SWD_TRANSPORT_ERROR;
    return (ack >> 1U) & 7U;
}

uint64_t hslink_swd_batch_read_data(void)
{
    uint32_t tail, prefix;
    if (!swd_wire_phase(s_swd_half, 34U, false, 0U, &tail, &prefix))
        return UINT64_MAX;
    return ((uint64_t)prefix << 32U) | tail;
}

bool hslink_swd_batch_read_idle(void)
{
    if (!swd_wire_phase(s_swd_half, 1U, true, 0U, NULL, NULL))
        return false;
    if (s_swd_half >= PROBER_BOARD_CPU_CLOCK_HZ / 1000000U)
        service_slow_wire();
    return true;
}


static bool swd_fixed_words_slice(unsigned *remaining, uintptr_t buffer, unsigned transitions,
                                  unsigned hz, uint8_t *ack)
{
    *ack = SWD_NO_ACK;
    if (!hslink_debug_check_voltage())
        return false;

    unsigned (*kernel)(unsigned *, uintptr_t, unsigned);
    switch (hz) {
    case 8000000U: kernel = hslink_swd_read_words_8; break;
    case 10000000U: kernel = hslink_swd_read_words_10; break;
    case 12000000U: kernel = hslink_swd_read_words_12; break;
    case 15000000U: kernel = hslink_swd_read_words_15; break;
    case 18000000U: kernel = hslink_swd_read_words_18; break;
    case 20000000U: kernel = hslink_swd_read_words_20; break;
    default: return false;
    }

    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active()) {
        restore_global_irq(irq);
        return false;
    }
    *ack = (uint8_t)kernel(remaining, buffer, transitions);
    s_swd_driving = *remaining == 0U;
    restore_global_irq(irq);
    return true;
}

static bool swd_fixed_write_slice(unsigned *remaining, uintptr_t buffer, unsigned transitions,
                                   unsigned hz, uint8_t *ack)
{
    *ack = SWD_NO_ACK;
    if (!hslink_debug_check_voltage())
        return false;

    unsigned (*kernel)(unsigned *, uintptr_t, unsigned);
    switch (hz) {
#ifdef PROBEX_AKALINK_LITE
    case 8000000U: kernel = hslink_swd_write_words_8; break;
#endif
    case 10000000U: kernel = hslink_swd_write_words_10; break;
    case 12000000U: kernel = hslink_swd_write_words_12; break;
    case 15000000U: kernel = hslink_swd_write_words_15; break;
    case 18000000U: kernel = hslink_swd_write_words_18; break;
    case 20000000U: kernel = hslink_swd_write_words_20; break;
    default: return false;
    }

    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active()) {
        restore_global_irq(irq);
        return false;
    }
    *ack = (uint8_t)kernel(remaining, buffer, transitions);
    s_swd_driving = *remaining == 0U;
    restore_global_irq(irq);
    return true;
}

static bool swd_fixed_slice(unsigned *remaining, uintptr_t buffer, bool write, unsigned transitions,
                            uint8_t *ack)
{
    *ack = SWD_NO_ACK;
    if (!hslink_debug_check_voltage())
        return false;

    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active()) {
        restore_global_irq(irq);
        return false;
    }
    if (!s_swd_driving) {
        set_swdio(1U);
        hslink_swdio_direction(true);
        wait_until(read_csr(CSR_MCYCLE) + HSLINK_SWDIO_SETTLE_CYCLES);
    }
    *ack = write ? hslink_swd_write_words_30(remaining, buffer, transitions) :
        hslink_swd_read_words_30(remaining, buffer, transitions);
    s_swd_driving = *remaining == 0U;
    restore_global_irq(irq);
    return true;
}

#if defined(PROBEX_ENABLE_ARM_STRICT_DUMP) && PROBEX_ENABLE_ARM
extern bool hslink_swd_timed_read_20(uint32_t *word, unsigned transitions);

PROBER_DEBUG_RAMFUNC
bool probex_hpm_swd_timed_word(unsigned lane, uint32_t *word)
{
    /* The foreground maintains the electrical interlock. No retries or
     * transport setup run from the top-priority timer. */
    if (!s_swd_driving || !scan_active()) {
        return false;
    }
    /* Byte-packed transitions for AP reads at addresses 0, 4, 8 and 12. */
    const unsigned transitions = (0xa0d8f088U >> (lane * 8U)) & 0xffU;
    if (s_swd_clock->hz == 20000000U) {
        s_swd_driving = hslink_swd_timed_read_20(word, transitions);
        return s_swd_driving;
    }
    unsigned remaining = 1U;
    const unsigned ack = hslink_swd_read_words_30(&remaining, (uintptr_t)word, transitions);
    s_swd_driving = ack == SWD_ACK_OK;
    return s_swd_driving;
}

#ifdef PROBEX_ENABLE_ARM_PACED_RTT
PROBER_DEBUG_RAMFUNC
bool probex_hpm_swd_timed_transfer(unsigned request, uint32_t *word)
{
    uint8_t ack;
    /* RTT uses standalone DP/AP packets, with a turnaround at each phase. */
    return swd_wire_packet(6U, (uint8_t)request, word, &ack, 8U, false) && ack == SWD_ACK_OK;
}
#endif
#endif

static bool swd_fixed_recover(uint8_t request, uint32_t *data, uint8_t *ack)
{
    const bool read = (request & SWD_REQ_READ) != 0U;
    if (*ack == HSLINK_SWD_BAD_PARITY) {
        /* Report the ACK actually received even when the payload is bad. */
        *ack = SWD_ACK_OK;
        (void)swd_wire_phase(s_swd_half, 8U, true, 0U, NULL, NULL);
        return false;
    }
    if (*ack != SWD_ACK_WAIT && *ack != SWD_ACK_FAULT)
        return swd_wire_phase(s_swd_half, read ? 34U : 33U, false, 0U, NULL, NULL);
    if ((read && !swd_wire_phase(s_swd_half, 1U, false, 0U, NULL, NULL)) ||
        !swd_wire_phase(s_swd_half, 8U, true, 0U, NULL, NULL)) {
        return false;
    }
    return *ack == SWD_ACK_FAULT || swd_exchange(request, data, ack, 1U, SWD_MAX_ATTEMPTS - 1U);
}

#ifdef PROBEX_SWD_WINDOW_30
/* Reuse the qualified burst kernels for a single aligned BD or DP word.
 * Recover only the interrupted packet, never replay a completed selector. */
bool probex_swd_window_word(uint8_t request, uint32_t *data)
{
    const unsigned header = swd_header(request);
    const unsigned transitions = (header ^ (header << 1U)) & 0xfeU;
    unsigned remaining = 1U;
    uint8_t ack;
    const bool write = !(request & SWD_REQ_READ);
    if (s_swd_hz != 30000000U || !swd_fixed_slice(&remaining, (uintptr_t)data, write, transitions, &ack))
        return false;
    return !remaining || (swd_fixed_recover(request, data, &ack) && ack == SWD_ACK_OK);
}
#endif

bool probex_swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack)
{
    return swd_exchange(request, data, ack, 1U, SWD_MAX_ATTEMPTS);
}

static inline bool swd_batch_write_enabled(bool fixed, bool batch_rate)
{
#ifdef PROBEX_AKALINK_LITE
    return fixed || batch_rate;
#else
    return fixed || (batch_rate && s_swd_hz != 8000000U);
#endif
}

static bool hslink_swd_drw_burst(unsigned words, const uint8_t *write, uint8_t *read, bool fixed)
{
    uintptr_t buffer = (uintptr_t)(write ? write : read);
    const uint8_t request = write ? 0x0dU : 0x0fU;
    const unsigned header = swd_header(request);
    const unsigned transitions = (header ^ (header << 1U)) & 0xfeU;
    const bool batch_rate = s_swd_hz == 8000000U || s_swd_hz == 10000000U ||
        s_swd_hz == 12000000U || s_swd_hz == 15000000U || s_swd_hz == 18000000U ||
        s_swd_hz == 20000000U;
    const bool batch_read = !write && batch_rate;
    const bool batch_write = write && swd_batch_write_enabled(fixed, batch_rate);
    /* Use the fastest qualified slice for 30 MHz. At other frequencies
     * service voltage and USB at the wire-time budget or after one word. */
    const unsigned limit = fixed ? 24U :
        MAX(1U, MIN(24U, fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, s_swd_half) / 47U));
    uint32_t staging[24];
    while (words) {
        const unsigned count = MIN(words, limit);
        unsigned remaining = count;
        uint8_t ack;
        const bool unaligned = !write && (buffer & 1U) != 0U;
        const uintptr_t dest = unaligned ? (uintptr_t)staging : buffer;
        if (fixed) {
            if (!swd_fixed_slice(&remaining, dest, write != NULL, transitions, &ack))
                return false;
        } else if (batch_read) {
            if (!swd_fixed_words_slice(&remaining, dest, transitions, s_swd_hz, &ack))
                return false;
        } else if (batch_write) {
            if (!swd_fixed_write_slice(&remaining, dest, transitions, s_swd_hz, &ack))
                return false;
        } else {
            if (!hslink_debug_check_voltage())
                return false;
            const unsigned status = hslink_swd_read_words_scheduled(&remaining, dest, header);
            if (status == HSLINK_SWD_TRANSPORT_ERROR)
                return false;
            ack = (uint8_t)status;
        }

        const unsigned completed = count - remaining;
        if (unaligned)
            probex_memcpy((void *)buffer, staging, completed * 4U);
        buffer += completed * 4U;
        words -= completed;
        if (remaining) {
            uint32_t value = write ? probex_load_le32((const uint8_t *)buffer) : 0U;
            if (!swd_fixed_recover(request, &value, &ack) || ack != SWD_ACK_OK)
                return false;
            if (!write)
                probex_store_le32((uint8_t *)buffer, value);
            buffer += 4U;
            --words;
        }
    }
    return true;
}

bool probex_swd_mem_ap_burst(unsigned words, const uint8_t *write, uint8_t *read)
{
    if (words && !write && !read)
        return false;
    /* Single words also prime and drain the posted AP pipeline. Use the
     * regular packet path for these setup transactions. */
    const bool fixed = s_swd_hz == 30000000U;
    const bool batch_rate = s_swd_hz == 8000000U || s_swd_hz == 10000000U ||
        s_swd_hz == 12000000U || s_swd_hz == 15000000U || s_swd_hz == 18000000U ||
        s_swd_hz == 20000000U;
    const bool batch_read = !write && batch_rate;
    const bool batch_write = write && swd_batch_write_enabled(fixed, batch_rate);
    if (words > 1U && (fixed || batch_read || (batch_write && ((uintptr_t)write & 3U) == 0U)))
        return hslink_swd_drw_burst(words, write, read, fixed);
    for (unsigned i = 0U; i < words; ++i) {
        uint32_t data = write ? probex_load_le32(write + i * 4U) : 0U;
        uint8_t ack;
        if (!swd_exchange(write ? 0x0dU : 0x0fU, &data, &ack, 1U, SWD_MAX_ATTEMPTS) || ack != SWD_ACK_OK)
            return false;
        if (!write)
            probex_store_le32(read + i * 4U, data);
    }
    return true;
}

bool probex_swd_transfer(uint32_t hz, bool select_swd, uint8_t request, uint32_t *data, uint8_t *ack)
{
    *ack = SWD_NO_ACK;
    if (!probex_swd_start(hz))
        return false;
    bool ok = (!select_swd || swd_wire_select_sequence(s_swd_half)) && swd_exchange(request, data, ack, 8U, SWD_MAX_ATTEMPTS);
    /* Re-select only for DPIDR. AP requests may have side effects. */
    if (select_swd && (request & 15U) == SWD_REQ_READ && (!ok || *ack != SWD_ACK_OK) &&
        scan_active())
        ok = swd_wire_select_sequence(s_swd_half) && swd_exchange(request, data, ack, 8U, SWD_MAX_ATTEMPTS);
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (ok && *ack == SWD_ACK_OK) {
        hslink_swd_finish_memory();
    } else {
        probex_swd_stop();
    }
    restore_global_irq(irq);
    return ok;
}

bool probex_wire_jtag_prepare(uint32_t hz)
{
    if (!hslink_jtag_rate_supported(hz) || clock_get_frequency(clock_cpu0) != PROBER_BOARD_CPU_CLOCK_HZ)
        return false;
    const scan_clock_t *clock = fixed_clock(hz);
    const uint32_t half = probex_board_jtag_half_period_cycles(hz);
#if PROBEX_USE_SCAN_OVERLAY
    if (clock && !scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, half))
        return false;
#endif
    s_jtag_clock = clock;
    s_jtag_half = half;
    return true;
}

static inline ATTR_ALWAYS_INLINE unsigned jtag_slice_limit(void)
{
    return MIN(HSLINK_JTAG_SLICE_CLOCKS, fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, s_jtag_half));
}

static PROBER_DEBUG_RAMFUNC bool jtag_fgpio_deadline(const uint8_t *cycles, uint8_t *tdo, size_t count)
{
    const unsigned half = s_jtag_half;
    const unsigned limit = jtag_slice_limit();
    uint8_t packed = 0U;
    for (size_t bit = 0U; bit < count;) {
        const size_t end = MIN(count, bit + limit);
        if (!hslink_debug_check_voltage()) {
            return false;
        }
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!scan_active()) {
            restore_global_irq(irq);
            return false;
        }
        unsigned previous = ((DO_CLOCK.VALUE >> HSLINK_TDI_PIN) & 1U) |
            ((DO_A.VALUE >> (HSLINK_TMS_PIN - 1U)) & 2U);
        uint32_t edge = read_csr(CSR_MCYCLE);
        for (; bit < end; ++bit) {
            const unsigned next = (cycles[bit / 4U] >> (2U * (bit % 4U))) & 3U;
            const unsigned delta = previous ^ next;
            previous = next;
            DO_CLOCK.TOGGLE = (delta << HSLINK_TDI_PIN) & TDI;
            DO_A.TOGGLE = (delta << (HSLINK_TMS_PIN - 1U)) & TMS;
            edge += half;
            wait_until(edge);
            DO_CLOCK.SET = TCK;
            wait_until(edge + half / 2U);
            packed |= (uint8_t)(gpio_read_pin(HPM_FGPIO, PROBER_JTAG_TDO_PORT, HSLINK_TDO_PIN) << (bit % 8U));
            edge += half;
            wait_until(edge);
            DO_CLOCK.CLEAR = TCK;
            if (bit % 8U == 7U || bit + 1U == count) {
                tdo[bit / 8U] = packed;
                packed = 0U;
            }
        }
        restore_global_irq(irq);
        if (bit < count) {
            service_slow_wire();
        }
    }
    return true;
}

PROBER_DEBUG_RAMFUNC
static __attribute__((noinline))
bool jtag_fgpio_execute(const uint8_t *cycles, uint8_t *tdo, size_t count)
{
    if (!s_jtag_half)
        return false;
    if (!s_jtag_clock) {
        return jtag_fgpio_deadline(cycles, tdo, count);
    }
    while (count != 0U) {
        const unsigned limit = MIN(count, jtag_slice_limit() & ~7U);
        if (!hslink_debug_check_voltage())
            return false;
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
        /* The first transition is relative to the actual latch, including
         * levels left by a preceding repeat or short raw scan. */
        transitions[0] ^= ((DO_CLOCK.VALUE >> HSLINK_TDI_PIN) & 1U) |
            ((DO_A.VALUE >> (HSLINK_TMS_PIN - 1U)) & 2U);
        const scan_clock_t *clock = s_jtag_clock;
        /* A continuous 32-clock burst can corrupt the first IDCODE after
         * SWJ selection on PSoC 6. Pause TCK low between halfwords while
         * keeping the 30 MHz kernel and the packed DP/AP path unchanged. */
        const unsigned slots = s_arm_jtag && clock->hz == 30000000U ? 16U : clock->slots;
        for (unsigned offset = 0U; offset < limit; offset += slots) {
            const unsigned chunk = MIN(limit - offset, slots);
            const uint32_t samples = clock->jtag(transitions + offset, chunk) >> (32U - chunk);
            uint8_t *destination = tdo + offset / 8U;
            if (chunk == 32U) {
                probex_store_le32(destination, samples);
            } else {
                for (unsigned byte = 0U; byte < (chunk + 7U) / 8U; ++byte)
                    destination[byte] = (uint8_t)(samples >> (byte * 8U));
            }
        }
        restore_global_irq(irq);
        count -= limit;
        cycles += (limit + 3U) / 4U;
        tdo += (limit + 7U) / 8U;
    }
    return true;
}


PROBER_DEBUG_RAMFUNC bool probex_wire_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, uint32_t hz)
{
    (void)hz;
    return jtag_fgpio_execute(cycles, tdo, count);
}

PROBER_DEBUG_RAMFUNC bool hslink_jtag_repeat(bool tms, bool tdi, size_t count)
{
    if (!s_jtag_half || !count)
        return false;
    while (count != 0U) {
        if (!hslink_debug_check_voltage())
            return false;
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!scan_active()) {
            restore_global_irq(irq);
            return false;
        }
        set_swdio(tms);
        if (tdi)
            DO_CLOCK.SET = TDI;
        else
            DO_CLOCK.CLEAR = TDI;
        const unsigned limit = MIN(count, jtag_slice_limit());
        if (s_jtag_clock) {
            /* SWD TX shares its instruction RAM with the active JTAG image.
             * Hold both latches steady, including the kernel's lookahead. */
            const uint8_t unchanged[32U + 1U] = {0};
            const unsigned slots = s_jtag_clock->slots;
            for (unsigned remaining = limit; remaining != 0U;) {
                const unsigned chunk = MIN(remaining, slots);
                (void)s_jtag_clock->jtag(unchanged, chunk);
                remaining -= chunk;
            }
        } else {
            uint32_t edge = read_csr(CSR_MCYCLE);
            for (unsigned i = 0U; i < limit; ++i) {
                edge += s_jtag_half;
                wait_until(edge);
                DO_CLOCK.SET = TCK;
                edge += s_jtag_half;
                wait_until(edge);
                DO_CLOCK.CLEAR = TCK;
            }
        }
        restore_global_irq(irq);
        count -= limit;
        if (!s_jtag_clock && count != 0U) {
            service_slow_wire();
        }
    }
    return true;
}

/* Slower dividers use cycle deadlines for the packed frame. Keep TCK
 * low between IRQ slices and carry the wire position across each pause. */
static PROBER_DEBUG_RAMFUNC uint32_t jtag_timed_bits(uint32_t tdi, uint32_t tms, unsigned count, unsigned half)
{
    uint32_t captured = 0U;
    uint32_t edge = read_csr(CSR_MCYCLE);
    for (unsigned i = 0; i < count; ++i) {
        if (tdi & 1U)
            DO_CLOCK.SET = TDI;
        else
            DO_CLOCK.CLEAR = TDI;
        set_swdio(tms & 1U);
        wait_until(edge += half);
        DO_CLOCK.SET = TCK;
        wait_until(edge + half / 2U);
        captured |= ((HPM_FGPIO->DI[PROBER_JTAG_TDO_PORT].VALUE >> HSLINK_TDO_PIN) & 1U) << i;
        wait_until(edge += half);
        DO_CLOCK.CLEAR = TCK;
        tdi >>= 1U;
        tms >>= 1U;
    }
    return captured;
}

uint64_t hslink_timed_dmi(uint64_t request, uint32_t idle, unsigned period, const volatile bool *cjtag_active)
{
    uint64_t tdi = request << 3U;
    uint64_t tms = (UINT64_C(3) << 43U) | 1U;
    uint64_t captured = 0U;
    const unsigned clocks = 46U + MIN(idle, 18U);
    const unsigned budget = cjtag_active ? (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 64U :
                            fgpio_slice_cycles(PROBER_BOARD_CPU_CLOCK_HZ);
    const unsigned bits_per_slice = MIN(32U, MAX(1U, budget / ((cjtag_active ? 3U : 1U) * period)));
    idle -= clocks - 46U;
    unsigned pos = 0U;
    while (pos < clocks || idle != 0U) {
        const unsigned count = MIN(bits_per_slice, pos < clocks ? clocks - pos : idle);
        if (!hslink_debug_check_voltage())
            return 0U;
        const uint32_t irq = hslink_scan_irq_save();
        if (!scan_active() || (cjtag_active && !*cjtag_active)) {
            hslink_scan_irq_restore(irq);
            return 0U;
        }
        const uint32_t sample = cjtag_active ? hslink_cjtag_timed_bits_locked((uint32_t)tdi, (uint32_t)tms, count, period) :
                                              jtag_timed_bits((uint32_t)tdi, (uint32_t)tms, count, period / 2U);
        hslink_scan_irq_restore(irq);
        if (pos < clocks) {
            captured |= (uint64_t)sample << pos;
            tdi >>= count;
            tms >>= count;
            pos += count;
        } else {
            idle -= count;
        }
        if (period >= PROBER_BOARD_CPU_CLOCK_HZ / 500000U)
            service_slow_wire();
        probex_watchdog_progress();
    }
    return (UINT64_C(1) << 63U) | ((captured >> 3U) & ((UINT64_C(1) << 41U) - 1U));
}

static inline ATTR_ALWAYS_INLINE uint32_t spread_tdi(uint32_t bits)
{
    bits = (bits | (bits << 8U)) & 0x00ff00ffU;
    bits = (bits | (bits << 4U)) & 0x0f0f0f0fU;
    bits = (bits | (bits << 2U)) & 0x33333333U;
    return (bits | (bits << 1U)) & 0x55555555U;
}

#define ARM_DR_KERNELS(mhz, low, high) \
    extern uint64_t hslink_arm_jtag_##mhz##_35(uint32_t, uint32_t, uint32_t, uint32_t); \
    extern uint64_t hslink_arm_jtag_##mhz##_36(uint32_t, uint32_t, uint32_t, uint32_t);
HSLINK_JTAG_FIXED_CLOCKS(ARM_DR_KERNELS)
#undef ARM_DR_KERNELS

static inline ATTR_ALWAYS_INLINE dmi_kernel_t arm_jtag_dr_kernel(unsigned width)
{
    switch (s_jtag_half) {
#define ARM_DR_SELECT(mhz, low, high) case low: return width == 36U ? hslink_arm_jtag_##mhz##_36 : hslink_arm_jtag_##mhz##_35;
        HSLINK_JTAG_FIXED_CLOCKS(ARM_DR_SELECT)
#undef ARM_DR_SELECT
    default:
        return NULL;
    }
}

/* Use the established TDO aperture for the slower dividers. Each call
 * shifts the complete frame directly from two packed words. */
static inline ATTR_ALWAYS_INLINE uint64_t arm_jtag_timed_dr(uint64_t tdi, unsigned width, unsigned idle)
{
    const uint32_t tms_tail = 3U << (width - 30U);
    const uint32_t low = jtag_timed_bits((uint32_t)tdi, 1U, 32U, s_jtag_half);
    const uint32_t high = jtag_timed_bits((uint32_t)(tdi >> 32U), tms_tail, width - 27U, s_jtag_half);
    if (idle != 0U) {
        jtag_timed_bits(0U, 0U, idle, s_jtag_half);
    }
    return (((uint64_t)low | ((uint64_t)high << 32U)) >> 3U) & ((UINT64_C(1) << width) - 1U);
}

static inline ATTR_ALWAYS_INLINE bool arm_jtag_packed_dr_enabled(void)
{
    /* Below 4 MHz the generic DR scan can yield midway through a frame. */
    return s_jtag_half != 0U && s_jtag_half <= PROBER_BOARD_CPU_CLOCK_HZ / 8000000U
        ;
}

/* A complete DR frame from Idle. Three entry clocks, then the data bits
 * and two exit clocks. The final DR clock and Update clock carry TMS=1. */
static PROBER_DEBUG_RAMFUNC bool jtag_dr_frame(uint64_t request, unsigned width, uint32_t idle, uint64_t *response)
{
    const uint64_t tdi = request << 3U;
    /* A direct frame clocks idle in a counted loop. Only the generic
     * symbol buffer below is limited to 18 inline idle clocks. */
    const bool arm_packed = width != 41U && arm_jtag_packed_dr_enabled();
    if ((width == 41U || arm_packed)
    ) {
        if (!arm_packed && !s_jtag_clock) {
            if (!s_jtag_half)
                return false;
            const uint64_t sample = hslink_timed_dmi(request, idle, 2U * s_jtag_half, NULL);
            *response = sample & ~(UINT64_C(1) << 63U);
            return sample >> 63U;
        }
        const dmi_kernel_t scan = arm_packed ? arm_jtag_dr_kernel(width) : s_jtag_clock->dmi;
        if (!scan && !arm_packed)
            return false;
        /* The timed kernel uses a 32-bit sample word for each phase. */
        const unsigned max_clocks = scan ? HSLINK_JTAG_SLICE_CLOCKS : jtag_slice_limit();
        const unsigned inline_idle = MIN(idle, MIN(max_clocks - width - 5U, scan ? idle : 32U));
        if (!hslink_debug_check_voltage())
            return false;
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!scan_active()) {
            restore_global_irq(irq);
            return false;
        }
        if (scan) {
            const uint32_t current_tdi = (DO_CLOCK.VALUE >> HSLINK_TDI_PIN) & 1U;
            const uint32_t tms_toggle = (DO_A.VALUE & TMS) != 0U ? 0U : TMS;
            const uint64_t transitions = tdi ^ ((tdi << 1U) | current_tdi);
            *response = scan((uint32_t)transitions, (uint32_t)(transitions >> 32U), tms_toggle, inline_idle);
        } else {
            *response = arm_jtag_timed_dr(tdi, width, inline_idle);
        }
        restore_global_irq(irq);
        return idle == inline_idle || hslink_jtag_repeat(false, false, idle - inline_idle);
    }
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
        (idle > inline_idle && !hslink_jtag_repeat(false, false, idle - inline_idle)))
        return false;
    const uint64_t sampled = (uint64_t)probex_load_le32(raw) |
        ((uint64_t)probex_load_le32(raw + 4U) << 32U);
    *response = (sampled >> 3U) & ((UINT64_C(1) << width) - 1U);
    return true;
}

PROBER_DEBUG_RAMFUNC bool hslink_jtag_dmi_full(const uint8_t request[6], uint8_t response[6], uint32_t idle)
{
    const uint64_t wire = (uint64_t)probex_load_le32(request) |
        ((uint64_t)request[4] << 32U) | ((uint64_t)(request[5] & 1U) << 40U);
    uint64_t captured;
    if (!jtag_dr_frame(wire, 41U, idle, &captured))
        return false;
    probex_store_le32(response, (uint32_t)captured);
    response[4] = (uint8_t)(captured >> 32U);
    response[5] = (uint8_t)(captured >> 40U);
    return true;
}

static PROBER_DEBUG_RAMFUNC uint64_t jtag_dmi_data(uint32_t low, uint32_t high, uint32_t idle)
{
    uint64_t response;
    const uint64_t request = ((uint64_t)(high & 0x1ffU) << 32U) | low;
    if (!jtag_dr_frame(request, 41U, idle, &response))
        return 0U;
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
    if (!result)
        return false;
    *response = (uint8_t)(result & 3U);
    return true;
}

static uint32_t jtag_dmi_status_word(const uint8_t *data, uint32_t high, uint32_t idle)
{
    const uint32_t value = probex_load_le32(data);
    return jtag_dmi_status(2U | (value << 2U), high | (value >> 30U), idle);
}

static uint64_t jtag_chunk(uint32_t *words, size_t count, uint32_t high, uint32_t idle, bool write)
{
    /* Every frame starts and finishes with both data outputs low. */
    DO_CLOCK.CLEAR = TDI;
    DO_A.CLEAR = TMS;
    /* Three TAP entry bits precede the two-bit DMI op and the data. */
    const uint32_t address = (high & 0x1ffU) << 3U;
    const dmi_kernel_t scan = s_jtag_clock->dmi;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t value = write ? words[i] : 0U;
        const uint32_t low_tdi = write ? (value << 5U) | 16U : 8U;
        const uint32_t high_tdi = address | (value >> 27U);
        const uint64_t response = scan(low_tdi ^ (low_tdi << 1U),
            high_tdi ^ ((high_tdi << 1U) | (low_tdi >> 31U)), TMS, idle);
        if ((response & 3U) != 0U)
            return ((response & 3U) << 32U) | i;
        if (!write)
            words[i] = (uint32_t)(response >> 2U);
    }
    return count;
}

uint64_t hslink_dmi_burst(const uint8_t *write, uint8_t *read, size_t count, uint32_t high, uint32_t idle,
                          const debug_transport_dmi_stream_t *stream, const _Atomic uint32_t *abort_generation,
                          uint32_t epoch, const volatile bool *cjtag_active, uint32_t cjtag_period)
{
    static uint32_t last_cdc_poll;
    const uint32_t cdc_poll_cycles = PROBER_BOARD_CPU_CLOCK_HZ / 8000U;
    /* Limit wire time per IRQ-off group to 64 us, including requested idle. */
    const unsigned max_frames = cjtag_active ? MIN(8U, ((PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 64U) / (3U * cjtag_period * (46U + idle))) :
        MIN(16U, (s_jtag_clock->hz / 1000000U) * FGPIO_IRQ_SLICE_US / (46U + idle));
    size_t done = 0U;
    while (done < count) {
        /* OScan1 takes three physical clocks per bit. Keep USB interrupt
         * latency bounded and poll the voltage between groups. */
        uint32_t words[16];
        const size_t frames = MIN(count - done, max_frames);
        if (write)
            memcpy(words, write + done * 4U, frames * sizeof(*words));
        if (!hslink_debug_check_voltage())
            return (4ULL << 32U) | done;
        const uint32_t irq = hslink_scan_irq_save();
        if (!scan_active() || (cjtag_active && !*cjtag_active) ||
            !debug_transport_dmi_stream_bound_guard_fast_inline(stream) ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch)) {
            hslink_scan_irq_restore(irq);
            return (4ULL << 32U) | done;
        }
        const uint64_t result = cjtag_active ? hslink_cjtag_chunk_locked(words, frames, high, idle, write != NULL, cjtag_period) :
                                               jtag_chunk(words, frames, high, idle, write != NULL);
        hslink_scan_irq_restore(irq);
        const uint32_t passed = (uint32_t)result;
        if (read)
            memcpy(read + done * 4U, words, passed * sizeof(*words));
        done += passed;
        const uint32_t status = (uint32_t)(result >> 32U);
        if (status != 0U)
            return ((uint64_t)status << 32U) | done;
        if (cjtag_active && cdc_uart_bridge_is_open()) {
            const uint32_t now = read_csr(CSR_MCYCLE);
            if (now - last_cdc_poll >= cdc_poll_cycles && !probex_usb_protocol_reset_pending()) {
                last_cdc_poll = now;
                /* The tail TDO is captured. Service the endpoints with TCKC low
                 * while this request retains ownership of the TAP. */
                probex_usb_poll_during_transfer();
                probex_hpm_cdc_uart_poll_during_transfer();
            }
        }
    }
    return done;
}

static uint64_t jtag_dmi_burst(const uint8_t *write, uint8_t *read, size_t count, uint32_t high, uint32_t idle,
                               const debug_transport_dmi_stream_t *stream, const _Atomic uint32_t *abort_generation,
                               uint32_t epoch)
{
    size_t done = 0U;
    if (done == count)
        return done;
    if (s_jtag_clock && idle <= 18U
    ) {
        const uint64_t tail = hslink_dmi_burst(write, read ? read + 4U * done : NULL, count - done, high, idle,
                                              stream, abort_generation, epoch, NULL, 0U);
        return (tail & (UINT64_MAX << 32U)) | (done + (uint32_t)tail);
    }

    for (size_t i = done; i < count; ++i) {
        if (!debug_transport_dmi_stream_bound_guard_fast_inline(stream) ||
            (abort_generation && atomic_load_explicit(abort_generation, memory_order_acquire) != epoch))
            return (4ULL << 32U) | i;
        const uint64_t response = write ? jtag_dmi_status_word(write + 4U * i, high, idle) : jtag_dmi_data(1U, high, idle);
        if (response == 0U || (response & 3U) != 0U)
            return ((response == 0U ? 4ULL : response & 3U) << 32U) | i;
        if (read)
            probex_store_le32(read + 4U * i, (uint32_t)(response >> 2U));
    }
    return count;
}

PROBER_DEBUG_RAMFUNC
bool probex_hpm_paced_jtag_active(void)
{
    return hslink_debug_active();
}

PROBER_DEBUG_RAMFUNC
bool probex_hpm_paced_jtag_voltage_safe(void)
{
    return hslink_debug_check_voltage();
}

static probex_status_t paced_stream_start(const debug_transport_dmi_stream_t *stream, uint32_t idle,
                                         uint32_t address, uint32_t period_us, uint32_t total, uint16_t frame)
{
    const debug_transport_status_t transport = debug_transport_get_status();
    if (transport.type == DEBUG_TRANSPORT_CJTAG_GPIO)
        return jtag_paced_cjtag_stream_start(stream, transport.clock_hz, idle, address, period_us, total, frame);
    if (!s_jtag_clock || !s_jtag_clock->dmi)
        return PROBER_STATUS_UNAVAILABLE;
    const uint32_t scan_us = (uint32_t)(((46U + idle) * 1000000ULL + s_jtag_clock->hz - 1U) / s_jtag_clock->hz);
    if (period_us < scan_us + (s_jtag_clock->hz == 30000000U ? 2U : 3U))
        return PROBER_STATUS_UNAVAILABLE;
    return jtag_paced_stream_start(stream, s_jtag_clock->dmi, idle, address, period_us, total, frame);
}

const probex_paced_stream_t hslink_paced_stream = {
    .slot_bytes = PROBEX_PACED_SLOT_BYTES,
    .start_word = paced_stream_start,
    .start_set = jtag_paced_set_start,
    .rt_source = {jtag_paced_poll, jtag_paced_runway_cycles},
    .ready = jtag_paced_stream_ready,
    .take = jtag_paced_stream_take,
    .stop = jtag_paced_stream_stop,
};

/* Re-read one fixed address with SBREADONDATA. Before reading the final
 * word, verify that autonomous reads are off so even MMIO sees count reads. */
static PROBER_FUNCTION_OPTIMIZE_O3 uint32_t jtag_periodic_fixed_word(
    const debug_transport_dmi_stream_t *stream, dmi_kernel_t scan, uint32_t address,
    uint8_t *records, uint32_t stride, uint16_t count, uint32_t idle, uint32_t period_cycles, bool *late)
{
    enum { SBCS = 0x38U, SBADDRESS0 = 0x39U, SBDATA0 = 0x3cU };
    const uint32_t access32 = 2U << SBCS_SBACCESS_SHIFT;
    const uint32_t initial = access32 | SBCS_SBREADONADDR;
    const uint32_t config = initial | SBCS_SBREADONDATA;
    const uint32_t mask = (7U << SBCS_SBACCESS_SHIFT) | SBCS_AUTONOMOUS_MASK |
                          SBCS_SBBUSY | SBCS_SBBUSYERROR | SBCS_SBERROR_MASK;
    const unsigned slice_limit = MIN(32U, s_jtag_clock->hz / 1000000U * FGPIO_IRQ_SLICE_US / (46U + idle));
    uint32_t irq;
    uint32_t issued = 0U;
    uint64_t response = 0U;
    uint8_t *destination = records;

    if (!jtag_sample_slice_begin(stream, &irq, period_cycles != 0U))
        return 1U << 16U;
    response = jtag_sample_write(scan, SBCS, config, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    response = jtag_sample_read(scan, SBCS, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    response = scan(0U, 0U, TMS, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    const uint32_t configured = (uint32_t)(response >> 2U) & mask;
    if (configured != config) {
        restore_global_irq(irq);
        /* An SBA that ignores SBREADONDATA is still in read-on-address mode. */
        return configured == initial ? UINT32_MAX : 1U << 16U;
    }
    if (period_cycles != 0U) {
        restore_global_irq(irq);
        const uint32_t status = jtag_paced_capture(stream, scan, address, records, stride, count, idle, late);
        if (status != 0U)
            return status;
        issued = count - 1U;
        destination += (count - 2U) * stride;
    } else {
        probex_store_le64(records, probex_pal_cycles_now());
        response = jtag_sample_write(scan, SBADDRESS0, address, idle);
        if ((response & 3U) != 0U)
            goto dmi_error;
        restore_global_irq(irq);
    }

    while (issued + 1U < count) {
        if (!jtag_sample_slice_begin(stream, &irq, false))
            return (1U << 16U) | issued;
        const unsigned slice = MIN(count - 1U - issued, slice_limit);
        for (unsigned i = 0U; i < slice; ++i) {
            records += stride;
            probex_store_le64(records, probex_pal_cycles_now());
            response = jtag_sample_read(scan, SBDATA0, idle);
            if ((response & 3U) != 0U)
                goto dmi_error;
            if (issued != 0U) {
                probex_store_le32(destination + 8U, (uint32_t)(response >> 2U));
                destination += stride;
            }
            ++issued;
        }
        restore_global_irq(irq);
    }

    if (!jtag_sample_slice_begin(stream, &irq, period_cycles != 0U))
        return (1U << 16U) | issued;
    response = jtag_sample_write(scan, SBCS, access32, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    probex_store_le32(destination + 8U, (uint32_t)(response >> 2U));
    response = jtag_sample_read(scan, SBCS, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    response = scan(0U, 0U, TMS, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    if (((uint32_t)(response >> 2U) & mask) != access32) {
        restore_global_irq(irq);
        return (1U << 16U) | issued;
    }
    response = jtag_sample_read(scan, SBDATA0, idle);
    if ((response & 3U) != 0U)
        goto dmi_error;
    restore_global_irq(irq);
    return count;

dmi_error:
    restore_global_irq(irq);
    return (1U << 17U) | (((uint32_t)response & 3U) << 18U) | issued;
}

/* Read-on-address SBA needs one SBADDRESS0 write and one SBDATA0 read.
 * The next write returns the preceding word. The DTM caller drains the
 * final pending read after the batch. */
/* Keep the batch dispatcher in XIP. The calibrated scan kernels stay in ILM. */
static PROBER_FUNCTION_OPTIMIZE_O3 uint32_t jtag_periodic_batch(
    const debug_transport_dmi_stream_t *stream, const debug_dmi_sample_region_t *regions,
    uint8_t region_count, uint16_t words, uint8_t width, uint8_t *records, uint32_t stride,
    uint16_t count, uint32_t idle, uint32_t period_cycles, bool *late)
{
    if (period_cycles == 0U && region_count == 1U && width == 4U && words > 1U) {
        const uint32_t result = debug_dmi_sample_contiguous(stream, regions[0].address, words, records,
                                                           stride, count, idle, NULL);
        if (result != UINT32_MAX)
            return result;
    }
    if (!s_jtag_clock || !s_jtag_clock->dmi || idle > 18U)
        return UINT32_MAX;

    const dmi_kernel_t scan = s_jtag_clock->dmi;
    if (period_cycles != 0U) {
        if (s_jtag_clock->hz != 30000000U || period_cycles != PROBER_BOARD_CPU_CLOCK_HZ / 200000U ||
            region_count != 1U || words != 1U || width != 4U || count < 2U || late == NULL)
            return UINT32_MAX;
        return jtag_periodic_fixed_word(stream, scan, regions[0].address, records, stride, count,
                                        idle, period_cycles, late);
    }
    if (region_count == 1U && words == 1U && width == 4U && count > 1U) {
        const uint32_t result = jtag_periodic_fixed_word(stream, scan, regions[0].address,
                                                        records, stride, count, idle, 0U, NULL);
        if (result != UINT32_MAX)
            return result;
    }
    const unsigned pairs_per_slice = MIN(16U, s_jtag_clock->hz / 1000000U * FGPIO_IRQ_SLICE_US / (2U * (46U + idle)));
    uint32_t complete = 0U;
    uint8_t *previous = NULL;
    uint16_t sample = 0U;
    uint8_t region = 0U;
    uint16_t word = 0U;
    uint8_t *destination = records + 8U;
    const uint32_t pairs = (uint32_t)words * count;
    while (complete < pairs) {
        uint32_t irq;
        if (!jtag_sample_slice_begin(stream, &irq, false))
            return (1U << 16U) | complete;
        const unsigned slice = MIN(pairs - complete, pairs_per_slice);
        for (unsigned i = 0; i < slice; ++i) {
            if (region == 0U && word == 0U)
                probex_store_le64(records, probex_pal_cycles_now());
            const uint32_t address = regions[region].address + (uint32_t)word * width;
            const uint64_t data = jtag_sample_write(scan, 0x39U, address, idle);
            const uint32_t first_ack = (uint32_t)data & 3U;
            if (first_ack != 0U) {
                restore_global_irq(irq);
                return (first_ack << 18U) | complete;
            }
            const uint32_t second_ack = (uint32_t)jtag_sample_read(scan, 0x3cU, idle) & 3U;
            if (second_ack != 0U) {
                restore_global_irq(irq);
                return (1U << 17U) | (second_ack << 18U) | complete;
            }
            if (previous != NULL)
                debug_dmi_sample_store(previous, width, (uint32_t)(data >> 2U));
            previous = destination;
            destination += width;
            ++complete;
            if (++word == regions[region].words) {
                word = 0U;
                if (++region == region_count) {
                    region = 0U;
                    if (++sample != count) {
                        records += stride;
                        destination = records + 8U;
                    }
                }
            }
        }
        restore_global_irq(irq);
    }
    return complete;
}

bool hslink_jtag_bind_dmi(jtag_dmi_stream_backend_t *backend)
{
    if (s_arm_jtag)
        return false;
    *backend = (jtag_dmi_stream_backend_t){
        .scan_data = hslink_jtag_dmi_full,
        .scan_status = jtag_dmi_status_bytes,
        .scan_data_packed = jtag_dmi_data,
        .scan_status_packed = jtag_dmi_status,
        .scan_status_packed_word = jtag_dmi_status_word,
        .burst = jtag_dmi_burst,
        .periodic_batch = jtag_periodic_batch,
    };
    return true;
}

bool probex_wire_arm_jtag_start(uint32_t hz)
{
    if (!probex_wire_jtag_prepare(hz) || !probex_board_debug_pins_acquire(hz))
        return false;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    const bool active = scan_active();
    s_arm_jtag = active;
    restore_global_irq(irq);
    return active;
}

bool probex_wire_arm_jtag_active(void)
{
    return s_arm_jtag;
}

void probex_wire_arm_jtag_stop(void)
{
    s_arm_jtag = false;
}

#ifdef PROBEX_ARM_FAST_IR
PROBER_DEBUG_RAMFUNC
bool probex_arm_jtag_fast_ir_available(void)
{
    return s_arm_jtag && s_jtag_half == 6U;
}

/* Nine IR bits in slots 5..13. Toggle TMS at 1, 3, 13 and 15
 * to leave Idle, enter Shift-IR, exit and return to Idle. */
PROBER_DEBUG_RAMFUNC
bool probex_arm_jtag_fast_ir(unsigned bits)
{
    /* DPACC (1010) and APACC (1011), LSB first, followed by five
     * BYPASS ones. Only the first rising TDI edge differs. The scan
     * owner patches the initial levels with interrupts masked. */
    static uint32_t masks[34] = {
        [3] = TMS, [7] = TMS, [14] = TDI, [16] = TDI,
        [27] = TMS, [28] = TDI, [31] = TMS,
    };
    if (!hslink_debug_check_voltage())
        return false;
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    if (!scan_active() || !probex_arm_jtag_fast_ir_available()) {
        restore_global_irq(irq);
        return false;
    }
    masks[10] = (bits & 1U) ? TDI : 0U;
    masks[12] = (bits & 1U) ? 0U : TDI;
    masks[0] = DO_CLOCK.VALUE & TDI;
    masks[1] = DO_A.VALUE & TMS;
    (void)hslink_jtag_masks_30(masks, 16U);
    restore_global_irq(irq);
    return true;
}
#endif

PROBER_DEBUG_RAMFUNC
bool probex_arm_jtag_scan(uint64_t request, bool bypass, bool capture, uint64_t *response)
{
    if (!s_arm_jtag || !jtag_dr_frame(request, bypass ? 36U : 35U, 4U, response))
        return false;
    *response &= capture ? (UINT64_C(1) << 35U) - 1U : 7U;
    return true;
}

typedef unsigned (*arm_drw_kernel_t)(const uint32_t *, uint32_t *, unsigned, unsigned, unsigned);

#define ARM_DRW_DECLARE(mhz, low, high) \
    extern unsigned hslink_arm_drw_##mhz##_35(const uint32_t *, uint32_t *, unsigned, unsigned, unsigned); \
    extern unsigned hslink_arm_drw_##mhz##_36(const uint32_t *, uint32_t *, unsigned, unsigned, unsigned);
HSLINK_JTAG_SCAN_CLOCKS(ARM_DRW_DECLARE)
#ifdef PROBEX_AKALINK_LITE
    ARM_DRW_DECLARE(30, 6, 6)
#endif
#undef ARM_DRW_DECLARE

static inline ATTR_ALWAYS_INLINE arm_drw_kernel_t arm_drw_kernel(unsigned width)
{
    switch (s_jtag_half) {
#define ARM_DRW_SELECT(mhz, low, high) case low: return width == 36U ? hslink_arm_drw_##mhz##_36 : hslink_arm_drw_##mhz##_35;
        HSLINK_JTAG_SCAN_CLOCKS(ARM_DRW_SELECT)
#ifdef PROBEX_AKALINK_LITE
    ARM_DRW_SELECT(30, 6, 6)
#endif
#undef ARM_DRW_SELECT
    default:
        return NULL;
    }
}

static PROBER_DEBUG_RAMFUNC unsigned arm_jtag_mem_batch_packed(unsigned width, unsigned words, const uint8_t *write,
                                                          uint8_t *read, unsigned idle, uint8_t *ack)
{
    const dmi_kernel_t scan = arm_jtag_dr_kernel(width);
    const arm_drw_kernel_t burst = arm_drw_kernel(width);
    const unsigned clocks = fgpio_slice_clocks(PROBER_BOARD_CPU_CLOCK_HZ, s_jtag_half);
    const unsigned limit = MAX(1U, MIN(32U, clocks / (width + 5U + idle)));
    unsigned done = 0U;
    while (done < words) {
        const unsigned count = MIN(words - done, limit);
        uint32_t input[33], output[32];
        if (burst) {
            if (write) {
                probex_memcpy(input, write + 4U * done, 4U * count);
            }
            /* The kernel prepares one word ahead, even on the final frame. */
            input[write ? count : 0U] = 0U;
        }
        if (!hslink_debug_check_voltage()) {
            *ack = 0U;
            break;
        }
        const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
        if (!s_arm_jtag || !scan_active()) {
            restore_global_irq(irq);
            *ack = 0U;
            break;
        }
        DO_A.CLEAR = TMS;
        DO_CLOCK.CLEAR = TDI;
        if (burst) {
            const unsigned result = burst(input, output, count, idle, write ? 4U : 0U);
            restore_global_irq(irq);
            const unsigned accepted = count - (result >> 3U);
            const unsigned skip = done == 0U;
            if (read && accepted > skip) {
                probex_memcpy(read + 4U * (done + skip - 1U), output + skip, 4U * (accepted - skip));
            }
            *ack = result & 7U;
            done += accepted;
            if (accepted != count) {
                break;
            }
            continue;
        }
        const unsigned end = done + count;
        for (; done < end; ++done) {
            const uint64_t request = write ? ((uint64_t)probex_load_le32(write + 4U * done) << 3U) | 6U : 7U;
            const uint64_t data = request << 3U;
            uint64_t response;
            if (scan) {
                const uint64_t transitions = data ^ (data << 1U);
                response = scan((uint32_t)transitions, (uint32_t)(transitions >> 32U), TMS, idle);
            } else {
                response = arm_jtag_timed_dr(data, width, idle);
            }
            *ack = (uint8_t)(response & 7U);
            if (*ack != 2U) {
                break;
            }
            /* The first response is for the preceding TAR write. */
            if (read && done != 0U) {
                probex_store_le32(read + 4U * (done - 1U), (uint32_t)(response >> 3U));
            }
        }
        restore_global_irq(irq);
        if (done != end) {
            break;
        }
    }
    return done;
}

unsigned probex_wire_arm_jtag_mem_batch(bool bypass, unsigned words, const uint8_t *write, uint8_t *read,
                                 unsigned extra_idle, uint8_t *ack)
{
    const unsigned idle = (s_jtag_half <= 9U ? 6U : 4U) + extra_idle;
    const unsigned width = bypass ? 36U : 35U;
    if (arm_jtag_packed_dr_enabled() &&
        idle <= (s_jtag_half >= 36U ? 18U : HSLINK_JTAG_SLICE_CLOCKS - 41U)) {
        return arm_jtag_mem_batch_packed(width, words, write, read, idle, ack);
    }
    for (unsigned i = 0U; i < words; ++i) {
        const uint64_t request = write ? ((uint64_t)probex_load_le32(write + 4U * i) << 3U) | 6U : 7U;
        uint64_t response;
        if (!s_arm_jtag || !jtag_dr_frame(request, width, 4U + extra_idle, &response)) {
            *ack = 0U;
            return i;
        }
        *ack = (uint8_t)(response & 7U);
        if (*ack != 2U)
            return i;
        if (read && i != 0U)
            probex_store_le32(read + 4U * (i - 1U), (uint32_t)(response >> 3U));
    }
    return words;
}

void probex_wire_emergency_disable(void)
{
    s_swd_half = 0U;
    s_arm_jtag = false;
}
