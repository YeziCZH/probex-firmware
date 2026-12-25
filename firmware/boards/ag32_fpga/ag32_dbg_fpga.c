/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "ag32_dbg_fpga.h"
#ifndef PROBEX_AG32_HOST_TEST
#include "probex_pal.h"
#endif

#include <string.h>

#define AG32_FPGA_POLL_LIMIT 5000000UL

#ifndef PROBEX_AG32_HOST_TEST
#define AG32_FPGA_ITIM_FUNC __attribute__((section(".text.itim")))
#else
#define AG32_FPGA_ITIM_FUNC
#endif

static inline uint16_t fifo_tx_free(const ag32_dbg_fpga_t *ctx)
{
    return (uint16_t)(ctx->regs->FIFO_LVL & 0xFFFFU);
}

static inline uint16_t fifo_rx_avail(const ag32_dbg_fpga_t *ctx)
{
    return (uint16_t)((ctx->regs->FIFO_LVL >> 16) & 0xFFFFU);
}

static bool push_word(ag32_dbg_fpga_t *ctx, uint32_t word)
{
    for (uint32_t guard = 0U; guard < AG32_FPGA_POLL_LIMIT; ++guard) {
        if (fifo_tx_free(ctx) > 0U) {
            ctx->regs->CMD_PUSH = word;
            return true;
        }
    }
    return false;
}

static bool pop_word(ag32_dbg_fpga_t *ctx, uint32_t *out)
{
    for (uint32_t guard = 0U; guard < AG32_FPGA_POLL_LIMIT; ++guard) {
        if (fifo_rx_avail(ctx) > 0U) {
            const uint32_t val = ctx->regs->RSP_POP;
            if (out != NULL) {
                *out = val;
            }
            return true;
        }
    }
    return false;
}

static bool wait_idle(ag32_dbg_fpga_t *ctx)
{
    for (uint32_t guard = 0U; guard < AG32_FPGA_POLL_LIMIT; ++guard) {
        if ((ctx->regs->STAT & AGPX_STAT_BUSY) == 0U) {
            return true;
        }
    }
    return false;
}

static uint32_t calc_div(uint32_t fab_hz, uint8_t mode, uint32_t req_hz)
{
    if (req_hz == 0U) {
        req_hz = 4000000UL;
    }
    if (mode == AGPX_MODE_RVSWD) {
        /* 2-wire RVSWD uses 4 quarter-phases; clk_div == 0 gives fab_hz / 4 (15 MHz @ 60 MHz). */
        uint32_t denom = req_hz * 4U;
        if (denom == 0U) {
            return 14U;
        }
        uint32_t div = (fab_hz + denom - 1U) / denom;
        if (div > 0U) {
            div -= 1U;
        }
        if (div > 0x3FFU) {
            div = 0x3FFU;
        }
        return div;
    }
    /* SWD/JTAG: clk_div == 0 engages 3-cycle fast mode (fab_hz / 3 = 20 MHz @ 60 MHz). */
    if (req_hz >= (fab_hz / 3U)) {
        return 0U;
    }
    uint32_t denom = req_hz * 2U;
    if (denom == 0U) {
        return 14U;
    }
    uint32_t div = (fab_hz + denom - 1U) / denom;
    if (div > 0U) {
        div -= 1U;
    }
    if (div == 0U) {
        div = 1U; /* 50% duty max = fab_hz / 4 (15 MHz @ 60 MHz) */
    }
    if (div > 0x3FFU) {
        div = 0x3FFU;
    }
    return div;
}

void ag32_dbg_fpga_init(ag32_dbg_fpga_t *ctx, uintptr_t mmio_base)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->regs      = (agpx_regs_t *)mmio_base;
    ctx->retry_cnt = 255U;
    (void)ag32_dbg_fpga_probe(ctx);
}

bool ag32_dbg_fpga_probe(ag32_dbg_fpga_t *ctx)
{
    if (ctx == NULL || ctx->regs == NULL) {
        return false;
    }
    if (ctx->regs->MAGIC != AGPX_MAGIC_VAL) {
        ctx->present = false;
        return false;
    }
    ctx->caps       = ctx->regs->CAPS;
    ctx->fab_hz     = ctx->regs->FAB_HZ;
    if (ctx->fab_hz == 0U) {
        ctx->fab_hz = 80000000UL;
    }
    ctx->tx_depth_w = (uint16_t)(((ctx->caps >> 4) & 0xFFU) + 1U);
    ctx->rx_depth_w = (uint16_t)((ctx->caps >> 12) & 0xFFFU);
    ctx->present    = true;
    return true;
}

void ag32_dbg_fpga_soft_reset(ag32_dbg_fpga_t *ctx)
{
    if (!ctx->present) {
        return;
    }
    ctx->regs->CTRL = AGPX_CTRL_SOFT_RST;
    /* Let reset propagate across fab_clk synchronizer (>= 6 fab_clk cycles). */
    for (volatile uint32_t i = 0U; i < 32U; ++i) {
    }
    ctx->regs->CTRL = AGPX_CTRL_RUN_EN | AGPX_CTRL_CLR_ERR;
    ctx->active_mode = AGPX_MODE_HIZ;
}

bool ag32_dbg_fpga_set_pin_mux(ag32_dbg_fpga_t *ctx, uint32_t pin_mux)
{
    if (ctx == NULL || !ctx->present) {
        return false;
    }
    ctx->regs->PIN_MUX = pin_mux & 0x001FFFFFUL;
    return true;
}

uint32_t ag32_dbg_fpga_get_pin_mux(const ag32_dbg_fpga_t *ctx)
{
    if (ctx == NULL || !ctx->present) {
        return 0U;
    }
    return ctx->regs->PIN_MUX & 0x001FFFFFUL;
}

void ag32_dbg_fpga_release(ag32_dbg_fpga_t *ctx)
{
    if (!ctx->present) {
        return;
    }
    ctx->regs->PINS &= ~(AGPX_PIN_RAW_EN | AGPX_PIN_SWCLK_OE | AGPX_PIN_SWDIO_OE | AGPX_PIN_TDI_OE);
    (void)push_word(ctx, agpx_cmd_cfg(ctx->clk_div, AGPX_MODE_HIZ, 0U, ctx->nrst_lo ? 1U : 0U, ctx->retry_cnt));
    (void)wait_idle(ctx);
    ctx->active_mode = AGPX_MODE_HIZ;
}

uint32_t ag32_dbg_fpga_configure(ag32_dbg_fpga_t *ctx, uint8_t mode, uint32_t hz,
                                 bool orun_en, uint8_t retry_cnt)
{
    if (!ctx->present) {
        return 0U;
    }
    ctx->clk_div     = calc_div(ctx->fab_hz, mode, hz);
    ctx->active_mode = mode;
    ctx->orun_en     = orun_en;
    ctx->retry_cnt   = retry_cnt;
    ctx->regs->PINS &= ~AGPX_PIN_RAW_EN;
    ctx->regs->CTRL  = AGPX_CTRL_RUN_EN | AGPX_CTRL_CLR_ERR;
    (void)push_word(ctx, agpx_cmd_cfg(ctx->clk_div, mode, orun_en ? 1U : 0U,
                                      ctx->nrst_lo ? 1U : 0U, retry_cnt));
    if (mode == AGPX_MODE_RVSWD) {
        return ctx->fab_hz / (4U * (ctx->clk_div + 1U));
    }
    return (ctx->clk_div == 0U) ? (ctx->fab_hz / 3U) : (ctx->fab_hz / (2U * (ctx->clk_div + 1U)));
}

bool ag32_dbg_fpga_set_nrst(ag32_dbg_fpga_t *ctx, bool assert_low)
{
    if (!ctx->present) {
        return false;
    }
    ctx->nrst_lo = assert_low;
    uint32_t pins = ctx->regs->PINS;
    if (assert_low) {
        pins |= AGPX_PIN_NRST_LO;
    } else {
        pins &= ~AGPX_PIN_NRST_LO;
    }
    ctx->regs->PINS = pins;
    return true;
}

bool ag32_dbg_fpga_swj_pins(ag32_dbg_fpga_t *ctx, bool jtag,
                            uint8_t output, uint8_t select, uint8_t *sample)
{
    if (!ctx->present || sample == NULL) {
        return false;
    }
    (void)wait_idle(ctx);
    uint32_t p = ctx->regs->PINS;
    if (select != 0U) {
        p |= AGPX_PIN_RAW_EN;
        if (select & 1U) {
            p |= AGPX_PIN_SWCLK_OE;
            p = (output & 1U) ? (p | AGPX_PIN_SWCLK_OUT) : (p & ~AGPX_PIN_SWCLK_OUT);
        }
        if (select & 2U) {
            p |= AGPX_PIN_SWDIO_OE;
            p = (output & 2U) ? (p | AGPX_PIN_SWDIO_OUT) : (p & ~AGPX_PIN_SWDIO_OUT);
        }
        if (jtag && (select & 4U)) {
            p |= AGPX_PIN_TDI_OE;
            p = (output & 4U) ? (p | AGPX_PIN_TDI_OUT) : (p & ~AGPX_PIN_TDI_OUT);
        }
        if (select & 0x80U) {
            ctx->nrst_lo = ((output & 0x80U) == 0U);
            p = ctx->nrst_lo ? (p | AGPX_PIN_NRST_LO) : (p & ~AGPX_PIN_NRST_LO);
        }
        ctx->regs->PINS = p;
    }
    const uint32_t live = ctx->regs->PINS;
    uint8_t val = 0U;
    if (live & AGPX_PIN_IN_SWCLK) { val |= 0x01U; }
    if (live & AGPX_PIN_IN_SWDIO) { val |= 0x02U; }
    if (jtag) {
        if (live & AGPX_PIN_IN_TDI)   { val |= 0x04U; }
        if (live & AGPX_PIN_IN_TDO)   { val |= 0x08U; }
        if (live & AGPX_PIN_IN_NTRST) { val |= 0x20U; }
    }
    if (live & AGPX_PIN_IN_NRST)  { val |= 0x80U; }
    *sample = val;
    return true;
}

bool ag32_dbg_fpga_swd_line_reset(ag32_dbg_fpga_t *ctx)
{
    if (!ctx->present) {
        return false;
    }
    return push_word(ctx, agpx_cmd_swd_reset()) && wait_idle(ctx);
}

bool ag32_dbg_fpga_swd_raw_out(ag32_dbg_fpga_t *ctx, unsigned bits, uint64_t tx)
{
    if (!ctx->present) {
        return false;
    }
    unsigned rem = bits;
    uint64_t cur = tx;
    while (rem > 0U) {
        const unsigned chunk = (rem > 32U) ? 32U : rem;
        if (!push_word(ctx, agpx_cmd_swd_raw(0U, chunk)) ||
            !push_word(ctx, (uint32_t)(cur & 0xFFFFFFFFUL))) {
            return false;
        }
        cur >>= chunk;
        rem -= chunk;
    }
    return wait_idle(ctx);
}

bool ag32_dbg_fpga_swd_raw_in(ag32_dbg_fpga_t *ctx, unsigned bits, uint64_t *rx)
{
    if (!ctx->present || rx == NULL) {
        return false;
    }
    uint64_t acc = 0U;
    unsigned shift = 0U;
    unsigned rem = bits;
    while (rem > 0U) {
        const unsigned chunk = (rem > 32U) ? 32U : rem;
        uint32_t w = 0U;
        if (!push_word(ctx, agpx_cmd_swd_raw(1U, chunk)) || !pop_word(ctx, &w)) {
            return false;
        }
        if (chunk < 32U) {
            w >>= (32U - chunk);
        }
        acc |= ((uint64_t)w << shift);
        shift += chunk;
        rem -= chunk;
    }
    *rx = acc;
    return true;
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_swd_xfer_word(ag32_dbg_fpga_t *ctx, uint8_t req_byte,
                                 bool is_read, uint32_t *word, uint8_t *ack)
{
    if (!ctx->present) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    if (!is_read) {
        uint32_t guard = 0U;
        while (fifo_tx_free(ctx) < 2U) {
            if (++guard >= AG32_FPGA_POLL_LIMIT) {
                return false;
            }
        }
        regs->CMD_PUSH = agpx_cmd_swd_xfer(0U, 1U, 0U, req_byte, 1U);
        regs->CMD_PUSH = (word != NULL) ? *word : 0U;

        guard = 0U;
        while (fifo_rx_avail(ctx) == 0U) {
            if (++guard >= AG32_FPGA_POLL_LIMIT) {
                return false;
            }
        }
        const uint32_t st = regs->RSP_POP;
        if (ack != NULL) {
            *ack = AGPX_RSP_STAT_ACK(st);
        }
        return (AGPX_RSP_STAT_ACK(st) == 1U) &&
               (AGPX_RSP_STAT_WORDS(st) == 1U) &&
               !AGPX_RSP_STAT_PAR_ERR(st);
    }

    /* Zero-stat pipelined read path (when caller does not need ACK byte, e.g. periodic sampling):
     * cuts AHB-to-FPGA MMIO round-trips in half and overlaps next CMD_PUSH with 2 idle clocks. */
    if (ack == NULL) {
        regs->CMD_PUSH = agpx_cmd_swd_xfer(1U, 0U, 0U, req_byte, 1U);
        for (uint32_t guard = 0U; guard < AG32_FPGA_POLL_LIMIT; ++guard) {
            if (fifo_rx_avail(ctx) != 0U) {
                const uint32_t rd = regs->RSP_POP;
                if (word != NULL) {
                    *word = rd;
                }
                return true;
            }
            if (guard >= 8U && ((regs->STAT & AGPX_STAT_BUSY) == 0U)) {
                if (fifo_rx_avail(ctx) != 0U) {
                    continue;
                }
                regs->CTRL = AGPX_CTRL_RUN_EN | AGPX_CTRL_CLR_ERR;
                return false;
            }
        }
        return false;
    }

    uint32_t guard = 0U;
    while (fifo_tx_free(ctx) == 0U) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    regs->CMD_PUSH = agpx_cmd_swd_xfer(1U, 1U, 0U, req_byte, 1U);

    for (guard = 0U; guard < AG32_FPGA_POLL_LIMIT; ++guard) {
        const uint16_t avail = fifo_rx_avail(ctx);
        if (avail >= 2U) {
            const uint32_t rd = regs->RSP_POP;
            const uint32_t st = regs->RSP_POP;
            if (ack != NULL) {
                *ack = AGPX_RSP_STAT_ACK(st);
            }
            if (word != NULL) {
                *word = rd;
            }
            return (AGPX_RSP_STAT_ACK(st) == 1U) &&
                   (AGPX_RSP_STAT_WORDS(st) == 1U) &&
                   !AGPX_RSP_STAT_PAR_ERR(st);
        }
        if (avail == 1U && ((regs->STAT & AGPX_STAT_BUSY) == 0U)) {
            /* Re-check avail after confirming BUSY==0 to close the push/idle boundary race. */
            if (fifo_rx_avail(ctx) >= 2U) {
                continue;
            }
            const uint32_t st = regs->RSP_POP;
            if (ack != NULL) {
                *ack = AGPX_RSP_STAT_ACK(st);
            }
            return false;
        }
    }
    return false;
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_swd_burst(ag32_dbg_fpga_t *ctx, uint8_t req_byte,
                             bool is_read, unsigned words,
                             const uint32_t *wr_words, uint32_t *rd_words,
                             uint8_t *last_ack, unsigned *done_words)
{
    if (!ctx->present || words == 0U || words > 4096U) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    if (!push_word(ctx, agpx_cmd_swd_xfer(is_read ? 1U : 0U, 1U, 0U, req_byte, words))) {
        return false;
    }

    if (!is_read) {
        /* Stream write words into 256-word TX FIFO, honoring TX_FULL backpressure. */
        if (wr_words != NULL && (((uintptr_t)wr_words & 3U) == 0U)) {
            for (unsigned i = 0U; i < words; ++i) {
                uint32_t guard = 0U;
                while ((regs->STAT & AGPX_STAT_TX_FULL) != 0U) {
                    if (++guard >= AG32_FPGA_POLL_LIMIT) {
                        return false;
                    }
                }
                regs->CMD_PUSH = wr_words[i];
            }
        } else {
            const uint8_t *src = (const uint8_t *)wr_words;
            for (unsigned i = 0U; i < words; ++i) {
                uint32_t v = 0U;
                if (src != NULL) {
                    memcpy(&v, src + (i * 4U), 4U);
                }
                uint32_t guard = 0U;
                while ((regs->STAT & AGPX_STAT_TX_FULL) != 0U) {
                    if (++guard >= AG32_FPGA_POLL_LIMIT) {
                        return false;
                    }
                }
                regs->CMD_PUSH = v;
            }
        }
        uint32_t st = 0U;
        if (!pop_word(ctx, &st)) {
            return false;
        }
        if (last_ack != NULL)   { *last_ack   = AGPX_RSP_STAT_ACK(st); }
        if (done_words != NULL) { *done_words = AGPX_RSP_STAT_WORDS(st); }
        return (AGPX_RSP_STAT_ACK(st) == 1U) && !AGPX_RSP_STAT_PAR_ERR(st);
    }

    /* Read burst: drain batches straight from 512-word RX FIFO without per-word FIFO_LVL reads! */
    uint32_t got = 0U;
    uint32_t st  = 0U;
    const bool aligned = (rd_words != NULL) && (((uintptr_t)rd_words & 3U) == 0U);
    while (got < words) {
        uint16_t avail = (uint16_t)((regs->FIFO_LVL >> 16) & 0xFFFFU);
        if (avail == 0U) {
            uint32_t guard = 0U;
            while ((avail = (uint16_t)((regs->FIFO_LVL >> 16) & 0xFFFFU)) == 0U) {
                if (++guard >= AG32_FPGA_POLL_LIMIT) {
                    return false;
                }
            }
        }
        unsigned chunk = words - got;
        if (chunk > (unsigned)avail) {
            chunk = (unsigned)avail;
        }
        if (chunk > 1U || ((regs->STAT & AGPX_STAT_BUSY) != 0U)) {
            /* Fast path: FPGA is actively streaming or multiple data words are queued. */
            if (aligned) {
                uint32_t *dst = rd_words + got;
                for (unsigned k = 0U; k < chunk; ++k) {
                    dst[k] = regs->RSP_POP;
                }
            } else if (rd_words != NULL) {
                uint8_t *dst = (uint8_t *)rd_words + (got * 4U);
                for (unsigned k = 0U; k < chunk; ++k) {
                    const uint32_t v = regs->RSP_POP;
                    memcpy(dst + (k * 4U), &v, 4U);
                }
            } else {
                for (unsigned k = 0U; k < chunk; ++k) {
                    (void)regs->RSP_POP;
                }
            }
            got += chunk;
        } else {
            /* Single word left while idle: check if an early-abort status word arrived. */
            const uint32_t w = regs->RSP_POP;
            if ((w & 0xFFFF0000UL) == 0xA5000000UL &&
                ((regs->FIFO_LVL >> 16) == 0U) &&
                ((regs->STAT & AGPX_STAT_BUSY) == 0U) &&
                AGPX_RSP_STAT_WORDS(w) == got) {
                st = w;
                if (last_ack != NULL)   { *last_ack   = AGPX_RSP_STAT_ACK(st); }
                if (done_words != NULL) { *done_words = got; }
                return false;
            }
            if (rd_words != NULL) {
                if (aligned) {
                    rd_words[got] = w;
                } else {
                    memcpy((uint8_t *)rd_words + (got * 4U), &w, 4U);
                }
            }
            ++got;
        }
    }
    if (!pop_word(ctx, &st)) {
        return false;
    }
    if (last_ack != NULL)   { *last_ack   = AGPX_RSP_STAT_ACK(st); }
    if (done_words != NULL) { *done_words = AGPX_RSP_STAT_WORDS(st); }
    return (AGPX_RSP_STAT_ACK(st) == 1U) && !AGPX_RSP_STAT_PAR_ERR(st);
}

bool ag32_dbg_fpga_jtag_tms(ag32_dbg_fpga_t *ctx, unsigned bits, uint32_t tms_lsb)
{
    if (!ctx->present || bits == 0U || bits > 23U) {
        return false;
    }
    return push_word(ctx, agpx_cmd_jtag_tms(bits, tms_lsb));
}

bool ag32_dbg_fpga_jtag_shift(ag32_dbg_fpga_t *ctx, unsigned bits,
                              bool tms_val, bool tms_last, bool cap_tdo,
                              uint32_t tdi, uint32_t *tdo)
{
    if (!ctx->present || bits == 0U || bits > 32U) {
        return false;
    }
    if (!push_word(ctx, agpx_cmd_jtag_shift(cap_tdo ? 1U : 0U, tms_last ? 1U : 0U,
                                            tms_val ? 1U : 0U, bits)) ||
        !push_word(ctx, tdi)) {
        return false;
    }
    if (cap_tdo) {
        uint32_t w = 0U;
        if (!pop_word(ctx, &w)) {
            return false;
        }
        if (bits < 32U) {
            w >>= (32U - bits);
        }
        if (tdo != NULL) {
            *tdo = w;
        }
    }
    return true;
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_arm_jtag_scan35(ag32_dbg_fpga_t *ctx, uint64_t request,
                                   bool bypass, uint64_t *response)
{
    if (!ctx->present || response == NULL) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    const unsigned hi_bits = bypass ? 4U : 3U;
    uint32_t guard = 0U;
    while (fifo_tx_free(ctx) < 6U) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    /* Pipeline full 35/36-bit DR scan (RTI -> Shift-DR -> Update-DR -> RTI) in 1 burst! */
    regs->CMD_PUSH = agpx_cmd_jtag_tms(3U, 0x01U);
    regs->CMD_PUSH = agpx_cmd_jtag_shift(1U, 0U, 0U, 32U);
    regs->CMD_PUSH = (uint32_t)(request & 0xFFFFFFFFUL);
    regs->CMD_PUSH = agpx_cmd_jtag_shift(1U, 1U, 0U, hi_bits);
    regs->CMD_PUSH = (uint32_t)(request >> 32);
    regs->CMD_PUSH = agpx_cmd_jtag_tms(2U, 0x01U);

    guard = 0U;
    while (fifo_rx_avail(ctx) < 2U) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    const uint32_t lo = regs->RSP_POP;
    const uint32_t hi = regs->RSP_POP >> (32U - hi_bits);
    *response = ((uint64_t)hi << 32) | (uint64_t)lo;
    return true;
}

bool ag32_dbg_fpga_jtag_execute(ag32_dbg_fpga_t *ctx, const uint8_t *cycles,
                                uint8_t *tdo_out, size_t bit_count)
{
    if (!ctx->present || cycles == NULL) {
        return false;
    }
    if (bit_count == 0U) {
        return true;
    }
    const bool cap = (tdo_out != NULL);
    size_t pos = 0U;
    while (pos < bit_count) {
        const size_t chunk = ((bit_count - pos) > 512U) ? 512U : (bit_count - pos);
        if (!push_word(ctx, agpx_cmd_jtag_pair(cap ? 1U : 0U, (uint32_t)chunk))) {
            return false;
        }
        /* ProbeX cycles[] packs {TMS=bit1, TDI=bit0}; FPGA OP_JTAG_PAIR expects {TDI=bit1, TMS=bit0}. */
        size_t c = 0U;
        while (c < chunk) {
            uint32_t word = 0U;
            const size_t n = ((chunk - c) > 16U) ? 16U : (chunk - c);
            for (size_t k = 0U; k < n; ++k) {
                const size_t bi = pos + c + k;
                const uint8_t px = (uint8_t)((cycles[bi >> 2] >> ((bi & 3U) * 2U)) & 3U);
                const uint32_t fpga_pair = ((uint32_t)(px & 1U) << 1) | ((uint32_t)(px >> 1) & 1U);
                word |= (fpga_pair << (k * 2U));
            }
            if (!push_word(ctx, word)) {
                return false;
            }
            c += n;
        }
        if (cap) {
            size_t r = 0U;
            while (r < chunk) {
                uint32_t w = 0U;
                if (!pop_word(ctx, &w)) {
                    return false;
                }
                const size_t n = ((chunk - r) > 32U) ? 32U : (chunk - r);
                if (n < 32U) {
                    w >>= (32U - n);
                }
                for (size_t k = 0U; k < n; ++k) {
                    const size_t bi = pos + r + k;
                    if ((bi & 7U) == 0U) {
                        tdo_out[bi >> 3] = 0U;
                    }
                    if ((w >> k) & 1U) {
                        tdo_out[bi >> 3] |= (uint8_t)(1U << (bi & 7U));
                    }
                }
                r += n;
            }
        }
        pos += chunk;
    }
    return cap ? true : wait_idle(ctx);
}

AG32_FPGA_ITIM_FUNC
unsigned ag32_dbg_fpga_arm_jtag_mem_batch(ag32_dbg_fpga_t *ctx, bool bypass,
                                          unsigned words, const uint8_t *write,
                                          uint8_t *read, unsigned extra_idle,
                                          uint8_t *ack)
{
    if (!ctx->present || words == 0U) {
        if (ack != NULL) {
            *ack = 0U;
        }
        return 0U;
    }
    if (words > 4096U) {
        words = 4096U;
    }
    agpx_regs_t *const regs = ctx->regs;
    const bool is_read = (write == NULL);
    if (!push_word(ctx, agpx_cmd_arm_jtag_drw(is_read ? 1U : 0U, bypass ? 1U : 0U,
                                              extra_idle, words))) {
        if (ack != NULL) {
            *ack = 0U;
        }
        return 0U;
    }

    if (!is_read) {
        /* Stream write words directly into 256-word TX FIFO; FPGA stops immediately on WAIT. */
        if (((uintptr_t)write & 3U) == 0U) {
            const uint32_t *src = (const uint32_t *)write;
            for (unsigned i = 0U; i < words; ++i) {
                uint32_t guard = 0U;
                while ((regs->STAT & AGPX_STAT_TX_FULL) != 0U) {
                    if (++guard >= AG32_FPGA_POLL_LIMIT) {
                        if (ack != NULL) { *ack = 0U; }
                        return 0U;
                    }
                }
                regs->CMD_PUSH = src[i];
            }
        } else {
            for (unsigned i = 0U; i < words; ++i) {
                uint32_t v = 0U;
                memcpy(&v, write + (i * 4U), 4U);
                uint32_t guard = 0U;
                while ((regs->STAT & AGPX_STAT_TX_FULL) != 0U) {
                    if (++guard >= AG32_FPGA_POLL_LIMIT) {
                        if (ack != NULL) { *ack = 0U; }
                        return 0U;
                    }
                }
                regs->CMD_PUSH = v;
            }
        }
        uint32_t st = 0U;
        if (!pop_word(ctx, &st)) {
            if (ack != NULL) { *ack = 0U; }
            return 0U;
        }
        if (ack != NULL) {
            *ack = AGPX_RSP_STAT_ACK(st);
        }
        return AGPX_RSP_STAT_WORDS(st);
    }

    /* Hardware ARM-JTAG read burst emits (words_done - 1) data words followed by 1 status word. */
    const unsigned expected_data = words - 1U;
    unsigned got = 0U;
    const bool aligned = (read != NULL) && (((uintptr_t)read & 3U) == 0U);
    while (got < expected_data) {
        uint16_t avail = (uint16_t)((regs->FIFO_LVL >> 16) & 0xFFFFU);
        if (avail == 0U) {
            uint32_t guard = 0U;
            while ((avail = (uint16_t)((regs->FIFO_LVL >> 16) & 0xFFFFU)) == 0U) {
                if (++guard >= AG32_FPGA_POLL_LIMIT) {
                    if (ack != NULL) { *ack = 0U; }
                    return got;
                }
            }
        }
        unsigned chunk = expected_data - got;
        if (chunk > (unsigned)avail) {
            chunk = (unsigned)avail;
        }
        if (chunk > 1U || ((regs->STAT & AGPX_STAT_BUSY) != 0U)) {
            if (aligned) {
                uint32_t *dst = (uint32_t *)read + got;
                for (unsigned k = 0U; k < chunk; ++k) {
                    dst[k] = regs->RSP_POP;
                }
            } else if (read != NULL) {
                uint8_t *dst = read + (got * 4U);
                for (unsigned k = 0U; k < chunk; ++k) {
                    const uint32_t v = regs->RSP_POP;
                    memcpy(dst + (k * 4U), &v, 4U);
                }
            } else {
                for (unsigned k = 0U; k < chunk; ++k) {
                    (void)regs->RSP_POP;
                }
            }
            got += chunk;
        } else {
            /* Single word left while idle: check if an early WAIT/FAULT status word arrived. */
            const uint32_t w = regs->RSP_POP;
            if ((w & 0xFFFF0000UL) == 0xA5000000UL &&
                ((regs->FIFO_LVL >> 16) == 0U) &&
                ((regs->STAT & AGPX_STAT_BUSY) == 0U) &&
                (AGPX_RSP_STAT_WORDS(w) == got || AGPX_RSP_STAT_WORDS(w) == got + 1U)) {
                if (ack != NULL) {
                    *ack = AGPX_RSP_STAT_ACK(w);
                }
                return AGPX_RSP_STAT_WORDS(w);
            }
            if (read != NULL) {
                if (aligned) {
                    ((uint32_t *)read)[got] = w;
                } else {
                    memcpy(read + (got * 4U), &w, 4U);
                }
            }
            ++got;
        }
    }
    uint32_t st = 0U;
    if (!pop_word(ctx, &st)) {
        if (ack != NULL) { *ack = 0U; }
        return got;
    }
    if (ack != NULL) {
        *ack = AGPX_RSP_STAT_ACK(st);
    }
    return AGPX_RSP_STAT_WORDS(st);
}

bool ag32_dbg_fpga_rvswd_reset(ag32_dbg_fpga_t *ctx)
{
    if (!ctx->present) {
        return false;
    }
    return push_word(ctx, agpx_cmd_rvswd(3U, 0U, 0U, 0U)) && wait_idle(ctx);
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_rvswd_xfer(ag32_dbg_fpga_t *ctx, uint8_t addr, bool write,
                              uint32_t *word, uint8_t *ack)
{
    if (!ctx->present) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    const unsigned need_tx = write ? 2U : 1U;
    uint32_t guard = 0U;
    while (fifo_tx_free(ctx) < need_tx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    regs->CMD_PUSH = agpx_cmd_rvswd(write ? 2U : 1U, 0U, 1U, addr);
    if (write) {
        regs->CMD_PUSH = (word != NULL) ? *word : 0U;
    }
    const unsigned need_rx = write ? 1U : 2U;
    guard = 0U;
    while (fifo_rx_avail(ctx) < need_rx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    if (!write) {
        const uint32_t rd = regs->RSP_POP;
        if (word != NULL) {
            *word = rd;
        }
    }
    const uint32_t st = regs->RSP_POP;
    if (ack != NULL) {
        *ack = (uint8_t)(st & 3U);
    }
    return !AGPX_RSP_STAT_PAR_ERR(st);
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_rvswd_pair(ag32_dbg_fpga_t *ctx, uint8_t addr0, bool write0,
                              uint32_t *word0, uint8_t *ack0,
                              uint8_t addr1, uint32_t *word1, uint8_t *ack1)
{
    if (!ctx->present) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    const unsigned need_tx = write0 ? 3U : 2U;
    uint32_t guard = 0U;
    while (fifo_tx_free(ctx) < need_tx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    /* Push both RVSWD frames back-to-back into FPGA FIFO (zero inter-frame AHB gap!). */
    regs->CMD_PUSH = agpx_cmd_rvswd(write0 ? 2U : 1U, 0U, 1U, addr0);
    if (write0) {
        regs->CMD_PUSH = (word0 != NULL) ? *word0 : 0U;
    }
    regs->CMD_PUSH = agpx_cmd_rvswd(1U, 0U, 1U, addr1);

    const unsigned need_rx = write0 ? 3U : 4U;
    guard = 0U;
    while (fifo_rx_avail(ctx) < need_rx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    if (!write0) {
        const uint32_t rd0 = regs->RSP_POP;
        if (word0 != NULL) {
            *word0 = rd0;
        }
    }
    const uint32_t st0 = regs->RSP_POP;
    const uint32_t rd1 = regs->RSP_POP;
    const uint32_t st1 = regs->RSP_POP;
    if (word1 != NULL) {
        *word1 = rd1;
    }
    if (ack0 != NULL) {
        *ack0 = (uint8_t)(st0 & 3U);
    }
    if (ack1 != NULL) {
        *ack1 = (uint8_t)(st1 & 3U);
    }
    return !AGPX_RSP_STAT_PAR_ERR(st0) && !AGPX_RSP_STAT_PAR_ERR(st1);
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_rvswd_triple(ag32_dbg_fpga_t *ctx, bool write,
                                uint32_t data[2], uint8_t ack_data[2],
                                uint32_t *abstractcs, uint8_t *ack_cs)
{
    if (!ctx->present || data == NULL) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    const bool with_cs = (abstractcs != NULL);
    const unsigned need_tx = (write ? 4U : 2U) + (with_cs ? 1U : 0U);
    uint32_t guard = 0U;
    while (fifo_tx_free(ctx) < need_tx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    /* Push DATA0 (0x04), DATA1 (0x05), and optional ABSTRACTCS (0x16) back-to-back! */
    regs->CMD_PUSH = agpx_cmd_rvswd(write ? 2U : 1U, 0U, 1U, 0x04U);
    if (write) {
        regs->CMD_PUSH = data[0];
    }
    regs->CMD_PUSH = agpx_cmd_rvswd(write ? 2U : 1U, 0U, 1U, 0x05U);
    if (write) {
        regs->CMD_PUSH = data[1];
    }
    if (with_cs) {
        regs->CMD_PUSH = agpx_cmd_rvswd(1U, 0U, 1U, 0x16U);
    }

    const unsigned need_rx = (write ? 2U : 4U) + (with_cs ? 2U : 0U);
    guard = 0U;
    while (fifo_rx_avail(ctx) < need_rx) {
        if (++guard >= AG32_FPGA_POLL_LIMIT) {
            return false;
        }
    }
    if (!write) {
        data[0] = regs->RSP_POP;
    }
    const uint32_t st0 = regs->RSP_POP;
    if (!write) {
        data[1] = regs->RSP_POP;
    }
    const uint32_t st1 = regs->RSP_POP;
    uint32_t st2 = 0U;
    if (with_cs) {
        *abstractcs = regs->RSP_POP;
        st2         = regs->RSP_POP;
    }
    if (ack_data != NULL) {
        ack_data[0] = (uint8_t)(st0 & 3U);
        ack_data[1] = (uint8_t)(st1 & 3U);
    }
    if (ack_cs != NULL && with_cs) {
        *ack_cs = (uint8_t)(st2 & 3U);
    }
    return !AGPX_RSP_STAT_PAR_ERR(st0) &&
           !AGPX_RSP_STAT_PAR_ERR(st1) &&
           (!with_cs || !AGPX_RSP_STAT_PAR_ERR(st2));
}

#ifndef PROBEX_AG32_HOST_TEST
static inline void fpga_sdi_delay_cyc(uint32_t cyc)
{
    if (cyc <= 8U) {
        return;
    }
    const uint32_t t0   = probex_pal_cycles32_now();
    const uint32_t wait = cyc - 6U;
    while ((uint32_t)(probex_pal_cycles32_now() - t0) < wait) {
    }
}
#else
static inline void fpga_sdi_delay_cyc(uint32_t cyc) { (void)cyc; }
#endif

void ag32_dbg_fpga_sdi_reset(ag32_dbg_fpga_t *ctx, uint32_t sysclk_hz)
{
    if (!ctx->present) {
        return;
    }
    const uint32_t us_cyc = (sysclk_hz >= 1000000UL) ? (sysclk_hz / 1000000UL) : 160UL;
    const uint32_t base   = (ctx->nrst_lo ? AGPX_PIN_NRST_LO : 0U) | AGPX_PIN_RAW_EN;
    ctx->regs->PINS = base | AGPX_PIN_SWDIO_OE; /* SWDIO low, SWCLK Hi-Z */
    fpga_sdi_delay_cyc(us_cyc * 65U);
    ctx->regs->PINS = base; /* Release SWDIO Hi-Z */
    fpga_sdi_delay_cyc(us_cyc * 30U);
}

AG32_FPGA_ITIM_FUNC
bool ag32_dbg_fpga_sdi_frame(ag32_dbg_fpga_t *ctx, uint32_t sdi_t_cyc,
                             uint8_t addr, bool write, uint32_t *word)
{
    if (!ctx->present) {
        return false;
    }
    agpx_regs_t *const regs = ctx->regs;
    const uint32_t T      = (sdi_t_cyc < 8U) ? 8U : sdi_t_cyc;
    const uint32_t c1_lo  = (T * 3U) >> 1;
    const uint32_t c1_hi  = T * 2U;
    const uint32_t c0_lo  = T * 7U;
    const uint32_t c0_hi  = T * 2U;
    const uint32_t crx_lo = (T * 3U) >> 1;
    const uint32_t crx_s  = (T * 7U) >> 1;
    const uint32_t crx_w  = T * 5U;
    const uint32_t c_stop = T * 22U;
    const uint32_t base   = (ctx->nrst_lo ? AGPX_PIN_NRST_LO : 0U) | AGPX_PIN_RAW_EN;
    const uint32_t drv_lo = base | AGPX_PIN_SWDIO_OE;
    const uint32_t drv_hi = base | AGPX_PIN_SWDIO_OE | AGPX_PIN_SWDIO_OUT;

#ifndef PROBEX_AG32_HOST_TEST
    const uint32_t irq = probex_pal_irq_lock();
#endif
    const uint32_t hdr = (1U << 8) | (((uint32_t)(addr & 0x7FU)) << 1) | (write ? 1U : 0U);
    for (int i = 8; i >= 0; --i) {
        const bool b = (((hdr >> i) & 1U) != 0U);
        regs->PINS = drv_lo;
        fpga_sdi_delay_cyc(b ? c1_lo : c0_lo);
        regs->PINS = drv_hi;
        fpga_sdi_delay_cyc(b ? c1_hi : c0_hi);
    }
    if (write) {
        const uint32_t w = (word != NULL) ? *word : 0U;
        for (int i = 31; i >= 0; --i) {
            const bool b = (((w >> i) & 1U) != 0U);
            regs->PINS = drv_lo;
            fpga_sdi_delay_cyc(b ? c1_lo : c0_lo);
            regs->PINS = drv_hi;
            fpga_sdi_delay_cyc(b ? c1_hi : c0_hi);
        }
    } else {
        uint32_t v = 0U;
        for (int i = 0; i < 33; ++i) {
            regs->PINS = drv_lo;
            fpga_sdi_delay_cyc(crx_lo);
            regs->PINS = base; /* Hi-Z */
            fpga_sdi_delay_cyc(crx_s);
            const uint32_t b = ((regs->PINS & AGPX_PIN_IN_SWDIO) != 0U) ? 1U : 0U;
            if (i < 32) {
                v = (v << 1) | b;
            }
            fpga_sdi_delay_cyc(crx_w);
        }
        if (word != NULL) {
            *word = v;
        }
    }
    regs->PINS = base;
    fpga_sdi_delay_cyc(c_stop);
#ifndef PROBEX_AG32_HOST_TEST
    probex_pal_irq_unlock(irq);
#endif
    return true;
}

bool ag32_dbg_fpga_paced_start(ag32_dbg_fpga_t *ctx, uint32_t period_cyc,
                               uint16_t loop_count, const uint32_t *cmds,
                               uint16_t n_cmds)
{
    if (!ctx->present || cmds == NULL || n_cmds == 0U || n_cmds > 15U ||
        loop_count > 255U || period_cyc > 65535U) {
        return false;
    }
    /* Hold SWCLK/TCK solidly LOW across SOFT_RST so the target never sees a floating clock edge. */
    const uint32_t base_pins = ctx->nrst_lo ? AGPX_PIN_NRST_LO : 0U;
    uint32_t hold_pins = base_pins | AGPX_PIN_RAW_EN | AGPX_PIN_SWCLK_OE;
    if (ctx->active_mode == AGPX_MODE_JTAG) {
        hold_pins |= AGPX_PIN_SWDIO_OE | AGPX_PIN_TDI_OE;
    }
    ctx->regs->PINS = hold_pins;

    /* Reset FIFO pointers to 0 with run_en=0, load loop body into mem[0..n_cmds-1], then arm loop! */
    ctx->regs->CTRL = AGPX_CTRL_SOFT_RST;
    for (volatile uint32_t i = 0U; i < 32U; ++i) {
    }
    ctx->regs->CTRL = 0U;
    for (volatile uint32_t i = 0U; i < 16U; ++i) {
    }
    ctx->regs->PACE_PERIOD = period_cyc;
    ctx->regs->LOOP_COUNT  = loop_count;
    for (uint16_t i = 0U; i < n_cmds; ++i) {
        ctx->regs->CMD_PUSH = cmds[i];
    }
    ctx->regs->CTRL = ((uint32_t)(n_cmds & 0x0FU) << 4) | AGPX_CTRL_LOOP_EN | AGPX_CTRL_RUN_EN;
    /* Let OP_CFG (cmds[0]) execute (~3 fab_clk cycles) before releasing RAW_EN hold. */
    for (volatile uint32_t i = 0U; i < 8U; ++i) {
    }
    ctx->regs->PINS = base_pins;
    return true;
}

void ag32_dbg_fpga_paced_stop(ag32_dbg_fpga_t *ctx)
{
    if (!ctx->present) {
        return;
    }
    const uint32_t base_pins = ctx->nrst_lo ? AGPX_PIN_NRST_LO : 0U;
    uint32_t hold_pins = base_pins | AGPX_PIN_RAW_EN | AGPX_PIN_SWCLK_OE;
    if (ctx->active_mode == AGPX_MODE_JTAG) {
        hold_pins |= AGPX_PIN_SWDIO_OE | AGPX_PIN_TDI_OE;
    }
    /* Stop fetching new commands (run_en=0, loop_en=0), let in-flight wire transaction retire cleanly! */
    ctx->regs->CTRL = 0U;
    (void)wait_idle(ctx);
    ctx->regs->PINS = hold_pins;

    /* Cleanly reset TX/RX FIFO pointers (clearing leftover loop commands) and restore OP_CFG. */
    ctx->regs->CTRL = AGPX_CTRL_SOFT_RST;
    for (volatile uint32_t i = 0U; i < 32U; ++i) {
    }
    ctx->regs->CTRL = AGPX_CTRL_RUN_EN;
    for (volatile uint32_t i = 0U; i < 16U; ++i) {
    }
    (void)push_word(ctx, agpx_cmd_cfg(ctx->clk_div, ctx->active_mode,
                                      ctx->orun_en ? 1U : 0U,
                                      ctx->nrst_lo ? 1U : 0U, ctx->retry_cnt));
    (void)wait_idle(ctx);
    ctx->regs->PINS = base_pins;
}

uint16_t ag32_dbg_fpga_rx_avail(const ag32_dbg_fpga_t *ctx)
{
    return ctx->present ? fifo_rx_avail(ctx) : 0U;
}

uint32_t ag32_dbg_fpga_rx_pop(ag32_dbg_fpga_t *ctx)
{
    return ctx->present ? ctx->regs->RSP_POP : 0U;
}
