/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_FGPIO_INTERNAL_H
#define PROBEX_FGPIO_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef PROBEX_HSLINK_WCH
#include "board_pins.h"
#else
#include "board_pins_evk.h"
#endif
#include "debug_transport_stream.h"
#include "fgpio_timing.h"
#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "jtag_tap.h"
#include "lite_debug_clocks.h"
#include "probex_layout.h"
#include "probex_memory.h"
#include "probex_protocol.h"
#include "probex_usb.h"
#include "probex_watchdog.h"
#include "scan_overlay.h"
#include "swd_wire.h"
#include "wch_rvswd.h"
#include "wch_sdi.h"

#define FGPIO_DEBUG_CLOCK (1U << PROBER_JTAG_TCK_PIN)
#define FGPIO_DEBUG_DATA  (1U << PROBER_JTAG_TMS_PIN)
#define FGPIO_JTAG_TDI    (1U << PROBER_JTAG_TDI_PIN)
#define FGPIO_JTAG_TDO    (1U << PROBER_JTAG_TDO_PIN)
#define FGPIO_DEBUG_GPIO  PROBER_JTAG_GPIO_CTRL
#define FGPIO_DEBUG_DO    FGPIO_DEBUG_GPIO->DO[GPIO_DO_GPIOA]
#define FGPIO_DEBUG_OE    FGPIO_DEBUG_GPIO->OE[GPIO_DO_GPIOA]
#define FGPIO_CLOCK_DO    FGPIO_DEBUG_GPIO->DO[PROBER_JTAG_TCK_PORT]

typedef enum {
    fgpio_debug_idle = 0,
    fgpio_debug_swd,
    fgpio_debug_jtag,
    fgpio_debug_sdi,
    fgpio_debug_rvswd,
} fgpio_debug_owner_t;

extern volatile fgpio_debug_owner_t g_fgpio_debug_owner;
extern uint32_t g_fgpio_debug_ticks;
extern uint32_t g_fgpio_lite_jtag_ticks;
extern const uint32_t g_fgpio_swd_mask4[16];

static inline ATTR_ALWAYS_INLINE uint32_t probex_mcycle(void)
{
    return read_csr(CSR_MCYCLE);
}

static inline ATTR_ALWAYS_INLINE void fgpio_wait(uint32_t deadline)
{
    while ((int32_t)(probex_mcycle() - deadline) < 0) {
    }
}

static inline ATTR_ALWAYS_INLINE void fgpio_data(bool high)
{
    if (high) {
        FGPIO_DEBUG_DO.SET = FGPIO_DEBUG_DATA;
    } else {
        FGPIO_DEBUG_DO.CLEAR = FGPIO_DEBUG_DATA;
    }
}

static inline ATTR_ALWAYS_INLINE unsigned fgpio_sample(void)
{
    return gpio_read_pin(FGPIO_DEBUG_GPIO, GPIO_DI_GPIOA, PROBER_JTAG_TMS_PIN);
}

static inline ATTR_ALWAYS_INLINE bool fgpio_wch_active(fgpio_debug_owner_t owner)
{
#ifdef PROBEX_HSLINK_WCH
    if (!hslink_debug_active())
        return false;
#endif
    return g_fgpio_debug_owner == owner && !probex_usb_protocol_reset_pending();
}

static inline ATTR_ALWAYS_INLINE bool fgpio_wch_check_voltage(void)
{
#ifdef PROBEX_HSLINK_WCH
    return hslink_debug_check_voltage();
#else
    return true;
#endif
}

static inline ATTR_ALWAYS_INLINE void fgpio_sdi_release_line(bool release)
{
#ifdef PROBEX_HSLINK_WCH
    /* PA29's output latch is low before taking ownership of each SDI slot. */
    hslink_swdio_direction(!release);
#else
    fgpio_data(release);
#endif
}

static inline ATTR_ALWAYS_INLINE void fgpio_rvswd_drive(bool drive)
{
#ifdef PROBEX_HSLINK_WCH
    hslink_swdio_direction(drive);
#else
    if (drive)
        FGPIO_DEBUG_OE.SET = FGPIO_DEBUG_DATA;
    else
        FGPIO_DEBUG_OE.CLEAR = FGPIO_DEBUG_DATA;
#endif
}

static inline ATTR_ALWAYS_INLINE void fgpio_clock_high(uint32_t middle)
{
    fgpio_wait(middle);
    FGPIO_CLOCK_DO.SET = FGPIO_DEBUG_CLOCK;
}

static inline ATTR_ALWAYS_INLINE uint32_t fgpio_clock_begin(uint32_t edge, uint32_t half)
{
    fgpio_wait(edge);
    FGPIO_CLOCK_DO.CLEAR = FGPIO_DEBUG_CLOCK;
    return edge + half;
}

static inline ATTR_ALWAYS_INLINE uint32_t fgpio_irq_mask(void)
{
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    __asm__ volatile("" ::: "memory");
    return irq & CSR_MSTATUS_MIE_MASK;
}

static inline ATTR_ALWAYS_INLINE void fgpio_irq_restore(uint32_t irq)
{
    __asm__ volatile("" ::: "memory");
    restore_global_irq(irq);
}

/*
 * Byte-transition TX kernel shared by SWD and WCH RVSWD fixed-rate scanners.
 * `attr` places RVSWD kernels into its dedicated scan overlay and SWD kernels
 * into resident ILM.
 */
#ifdef PROBEX_HSLINK_WCH
#define FGPIO_TX_DATA_BIT 1U
#define FGPIO_TX_EXPAND_MASK "slli t0, t0, %c[data_pin]\n"
#else
#define FGPIO_TX_DATA_BIT FGPIO_DEBUG_DATA
#define FGPIO_TX_EXPAND_MASK "nop\n"
#endif
#define FGPIO_TX_KERNEL(protocol, attr, align_flag, half, odd)                                                   \
    static attr void fgpio_##protocol##_tx_##half(const uint8_t *mask, unsigned count, uint32_t final_fall)      \
    {                                                                                                            \
        __asm__ volatile(                                                                                        \
            ".option push\n.option norvc\n.balign 4\n"                                                           \
            ".if %c[align]\n .option rvc\n .balign 16\n .option norvc\n .endif\n"                                \
            "1: lbu t0, 0(%[mask])\n"                                                                            \
            "sw %[clock], 0(%[fall])\n"                                                                          \
            FGPIO_TX_EXPAND_MASK                                                                                 \
            "sw t0, 0(%[toggle])\n"                                                                              \
            ".rept %c[low]\n nop\n .endr\n"                                                                      \
            "sw %[clock], 0(%[rise])\n"                                                                          \
            "addi %[mask], %[mask], 1\n"                                                                         \
            "addi %[count], %[count], -1\n"                                                                      \
            ".rept %c[high]\n nop\n .endr\n"                                                                     \
            "bnez %[count], 1b\n"                                                                                \
            "sw %[final], 0(%[fall])\n.option pop\n"                                                             \
            : [mask] "+&r"(mask), [count] "+&r"(count)                                                           \
            : [clock] "r"(FGPIO_DEBUG_CLOCK), [toggle] "r"(&FGPIO_DEBUG_DO.TOGGLE),                              \
              [rise] "r"(&FGPIO_CLOCK_DO.SET), [fall] "r"(&FGPIO_CLOCK_DO.CLEAR),                                \
              [data_pin] "i"(PROBER_JTAG_TMS_PIN),                                                                \
              [final] "r"(final_fall), [align] "i"(align_flag),                                                  \
              [low] "i"(half - (half == 10 || half == 15 ? 3 : 2)),                                              \
              [high] "i"(half - (half == 10 || half == 15 ? 5 : 6) - (odd))                                      \
            : "t0", "memory");                                                                                   \
    }

probex_status_t fgpio_debug_start(fgpio_debug_owner_t owner, uint32_t hz);
probex_status_t fgpio_swd_start_released(uint32_t hz);
void fgpio_debug_stop(fgpio_debug_owner_t owner);
void fgpio_jtag_clock(const uint8_t *mask, uint32_t *samples, unsigned count);
bool fgpio_jtag_clock_checked(const uint8_t *mask, uint32_t *samples, unsigned count,
                              unsigned half, fgpio_debug_owner_t owner);
bool fgpio_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, fgpio_debug_owner_t owner);
bool fgpio_raw_jtag_shift(const uint8_t *tx, uint8_t *rx, size_t count, unsigned half);
void fgpio_sdi_on_start(uint32_t hz, uint32_t cpu_hz);
void fgpio_rvswd_on_start(uint32_t hz, uint32_t cpu_hz);

#endif
