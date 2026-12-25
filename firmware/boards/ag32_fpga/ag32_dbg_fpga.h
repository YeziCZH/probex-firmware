/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Clean, self-contained AG32 FPGA Asynchronous Command Streamer driver.
 * Talks exclusively to the frozen AGPX ABI (`fpga_abi.h`, MAGIC=0x50584147)
 * with explicit context state and zero ProbeX protocol coupling.
 */
#ifndef PROBEX_AG32_DBG_FPGA_H
#define PROBEX_AG32_DBG_FPGA_H

#include "fpga_abi.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    agpx_regs_t *regs;
    bool         present;
    uint32_t     fab_hz;
    uint32_t     caps;
    uint16_t     tx_depth_w;
    uint16_t     rx_depth_w;
    uint32_t     clk_div;
    uint8_t      active_mode;
    bool         orun_en;
    bool         nrst_lo;
    uint8_t      retry_cnt;
} ag32_dbg_fpga_t;

void     ag32_dbg_fpga_init(ag32_dbg_fpga_t *ctx, uintptr_t mmio_base);
bool     ag32_dbg_fpga_probe(ag32_dbg_fpga_t *ctx);
void     ag32_dbg_fpga_soft_reset(ag32_dbg_fpga_t *ctx);
void     ag32_dbg_fpga_release(ag32_dbg_fpga_t *ctx);

/* Configure bus mode (AGPX_MODE_*) and target clock in Hz; returns actual Hz. */
uint32_t ag32_dbg_fpga_configure(ag32_dbg_fpga_t *ctx, uint8_t mode, uint32_t hz,
                                 bool orun_en, uint8_t retry_cnt);

/* Runtime 8-pin hardware crossbar remap (`PIN_MUX` @ 0x30) - zero Supra needed */
bool     ag32_dbg_fpga_set_pin_mux(ag32_dbg_fpga_t *ctx, uint32_t pin_mux);
uint32_t ag32_dbg_fpga_get_pin_mux(const ag32_dbg_fpga_t *ctx);

/* Direct nSRST & SWJ_PINS control */
bool     ag32_dbg_fpga_set_nrst(ag32_dbg_fpga_t *ctx, bool assert_low);
bool     ag32_dbg_fpga_swj_pins(ag32_dbg_fpga_t *ctx, bool jtag,
                                uint8_t output, uint8_t select, uint8_t *sample);

/* SWD operations (single, burst, line reset, raw sequence) */
bool     ag32_dbg_fpga_swd_line_reset(ag32_dbg_fpga_t *ctx);
bool     ag32_dbg_fpga_swd_raw_out(ag32_dbg_fpga_t *ctx, unsigned bits, uint64_t tx);
bool     ag32_dbg_fpga_swd_raw_in(ag32_dbg_fpga_t *ctx, unsigned bits, uint64_t *rx);
bool     ag32_dbg_fpga_swd_xfer_word(ag32_dbg_fpga_t *ctx, uint8_t req_byte,
                                     bool is_read, uint32_t *word, uint8_t *ack);
bool     ag32_dbg_fpga_swd_burst(ag32_dbg_fpga_t *ctx, uint8_t req_byte,
                                 bool is_read, unsigned words,
                                 const uint32_t *wr_words, uint32_t *rd_words,
                                 uint8_t *last_ack, unsigned *done_words);

/* JTAG operations (TMS nav, shift IR/DR, packed 2-bit/clk raw scan) */
bool     ag32_dbg_fpga_jtag_tms(ag32_dbg_fpga_t *ctx, unsigned bits, uint32_t tms_lsb);
bool     ag32_dbg_fpga_jtag_shift(ag32_dbg_fpga_t *ctx, unsigned bits,
                                  bool tms_val, bool tms_last, bool cap_tdo,
                                  uint32_t tdi, uint32_t *tdo);
bool     ag32_dbg_fpga_arm_jtag_scan35(ag32_dbg_fpga_t *ctx, uint64_t request,
                                       bool bypass, uint64_t *response);
bool     ag32_dbg_fpga_jtag_execute(ag32_dbg_fpga_t *ctx, const uint8_t *cycles,
                                    uint8_t *tdo_out, size_t bit_count);
unsigned ag32_dbg_fpga_arm_jtag_mem_batch(ag32_dbg_fpga_t *ctx, bool bypass,
                                          unsigned words, const uint8_t *write,
                                          uint8_t *read, unsigned extra_idle,
                                          uint8_t *ack);

/* WCH 2-wire RVSWD & 1-wire SDI operations */
bool     ag32_dbg_fpga_rvswd_reset(ag32_dbg_fpga_t *ctx);
bool     ag32_dbg_fpga_rvswd_xfer(ag32_dbg_fpga_t *ctx, uint8_t addr, bool write,
                                  uint32_t *word, uint8_t *ack);
bool     ag32_dbg_fpga_rvswd_pair(ag32_dbg_fpga_t *ctx, uint8_t addr0, bool write0,
                                  uint32_t *word0, uint8_t *ack0,
                                  uint8_t addr1, uint32_t *word1, uint8_t *ack1);
bool     ag32_dbg_fpga_rvswd_triple(ag32_dbg_fpga_t *ctx, bool write,
                                    uint32_t data[2], uint8_t ack_data[2],
                                    uint32_t *abstractcs, uint8_t *ack_cs);
void     ag32_dbg_fpga_sdi_reset(ag32_dbg_fpga_t *ctx, uint32_t sysclk_hz);
bool     ag32_dbg_fpga_sdi_frame(ag32_dbg_fpga_t *ctx, uint32_t sdi_t_cyc,
                                 uint8_t addr, bool write, uint32_t *word);

/* Hardware-paced zero-jitter loop sampler */
bool     ag32_dbg_fpga_paced_start(ag32_dbg_fpga_t *ctx, uint32_t period_cyc,
                                   uint16_t loop_count, const uint32_t *cmds,
                                   uint16_t n_cmds);
void     ag32_dbg_fpga_paced_stop(ag32_dbg_fpga_t *ctx);
uint16_t ag32_dbg_fpga_rx_avail(const ag32_dbg_fpga_t *ctx);
uint32_t ag32_dbg_fpga_rx_pop(ag32_dbg_fpga_t *ctx);

#endif /* PROBEX_AG32_DBG_FPGA_H */
