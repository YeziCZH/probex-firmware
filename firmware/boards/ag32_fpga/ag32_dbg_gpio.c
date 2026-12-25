/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * 0-LUT 240 MHz ITIM PL061 GPIO Bit-Bang Fallback Debug Engine for AG32.
 * Note: AG32 PL061 silicon rule — ALWAYS set DIR=1 BEFORE writing DATA!
 */
#include "ag32_dbg_gpio.h"
#include "probex_pal.h"

#include <string.h>

#ifndef PROBEX_AG32_HOST_TEST
#define AG32_GPIO_ITIM_FUNC __attribute__((section(".text.itim")))
#else
#define AG32_GPIO_ITIM_FUNC
#endif

static inline volatile uint32_t *pl061_data_ptr(const ag32_dbg_gpio_t *ctx, uint8_t bit)
{
    return (volatile uint32_t *)(ctx->gpio_base + ((uint32_t)bit << 2));
}

static inline volatile uint32_t *pl061_dir_ptr(const ag32_dbg_gpio_t *ctx)
{
    return (volatile uint32_t *)(ctx->gpio_base + 0x400U);
}

static inline void delay_cyc(uint32_t cyc)
{
    if (cyc <= 6U) {
        return;
    }
    const uint32_t t0   = probex_pal_cycles32_now();
    const uint32_t wait = cyc - 4U;
    while ((uint32_t)(probex_pal_cycles32_now() - t0) < wait) {
    }
}

static inline void pin_drive(const ag32_dbg_gpio_t *ctx, uint8_t bit, bool high)
{
    /* PL061 rule: set DIR output first, then write masked data register. */
    *pl061_dir_ptr(ctx) |= bit;
    *pl061_data_ptr(ctx, bit) = high ? bit : 0U;
}

static inline void pin_input(const ag32_dbg_gpio_t *ctx, uint8_t bit)
{
    *pl061_dir_ptr(ctx) &= ~(uint32_t)bit;
}

static inline bool pin_read(const ag32_dbg_gpio_t *ctx, uint8_t bit)
{
    return (*pl061_data_ptr(ctx, bit) != 0U);
}

void ag32_dbg_gpio_init(ag32_dbg_gpio_t *ctx, uintptr_t gpio_base, uint32_t sysclk_hz,
                        uint8_t swdio_bit, uint8_t swclk_bit, uint8_t nrst_bit,
                        uint8_t tdi_bit, uint8_t tdo_bit)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->gpio_base = gpio_base;
    ctx->sysclk_hz = (sysclk_hz != 0U) ? sysclk_hz : 240000000UL;
    ctx->swdio_bit = swdio_bit;
    ctx->swclk_bit = swclk_bit;
    ctx->nrst_bit  = nrst_bit;
    ctx->tdi_bit   = tdi_bit;
    ctx->tdo_bit   = tdo_bit;
    ctx->sdi_t_cyc = ctx->sysclk_hz / 8000000UL;
    ag32_dbg_gpio_set_clock(ctx, 4000000UL);
}

void ag32_dbg_gpio_set_clock(ag32_dbg_gpio_t *ctx, uint32_t hz)
{
    if (hz == 0U) {
        hz = 4000000UL;
    }
    /* Fast zero-delay ITIM bit-bang above 10 MHz (no mcycle CSR wait loop). */
    if (hz >= 12000000UL) {
        ctx->half_cyc = 0U;
        ctx->q_cyc    = 0U;
        return;
    }
    uint32_t half = (ctx->sysclk_hz + (hz * 2U) - 1U) / (hz * 2U);
    if (half <= 7U) {
        half = 0U;
    }
    ctx->half_cyc = half;
    ctx->q_cyc    = half >> 1;
}

void ag32_dbg_gpio_release(ag32_dbg_gpio_t *ctx)
{
    if (ctx->gpio_base == 0U) {
        return;
    }
    const uint32_t mask = (uint32_t)ctx->swdio_bit | (uint32_t)ctx->swclk_bit |
                          (uint32_t)ctx->tdi_bit   | (uint32_t)ctx->tdo_bit;
    *pl061_dir_ptr(ctx) &= ~mask;
}

bool ag32_dbg_gpio_set_nrst(ag32_dbg_gpio_t *ctx, bool assert_low)
{
    if (ctx->gpio_base == 0U || ctx->nrst_bit == 0U) {
        return false;
    }
    ctx->nrst_lo = assert_low;
    if (assert_low) {
        pin_drive(ctx, ctx->nrst_bit, false);
    } else {
        pin_input(ctx, ctx->nrst_bit);
    }
    return true;
}

bool ag32_dbg_gpio_swj_pins(ag32_dbg_gpio_t *ctx, bool jtag,
                            uint8_t output, uint8_t select, uint8_t *sample)
{
    if (ctx->gpio_base == 0U || sample == NULL) {
        return false;
    }
    if (select & 1U) {
        pin_drive(ctx, ctx->swclk_bit, (output & 1U) != 0U);
    }
    if (select & 2U) {
        pin_drive(ctx, ctx->swdio_bit, (output & 2U) != 0U);
    }
    if (jtag && (select & 4U) && ctx->tdi_bit != 0U) {
        pin_drive(ctx, ctx->tdi_bit, (output & 4U) != 0U);
    }
    if (select & 0x80U) {
        (void)ag32_dbg_gpio_set_nrst(ctx, (output & 0x80U) == 0U);
    }
    uint8_t val = 0U;
    if (pin_read(ctx, ctx->swclk_bit)) { val |= 0x01U; }
    if (pin_read(ctx, ctx->swdio_bit)) { val |= 0x02U; }
    if (jtag) {
        if (ctx->tdi_bit != 0U && pin_read(ctx, ctx->tdi_bit)) { val |= 0x04U; }
        if (ctx->tdo_bit != 0U && pin_read(ctx, ctx->tdo_bit)) { val |= 0x08U; }
    }
    if (ctx->nrst_bit != 0U && pin_read(ctx, ctx->nrst_bit)) { val |= 0x80U; }
    *sample = val;
    return true;
}

/* ---- ARM SWD Bit-Bang (ITIM Zero-Wait) ---- */

AG32_GPIO_ITIM_FUNC
bool ag32_dbg_gpio_swd_sequence(ag32_dbg_gpio_t *ctx, unsigned bits, bool drive,
                                uint64_t tx, uint64_t *rx)
{
    if (ctx->gpio_base == 0U) {
        return false;
    }
    const uint32_t hcyc = ctx->half_cyc;
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint32_t irq = probex_pal_irq_lock();

    *pl061_dir_ptr(ctx) |= ctx->swclk_bit;
    if (drive) {
        *pl061_dir_ptr(ctx) |= ctx->swdio_bit;
    } else {
        *pl061_dir_ptr(ctx) &= ~(uint32_t)ctx->swdio_bit;
    }

    uint64_t acc = 0U;
    for (unsigned i = 0U; i < bits; ++i) {
        *clk_p = 0U;
        if (drive) {
            *dio_p = ((tx >> i) & 1U) ? ctx->swdio_bit : 0U;
        }
        delay_cyc(hcyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(hcyc);
        if (!drive && (*dio_p != 0U)) {
            acc |= (1ULL << i);
        }
    }
    *clk_p = 0U;
    probex_pal_irq_unlock(irq);

    if (!drive && rx != NULL) {
        *rx = acc;
    }
    return true;
}

AG32_GPIO_ITIM_FUNC
bool ag32_dbg_gpio_swd_exchange(ag32_dbg_gpio_t *ctx, uint8_t req_byte,
                                bool is_read, bool orun_en,
                                uint32_t *data, uint8_t *ack)
{
    if (ctx->gpio_base == 0U || ack == NULL) {
        return false;
    }
    const uint32_t hcyc = ctx->half_cyc;
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint32_t irq = probex_pal_irq_lock();

    /* 1. Drive 8-bit SWD request LSB-first */
    *pl061_dir_ptr(ctx) |= (ctx->swclk_bit | ctx->swdio_bit);
    for (unsigned i = 0U; i < 8U; ++i) {
        *clk_p = 0U;
        *dio_p = ((req_byte >> i) & 1U) ? ctx->swdio_bit : 0U;
        delay_cyc(hcyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(hcyc);
    }

    /* 2. Turnaround + 3-bit ACK (target drives SWDIO on rising edge -> sample before next rising edge!) */
    *clk_p = 0U;
    *pl061_dir_ptr(ctx) &= ~(uint32_t)ctx->swdio_bit;
    delay_cyc(hcyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(hcyc);

    uint8_t a = 0U;
    for (unsigned i = 0U; i < 3U; ++i) {
        *clk_p = 0U;
        delay_cyc(hcyc);
        if (*dio_p != 0U) {
            a |= (uint8_t)(1U << i);
        }
        *clk_p = ctx->swclk_bit;
        delay_cyc(hcyc);
    }
    *ack = a;

    bool ok = true;
    if (a == 1U || orun_en) {
        if (is_read) {
            uint32_t v = 0U;
            uint32_t par = 0U;
            for (unsigned i = 0U; i < 32U; ++i) {
                *clk_p = 0U;
                delay_cyc(hcyc);
                if (*dio_p != 0U) {
                    v |= (1UL << i);
                    par ^= 1U;
                }
                *clk_p = ctx->swclk_bit;
                delay_cyc(hcyc);
            }
            *clk_p = 0U;
            delay_cyc(hcyc);
            const uint32_t rx_p = (*dio_p != 0U) ? 1U : 0U;
            *clk_p = ctx->swclk_bit;
            delay_cyc(hcyc);
            if (a == 1U && rx_p != par) {
                ok = false;
            }
            if (data != NULL) {
                *data = v;
            }
            /* Turnaround back to host */
            *clk_p = 0U;
            delay_cyc(hcyc);
            *clk_p = ctx->swclk_bit;
            delay_cyc(hcyc);
        } else {
            /* Turnaround to host, then 32-bit write + even parity */
            *clk_p = 0U;
            delay_cyc(hcyc);
            *clk_p = ctx->swclk_bit;
            delay_cyc(hcyc);

            const uint32_t w = (a == 1U && data != NULL) ? *data : 0U;
            const uint32_t par = (uint32_t)__builtin_parity(w);
            *pl061_dir_ptr(ctx) |= ctx->swdio_bit;
            for (unsigned i = 0U; i < 32U; ++i) {
                *clk_p = 0U;
                *dio_p = ((w >> i) & 1U) ? ctx->swdio_bit : 0U;
                delay_cyc(hcyc);
                *clk_p = ctx->swclk_bit;
                delay_cyc(hcyc);
            }
            *clk_p = 0U;
            *dio_p = par ? ctx->swdio_bit : 0U;
            delay_cyc(hcyc);
            *clk_p = ctx->swclk_bit;
            delay_cyc(hcyc);
        }
    } else {
        /* WAIT/FAULT without overrun: turnaround back to host */
        *clk_p = 0U;
        delay_cyc(hcyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(hcyc);
    }

    /* 2 trailing idle low cycles */
    *pl061_dir_ptr(ctx) |= ctx->swdio_bit;
    for (unsigned i = 0U; i < 2U; ++i) {
        *clk_p = 0U;
        *dio_p = 0U;
        delay_cyc(hcyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(hcyc);
    }
    *clk_p = 0U;
    probex_pal_irq_unlock(irq);
    return ok;
}

/* ---- 4-Wire JTAG Bit-Bang Fallback ---- */

AG32_GPIO_ITIM_FUNC
bool ag32_dbg_gpio_jtag_execute(ag32_dbg_gpio_t *ctx, const uint8_t *cycles,
                                uint8_t *tdo_out, size_t bit_count)
{
    if (ctx->gpio_base == 0U || cycles == NULL) {
        return false;
    }
    const uint32_t hcyc = ctx->half_cyc;
    volatile uint32_t *tck_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *tms_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    volatile uint32_t *tdi_p = (ctx->tdi_bit != 0U) ? pl061_data_ptr(ctx, ctx->tdi_bit) : NULL;
    volatile uint32_t *tdo_p = (ctx->tdo_bit != 0U) ? pl061_data_ptr(ctx, ctx->tdo_bit) : NULL;
    const uint32_t irq = probex_pal_irq_lock();

    *pl061_dir_ptr(ctx) |= (ctx->swclk_bit | ctx->swdio_bit | ctx->tdi_bit);
    if (ctx->tdo_bit != 0U) {
        *pl061_dir_ptr(ctx) &= ~(uint32_t)ctx->tdo_bit;
    }

    for (size_t i = 0U; i < bit_count; ++i) {
        /* ProbeX raw cycle format: bit 0 = TDI, bit 1 = TMS */
        const uint8_t pair = (uint8_t)((cycles[i >> 2] >> ((i & 3U) * 2U)) & 3U);
        *tck_p = 0U;
        *tms_p = (pair & 2U) ? ctx->swdio_bit : 0U;
        if (tdi_p != NULL) {
            *tdi_p = (pair & 1U) ? ctx->tdi_bit : 0U;
        }
        delay_cyc(hcyc);
        *tck_p = ctx->swclk_bit;
        if (tdo_out != NULL) {
            if ((i & 7U) == 0U) {
                tdo_out[i >> 3] = 0U;
            }
            if (tdo_p != NULL && (*tdo_p != 0U)) {
                tdo_out[i >> 3] |= (uint8_t)(1U << (i & 7U));
            }
        }
        delay_cyc(hcyc);
    }
    *tck_p = 0U;
    probex_pal_irq_unlock(irq);
    return true;
}

/* ---- WCH 2-Wire RVSWD & 1-Wire SDI Bit-Bang (ITIM) ---- */

static inline __attribute__((always_inline)) uint32_t rv_tx_bits_fast(
    volatile uint32_t *clk_p, volatile uint32_t *dio_p,
    uint32_t cbit, uint32_t dbit, uint32_t val_msb, unsigned bits, uint32_t cur_d)
{
    /* WCH RVSWD uses I2C-style START/STOP detection on SWCLK=1!
     * ALWAYS drop SWCLK=0 strictly BEFORE changing SWDIO.
     * When the next bit equals cur_d (~50% of random bits, >90% of zero runs),
     * SWDIO is already driven to the target level: skipping *dio_p cuts the bit
     * period from 165 ns (6.1 MHz) to 110 ns (9.1 MHz, exact 50% duty) with zero hazard! */
    while (bits--) {
        const uint32_t d = ((int32_t)val_msb < 0) ? dbit : 0U;
        val_msb <<= 1;
        *clk_p = 0U;
        if (d != cur_d) {
            *dio_p = d;
            cur_d  = d;
        }
        *clk_p = cbit;
    }
    return cur_d;
}

static inline __attribute__((always_inline)) uint32_t rv_rx_bits_fast(
    volatile uint32_t *clk_p, volatile uint32_t *dio_p,
    uint32_t cbit, unsigned bits)
{
    uint32_t v = 0U;
    while (bits >= 4U) {
        *clk_p = 0U; v <<= 1; *clk_p = cbit; if (*dio_p != 0U) { v |= 1U; }
        *clk_p = 0U; v <<= 1; *clk_p = cbit; if (*dio_p != 0U) { v |= 1U; }
        *clk_p = 0U; v <<= 1; *clk_p = cbit; if (*dio_p != 0U) { v |= 1U; }
        *clk_p = 0U; v <<= 1; *clk_p = cbit; if (*dio_p != 0U) { v |= 1U; }
        bits -= 4U;
    }
    while (bits--) {
        *clk_p = 0U;
        v <<= 1;
        *clk_p = cbit;
        if (*dio_p != 0U) {
            v |= 1U;
        }
    }
    return v;
}

static inline __attribute__((always_inline)) bool rvswd_frame_fast_locked(
    volatile uint32_t *clk_p, volatile uint32_t *dio_p,
    volatile uint32_t *dir_p,
    uint32_t cbit, uint32_t dbit, uint32_t dir_in, uint32_t dir_out,
    uint8_t addr, bool write, uint32_t *word, uint8_t *ack)
{
    const uint32_t hdr = (((uint32_t)(addr & 0x7FU)) << 1) | (write ? 1U : 0U);
    const uint32_t hdr9_msb = (hdr << 24) | ((uint32_t)__builtin_parity(hdr) << 23);
    bool ok = true;

    /* Idle HIGH -> crisp START (SWDIO 1->0 while SWCLK=1) */
    *dir_p = dir_out;
    *clk_p = cbit;
    *dio_p = dbit;
    *dio_p = 0U;

    /* Bits 0..8: 7-bit addr + R/W + even parity (cur_d = 0 after START) */
    (void)rv_tx_bits_fast(clk_p, dio_p, cbit, dbit, hdr9_msb, 9U, 0U);

    /* Bits 9..11: release SWDIO strictly after SWCLK=0, 3 turnaround clocks */
    *clk_p = 0U;
    *dir_p = dir_in;
    *clk_p = cbit;
    (void)rv_rx_bits_fast(clk_p, dio_p, cbit, 2U);

    /* Bits 12..13: host drives 0, 1 (PL061 rule: DIR=1 before DATA, strictly after SWCLK=0!) */
    *clk_p = 0U;
    *dir_p = dir_out;
    *dio_p = 0U;
    *clk_p = cbit;
    *clk_p = 0U;
    *dio_p = dbit;
    *clk_p = cbit;

    if (write) {
        const uint32_t w = (word != NULL) ? *word : 0U;
        const uint32_t wpar = (uint32_t)__builtin_parity(w) ? dbit : 0U;
        const uint32_t last_d = rv_tx_bits_fast(clk_p, dio_p, cbit, dbit, w, 32U, dbit);
        *clk_p = 0U;
        if (wpar != last_d) {
            *dio_p = wpar;
        }
        *clk_p = cbit;
        /* Bits 47..49: turnaround + 2-bit ACK */
        *clk_p = 0U;
        *dir_p = dir_in;
        *clk_p = cbit;
        const uint8_t a = (uint8_t)(rv_rx_bits_fast(clk_p, dio_p, cbit, 2U) & 3U);
        if (ack != NULL) {
            *ack = a;
        }
    } else {
        /* Bit 14: turnaround + MSB, then 31 data bits + parity + 3-bit tail */
        *clk_p = 0U;
        *dir_p = dir_in;
        *clk_p = cbit;
        const uint32_t b31  = (*dio_p != 0U) ? 1U : 0U;
        const uint32_t lo31 = rv_rx_bits_fast(clk_p, dio_p, cbit, 31U);
        const uint32_t v    = (b31 << 31) | lo31;
        const uint32_t par  = rv_rx_bits_fast(clk_p, dio_p, cbit, 1U);
        if (word != NULL) {
            *word = v;
        }
        ok = (par == (uint32_t)__builtin_parity(v));
        const uint8_t a = (uint8_t)(rv_rx_bits_fast(clk_p, dio_p, cbit, 3U) & 3U);
        if (ack != NULL) {
            *ack = a;
        }
    }

    /* Bits 50..51 = 1, 1 (SWDIO already dbit on bit 51!) + glitch-free STOP */
    *clk_p = 0U;
    *dir_p = dir_out;
    *dio_p = dbit;
    *clk_p = cbit;
    *clk_p = 0U;
    *clk_p = cbit;
    *clk_p = 0U;
    *dio_p = 0U;
    *clk_p = cbit;
    *dio_p = dbit;
    *dir_p = dir_in;
    return ok;
}

static inline void rv_tx_bits(const ag32_dbg_gpio_t *ctx, uint32_t val, uint32_t bits)
{
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint8_t cbit = ctx->swclk_bit;
    const uint8_t dbit = ctx->swdio_bit;
    while (bits--) {
        *clk_p = 0U;
        delay_cyc(ctx->q_cyc);
        *dio_p = ((val >> bits) & 1U) ? dbit : 0U;
        delay_cyc(ctx->q_cyc);
        *clk_p = cbit;
        delay_cyc(ctx->half_cyc);
    }
}

static inline uint32_t rv_rx_bits(const ag32_dbg_gpio_t *ctx, uint32_t bits)
{
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint8_t cbit = ctx->swclk_bit;
    uint32_t v = 0U;
    while (bits--) {
        *clk_p = 0U;
        delay_cyc(ctx->half_cyc);
        *clk_p = cbit;
        delay_cyc(ctx->half_cyc);
        v = (v << 1) | ((*dio_p != 0U) ? 1U : 0U);
    }
    return v;
}

AG32_GPIO_ITIM_FUNC
void ag32_dbg_gpio_rvswd_reset(ag32_dbg_gpio_t *ctx)
{
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, ctx->swclk_bit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint32_t irq = probex_pal_irq_lock();

    pin_drive(ctx, ctx->swclk_bit, true);
    pin_drive(ctx, ctx->swdio_bit, true);
    delay_cyc(ctx->half_cyc);
    for (uint32_t i = 0U; i < 100U; ++i) {
        *clk_p = 0U;
        delay_cyc(ctx->half_cyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(ctx->half_cyc);
    }
    *clk_p = 0U;
    delay_cyc(ctx->q_cyc);
    *dio_p = 0U;
    delay_cyc(ctx->q_cyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(ctx->half_cyc);
    *dio_p = ctx->swdio_bit;
    delay_cyc(ctx->half_cyc);
    pin_input(ctx, ctx->swdio_bit);

    probex_pal_irq_unlock(irq);
}

AG32_GPIO_ITIM_FUNC
bool ag32_dbg_gpio_rvswd_frame(ag32_dbg_gpio_t *ctx, uint8_t addr, bool write,
                               uint32_t *word, uint8_t *ack)
{
    const uint8_t cbit = ctx->swclk_bit;
    const uint8_t dbit = ctx->swdio_bit;
    volatile uint32_t *clk_p = pl061_data_ptr(ctx, cbit);
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, dbit);

    if (ctx->half_cyc == 0U) {
        volatile uint32_t *dir_p  = pl061_dir_ptr(ctx);
        const uint32_t irq     = probex_pal_irq_lock();
        const uint32_t dir_in  = (*dir_p | cbit) & ~(uint32_t)dbit;
        const uint32_t dir_out = dir_in | dbit;
        const bool ok = rvswd_frame_fast_locked(clk_p, dio_p, dir_p,
                                                cbit, dbit, dir_in, dir_out,
                                                addr, write, word, ack);
        probex_pal_irq_unlock(irq);
        return ok;
    }

    const uint8_t hdr = (uint8_t)(((addr & 0x7FU) << 1) | (write ? 1U : 0U));
    bool ok = true;
    const uint32_t irq = probex_pal_irq_lock();

    pin_drive(ctx, ctx->swclk_bit, true);
    pin_drive(ctx, ctx->swdio_bit, true);
    delay_cyc(ctx->half_cyc);

    /* START: SWDIO 1->0 while SWCLK=1 */
    *dio_p = 0U;
    delay_cyc(ctx->half_cyc);

    rv_tx_bits(ctx, ((uint32_t)hdr << 1) | (uint32_t)__builtin_parity(hdr), 9U);

    *clk_p = 0U;
    delay_cyc(ctx->q_cyc);
    pin_input(ctx, ctx->swdio_bit);
    delay_cyc(ctx->q_cyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(ctx->half_cyc);
    (void)rv_rx_bits(ctx, 2U);

    *clk_p = 0U;
    delay_cyc(ctx->q_cyc);
    pin_drive(ctx, ctx->swdio_bit, false);
    delay_cyc(ctx->q_cyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(ctx->half_cyc);
    rv_tx_bits(ctx, 1U, 1U);

    if (write) {
        const uint32_t w = (word != NULL) ? *word : 0U;
        rv_tx_bits(ctx, w, 32U);
        rv_tx_bits(ctx, (uint32_t)__builtin_parity(w), 1U);
        *clk_p = 0U;
        delay_cyc(ctx->q_cyc);
        pin_input(ctx, ctx->swdio_bit);
        delay_cyc(ctx->q_cyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(ctx->half_cyc);
        const uint8_t a = (uint8_t)(rv_rx_bits(ctx, 2U) & 3U);
        if (ack != NULL) {
            *ack = a;
        }
    } else {
        *clk_p = 0U;
        delay_cyc(ctx->q_cyc);
        pin_input(ctx, ctx->swdio_bit);
        delay_cyc(ctx->q_cyc);
        *clk_p = ctx->swclk_bit;
        delay_cyc(ctx->half_cyc);
        const uint32_t b31  = (*dio_p != 0U) ? 1U : 0U;
        const uint32_t lo31 = rv_rx_bits(ctx, 31U);
        const uint32_t v    = (b31 << 31) | lo31;
        const uint32_t par  = rv_rx_bits(ctx, 1U);
        if (word != NULL) {
            *word = v;
        }
        ok = (par == (uint32_t)__builtin_parity(v));
        const uint8_t a = (uint8_t)(rv_rx_bits(ctx, 3U) & 3U);
        if (ack != NULL) {
            *ack = a;
        }
    }

    *clk_p = 0U;
    delay_cyc(ctx->q_cyc);
    pin_drive(ctx, ctx->swdio_bit, true);
    delay_cyc(ctx->q_cyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(ctx->half_cyc);
    rv_tx_bits(ctx, 1U, 1U);

    *clk_p = 0U;
    delay_cyc(ctx->q_cyc);
    *dio_p = 0U;
    delay_cyc(ctx->q_cyc);
    *clk_p = ctx->swclk_bit;
    delay_cyc(ctx->half_cyc);
    *dio_p = ctx->swdio_bit;
    delay_cyc(ctx->half_cyc);
    pin_input(ctx, ctx->swdio_bit);

    probex_pal_irq_unlock(irq);
    return ok;
}

AG32_GPIO_ITIM_FUNC
bool ag32_dbg_gpio_rvswd_triple(ag32_dbg_gpio_t *ctx, bool write,
                                uint32_t data[2], uint8_t ack_data[2],
                                uint32_t *abstractcs, uint8_t *ack_cs)
{
    if (ctx->gpio_base == 0U || data == NULL) {
        return false;
    }
    if (ctx->half_cyc != 0U) {
        bool ok = ag32_dbg_gpio_rvswd_frame(ctx, 0x04U, write, &data[0],
                                            ack_data != NULL ? &ack_data[0] : NULL);
        if (ok) {
            ok = ag32_dbg_gpio_rvswd_frame(ctx, 0x05U, write, &data[1],
                                           ack_data != NULL ? &ack_data[1] : NULL);
        }
        if (ok && abstractcs != NULL) {
            ok = ag32_dbg_gpio_rvswd_frame(ctx, 0x16U, false, abstractcs, ack_cs);
        }
        return ok;
    }

    const uint8_t cbit = ctx->swclk_bit;
    const uint8_t dbit = ctx->swdio_bit;
    volatile uint32_t *clk_p  = pl061_data_ptr(ctx, cbit);
    volatile uint32_t *dio_p  = pl061_data_ptr(ctx, dbit);
    volatile uint32_t *dir_p  = pl061_dir_ptr(ctx);
    const uint32_t irq     = probex_pal_irq_lock();
    const uint32_t dir_in  = (*dir_p | cbit) & ~(uint32_t)dbit;
    const uint32_t dir_out = dir_in | dbit;

    bool ok = rvswd_frame_fast_locked(clk_p, dio_p, dir_p,
                                      cbit, dbit, dir_in, dir_out,
                                      0x04U, write, &data[0],
                                      ack_data != NULL ? &ack_data[0] : NULL);
    if (ok) {
        ok = rvswd_frame_fast_locked(clk_p, dio_p, dir_p,
                                     cbit, dbit, dir_in, dir_out,
                                     0x05U, write, &data[1],
                                     ack_data != NULL ? &ack_data[1] : NULL);
    }
    if (ok && abstractcs != NULL) {
        ok = rvswd_frame_fast_locked(clk_p, dio_p, dir_p,
                                     cbit, dbit, dir_in, dir_out,
                                     0x16U, false, abstractcs, ack_cs);
    }
    probex_pal_irq_unlock(irq);
    return ok;
}

void ag32_dbg_gpio_sdi_reset(ag32_dbg_gpio_t *ctx)
{
    pin_input(ctx, ctx->swclk_bit);
    pin_drive(ctx, ctx->swdio_bit, false);
    probex_pal_delay_us(65U);
    pin_input(ctx, ctx->swdio_bit);
    probex_pal_delay_us(30U);
}

PROBER_DEBUG_RAMFUNC
bool ag32_dbg_gpio_sdi_frame(ag32_dbg_gpio_t *ctx, uint8_t addr, bool write, uint32_t *word)
{
    const uint32_t T      = (ctx->sdi_t_cyc >= 20U) ? ctx->sdi_t_cyc : 20U;
    const uint32_t c1_lo  = (T * 3U) >> 1;
    const uint32_t c1_hi  = T * 2U;
    const uint32_t c0_lo  = T * 7U;
    const uint32_t c0_hi  = T * 2U;
    const uint32_t crx_lo = (T * 3U) >> 1;
    const uint32_t crx_s  = (T * 7U) >> 1;
    const uint32_t crx_w  = T * 5U;
    const uint32_t c_stop = T * 22U;
    volatile uint32_t *dio_p = pl061_data_ptr(ctx, ctx->swdio_bit);
    const uint32_t irq = probex_pal_irq_lock();

    pin_input(ctx, ctx->swclk_bit);
    const uint32_t hdr = (1U << 8) | (((uint32_t)(addr & 0x7FU)) << 1) | (write ? 1U : 0U);
    for (int i = 8; i >= 0; --i) {
        const bool b = ((hdr >> i) & 1U) != 0U;
        pin_drive(ctx, ctx->swdio_bit, false);
        delay_cyc(b ? c1_lo : c0_lo);
        *dio_p = ctx->swdio_bit;
        delay_cyc(b ? c1_hi : c0_hi);
    }

    if (write) {
        const uint32_t w = (word != NULL) ? *word : 0U;
        for (int i = 31; i >= 0; --i) {
            const bool b = ((w >> i) & 1U) != 0U;
            pin_drive(ctx, ctx->swdio_bit, false);
            delay_cyc(b ? c1_lo : c0_lo);
            *dio_p = ctx->swdio_bit;
            delay_cyc(b ? c1_hi : c0_hi);
        }
    } else {
        uint32_t v = 0U;
        for (int i = 0; i < 33; ++i) {
            pin_drive(ctx, ctx->swdio_bit, false);
            delay_cyc(crx_lo);
            pin_input(ctx, ctx->swdio_bit);
            delay_cyc(crx_s);
            const uint32_t b = (*dio_p != 0U) ? 1U : 0U;
            if (i < 32) {
                v = (v << 1) | b;
            }
            delay_cyc(crx_w);
        }
        if (word != NULL) {
            *word = v;
        }
    }
    pin_input(ctx, ctx->swdio_bit);
    delay_cyc(c_stop);
    probex_pal_irq_unlock(irq);
    return true;
}
