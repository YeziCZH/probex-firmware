/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * 0-LUT 240 MHz ITIM PL061 GPIO Bit-Bang Fallback Debug Engine for AG32.
 *
 * Automatically takes over whenever the FPGA bitstream does not expose the
 * AGPX accelerator (e.g. bare AG32 MCU flash without FPGA bitstream, or when
 * an onboard debugger's host FPGA is dynamically hot-switched to another slot).
 *
 * Supports:
 *   - ARM CoreSight SWD (single-word & line reset / raw sequence)
 *   - 4-Wire JTAG (ARM / RISC-V / Raw packed pair scan)
 *   - WCH 2-Wire RVSWD & 1-Wire SDI (cycle-accurate ITIM timing)
 */
#ifndef PROBEX_AG32_DBG_GPIO_H
#define PROBEX_AG32_DBG_GPIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uintptr_t gpio_base;
    uint32_t  sysclk_hz;
    uint32_t  half_cyc;
    uint32_t  q_cyc;
    uint32_t  sdi_t_cyc;
    uint8_t   swdio_bit;
    uint8_t   swclk_bit;
    uint8_t   nrst_bit;
    uint8_t   tdi_bit;
    uint8_t   tdo_bit;
    bool      nrst_lo;
} ag32_dbg_gpio_t;

void ag32_dbg_gpio_init(ag32_dbg_gpio_t *ctx, uintptr_t gpio_base, uint32_t sysclk_hz,
                        uint8_t swdio_bit, uint8_t swclk_bit, uint8_t nrst_bit,
                        uint8_t tdi_bit, uint8_t tdo_bit);
void ag32_dbg_gpio_set_clock(ag32_dbg_gpio_t *ctx, uint32_t hz);
void ag32_dbg_gpio_release(ag32_dbg_gpio_t *ctx);
bool ag32_dbg_gpio_set_nrst(ag32_dbg_gpio_t *ctx, bool assert_low);
bool ag32_dbg_gpio_swj_pins(ag32_dbg_gpio_t *ctx, bool jtag,
                            uint8_t output, uint8_t select, uint8_t *sample);

/* SWD bit-bang primitives */
bool ag32_dbg_gpio_swd_sequence(ag32_dbg_gpio_t *ctx, unsigned bits, bool drive,
                                uint64_t tx, uint64_t *rx);
bool ag32_dbg_gpio_swd_exchange(ag32_dbg_gpio_t *ctx, uint8_t req_byte,
                                bool is_read, bool orun_en,
                                uint32_t *data, uint8_t *ack);

/* JTAG bit-bang primitives */
bool ag32_dbg_gpio_jtag_execute(ag32_dbg_gpio_t *ctx, const uint8_t *cycles,
                                uint8_t *tdo_out, size_t bit_count);

/* WCH 2-wire RVSWD & 1-wire SDI bit-bang primitives */
void ag32_dbg_gpio_rvswd_reset(ag32_dbg_gpio_t *ctx);
bool ag32_dbg_gpio_rvswd_frame(ag32_dbg_gpio_t *ctx, uint8_t addr, bool write,
                               uint32_t *word, uint8_t *ack);
bool ag32_dbg_gpio_rvswd_triple(ag32_dbg_gpio_t *ctx, bool write,
                                uint32_t data[2], uint8_t ack_data[2],
                                uint32_t *abstractcs, uint8_t *ack_cs);
void ag32_dbg_gpio_sdi_reset(ag32_dbg_gpio_t *ctx);
bool ag32_dbg_gpio_sdi_frame(ag32_dbg_gpio_t *ctx, uint8_t addr, bool write,
                             uint32_t *word);

#endif /* PROBEX_AG32_DBG_GPIO_H */
