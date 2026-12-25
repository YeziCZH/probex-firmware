/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Frozen Bus-Agnostic ABI for the AG32 FPGA Asynchronous Debug Command Streamer
 * (`dbg_cmd_streamer.v`, MAGIC = 0x50584147 "AGPX").
 *
 * Design principles:
 *   1. Glasgow-style async command/response streaming: host/MCU pushes 32-bit
 *      micro-instructions into CMD_PUSH and drains 32-bit replies from RSP_POP.
 *      Zero polling bubbles between back-to-back SWD/JTAG/RVSWD operations.
 *   2. Bus-agnostic: identical register & micro-op layout over AG32 internal
 *      160 MHz AHB (0x6000_0000) or external host bus wrappers.
 *   3. Runtime auto-detection: if MAGIC != AGPX_MAGIC_VAL, firmware transparently
 *      degrades to 0-LUT ITIM GPIO bit-bang without failing initialization.
 */
#ifndef PROBEX_AG32_FPGA_ABI_H
#define PROBEX_AG32_FPGA_ABI_H

#include <stdint.h>

#define AGPX_MMIO_BASE      0x60000000UL
#define AGPX_MAGIC_VAL      0x50584147UL /* "AGPX" */
#define AGPX_RVSWD_MAGIC    0x52565357UL /* Legacy standalone rvswd_hw "RVSW" */

/* Register word offsets from AGPX_MMIO_BASE */
#define AGPX_REG_MAGIC       0x00U /* RO: 0x50584147 ("AGPX") */
#define AGPX_REG_CAPS        0x04U /* RO: [31:24]ver [23:12]rx_depth_w [11:4]tx_depth_w [3:0]feats */
#define AGPX_REG_CTRL        0x08U /* RW: [0]soft_rst [1]run_en [2]loop_en [3]clr_err [7:4]loop_len_w(1..15) */
#define AGPX_REG_STAT        0x0CU /* RO: [0]busy [1]err [4:2]last_ack [5]par_err [6]tx_full [7]rx_empty [15:8]err_op [16]rx_ovf */
#define AGPX_REG_FIFO_LVL    0x10U /* RO: [31:16]rx_avail_w [15:0]tx_free_w */
#define AGPX_REG_PINS        0x14U /* RW: [31:24]pin_in [15]raw_en [10:8]oe [4:0]out */
#define AGPX_REG_PACE_PERIOD 0x18U /* RW: 16-bit fab_clk (80 MHz) period for hardware-paced loop (0..65535) */
#define AGPX_REG_CYCLE_CNT   0x1CU /* RO: 24-bit free-running fab_clk timestamp counter (pushed via OP_PACE_MARK) */
#define AGPX_REG_CMD_PUSH    0x20U /* WO: push 32-bit micro-instruction or TX payload word */
#define AGPX_REG_RSP_POP     0x24U /* RO: pop 32-bit response / RX data word */
#define AGPX_REG_LOOP_COUNT  0x28U /* RW: 8-bit hardware loop runs (0 = continuous, 1..255 finite) */
#define AGPX_REG_FAB_HZ      0x2CU /* RO: FPGA fabric clock in Hz (80000000) */
#define AGPX_REG_PIN_MUX     0x30U /* RW: 8-pin debug crossbar [20:0] (3b pad index x 7 signals) */

/* Default PIN_MUX: pad0=SWCLK, 1=SWDIO, 2=TDI, 3=TDO, 4=nRST, 5=nTRST, 6=DIR */
#define AGPX_PIN_MUX_DEFAULT 006543210UL

static inline uint32_t agpx_pin_mux(uint8_t swclk_pad, uint8_t swdio_pad,
                                    uint8_t tdi_pad,   uint8_t tdo_pad,
                                    uint8_t nrst_pad,  uint8_t ntrst_pad,
                                    uint8_t dir_pad)
{
    return (((uint32_t)swclk_pad & 7UL) << 0)  |
           (((uint32_t)swdio_pad & 7UL) << 3)  |
           (((uint32_t)tdi_pad   & 7UL) << 6)  |
           (((uint32_t)tdo_pad   & 7UL) << 9)  |
           (((uint32_t)nrst_pad  & 7UL) << 12) |
           (((uint32_t)ntrst_pad & 7UL) << 15) |
           (((uint32_t)dir_pad   & 7UL) << 18);
}

/* CAPS feature bits */
#define AGPX_FEAT_SWD        (1UL << 0)
#define AGPX_FEAT_JTAG       (1UL << 1)
#define AGPX_FEAT_RVSWD      (1UL << 2)
#define AGPX_FEAT_PACED_LOOP (1UL << 3)

/* CTRL bits */
#define AGPX_CTRL_SOFT_RST   (1UL << 0)
#define AGPX_CTRL_RUN_EN     (1UL << 1)
#define AGPX_CTRL_LOOP_EN    (1UL << 2)
#define AGPX_CTRL_CLR_ERR    (1UL << 3)

/* STAT bits */
#define AGPX_STAT_BUSY       (1UL << 0)
#define AGPX_STAT_ERR        (1UL << 1)
#define AGPX_STAT_ACK_SHIFT  2U
#define AGPX_STAT_ACK_MASK   (0x7UL << AGPX_STAT_ACK_SHIFT)
#define AGPX_STAT_PAR_ERR    (1UL << 5)
#define AGPX_STAT_TX_FULL    (1UL << 6)
#define AGPX_STAT_RX_EMPTY   (1UL << 7)
#define AGPX_STAT_RX_OVF     (1UL << 16)

/* PINS register layout (0x14):
 *   Write (valid when streamer idle or raw_en=1):
 *     [0]    swclk_out / tck_out
 *     [1]    swdio_out / tms_out
 *     [2]    tdi_out
 *     [3]    nrst_lo   (1 = drive nRESET LOW, 0 = Hi-Z)
 *     [4]    ntrst_lo  (1 = drive nTRST LOW,  0 = Hi-Z)
 *     [8]    swclk_oe
 *     [9]    swdio_oe
 *     [10]   tdi_oe
 *     [15]   raw_pin_en (1 = direct SWJ_PINS override, 0 = streamer owns pins)
 *   Read ([31:24]):
 *     [24]   swclk_in / tck_in
 *     [25]   swdio_in / tms_in
 *     [26]   tdi_in
 *     [27]   tdo_in
 *     [28]   nrst_in
 *     [29]   ntrst_in
 */
#define AGPX_PIN_SWCLK_OUT   (1UL << 0)
#define AGPX_PIN_SWDIO_OUT   (1UL << 1)
#define AGPX_PIN_TDI_OUT     (1UL << 2)
#define AGPX_PIN_NRST_LO     (1UL << 3)
#define AGPX_PIN_NTRST_LO    (1UL << 4)
#define AGPX_PIN_SWCLK_OE    (1UL << 8)
#define AGPX_PIN_SWDIO_OE    (1UL << 9)
#define AGPX_PIN_TDI_OE      (1UL << 10)
#define AGPX_PIN_RAW_EN      (1UL << 15)

#define AGPX_PIN_IN_SWCLK    (1UL << 24)
#define AGPX_PIN_IN_SWDIO    (1UL << 25)
#define AGPX_PIN_IN_TDI      (1UL << 26)
#define AGPX_PIN_IN_TDO      (1UL << 27)
#define AGPX_PIN_IN_NRST     (1UL << 28)
#define AGPX_PIN_IN_NTRST    (1UL << 29)

/* =========================================================================
 * Micro-Instruction Set (32-bit header word pushed to AGPX_REG_CMD_PUSH)
 *   bits [31:28] = opcode
 * ========================================================================= */
#define AGPX_OP_NOP          0x0UL /* [24]push_marker [15:0]tag -> RSP: {16'h5A00, tag} */
#define AGPX_OP_CFG          0x1UL /* [27:20]retry_cnt [19]nrst_lo [18]orun [17:16]mode [9:0]clk_div */
#define AGPX_OP_SWD_RESET    0x2UL /* Standard SWD >=56 hi + 0xE79E + >=56 hi + 8 lo */
#define AGPX_OP_SWD_RAW      0x3UL /* [24]dir_in [5:0]bits(1..32); +1 WDATA if !dir_in; ->1 RSP if dir_in */
#define AGPX_OP_SWD_XFER     0x4UL /* [27]rd [26]push_stat [25]ign_err [23:16]req [11:0]words_m1 */
#define AGPX_OP_JTAG_SHIFT   0x5UL /* [27]cap_tdo [26]tms_last [25]tms_val [4:0]bits_m1; +1 TDI; ->1 TDO if cap */
#define AGPX_OP_JTAG_TMS     0x6UL /* [27:23]bits_m1(0..22) [22:0]tms_lsb_first (zero extra payload!) */
#define AGPX_OP_JTAG_PAIR    0x7UL /* [27]cap_tdo [11:0]clks_m1; +(clks+15)/16 packed {TDI,TMS} words */
#define AGPX_OP_RVSWD_XFER   0x8UL /* [27:26]subop(1=RD,2=WR,3=RST) [25]1wire [24]push_stat [6:0]addr */
#define AGPX_OP_PACE_MARK    0x9UL /* [24]push_ts [23:0]delay_cyc (0=use PACE_PERIOD); ->1 TS if push_ts */
#define AGPX_OP_ARM_JTAG_DRW 0xAUL /* [27]rd [26]bypass [25:19]extra_idle(0..125) [11:0]words_m1 */

/* CFG mode values ([17:16]) */
#define AGPX_MODE_HIZ        0UL
#define AGPX_MODE_SWD        1UL
#define AGPX_MODE_JTAG       2UL
#define AGPX_MODE_RVSWD      3UL

/* Micro-instruction builder helpers */
static inline uint32_t agpx_cmd_nop(uint16_t tag, uint32_t push_marker)
{
    return (AGPX_OP_NOP << 28) | ((push_marker & 1UL) << 24) | (uint32_t)tag;
}

static inline uint32_t agpx_cmd_cfg(uint32_t clk_div, uint32_t mode,
                                    uint32_t orun, uint32_t nrst_lo, uint32_t retry_cnt)
{
    return (AGPX_OP_CFG << 28) |
           ((retry_cnt & 0xFFUL) << 20) |
           ((nrst_lo & 1UL) << 19) |
           ((orun & 1UL) << 18) |
           ((mode & 3UL) << 16) |
           (clk_div & 0x3FFUL);
}

static inline uint32_t agpx_cmd_swd_reset(void)
{
    return (AGPX_OP_SWD_RESET << 28);
}

static inline uint32_t agpx_cmd_swd_raw(uint32_t dir_in, uint32_t bits)
{
    return (AGPX_OP_SWD_RAW << 28) | ((dir_in & 1UL) << 24) | (bits & 0x3FUL);
}

static inline uint32_t agpx_cmd_swd_xfer(uint32_t is_read, uint32_t push_stat,
                                         uint32_t ignore_err, uint8_t req_byte,
                                         uint32_t words)
{
    uint32_t wm1 = (words > 0U) ? ((words - 1U) & 0xFFFU) : 0U;
    return (AGPX_OP_SWD_XFER << 28) |
           ((is_read & 1UL) << 27) |
           ((push_stat & 1UL) << 26) |
           ((ignore_err & 1UL) << 25) |
           ((uint32_t)req_byte << 16) |
           wm1;
}

static inline uint32_t agpx_cmd_jtag_shift(uint32_t cap_tdo, uint32_t tms_last,
                                           uint32_t tms_val, uint32_t bits)
{
    uint32_t bm1 = (bits > 0U) ? ((bits - 1U) & 0x1FU) : 0U;
    return (AGPX_OP_JTAG_SHIFT << 28) |
           ((cap_tdo & 1UL) << 27) |
           ((tms_last & 1UL) << 26) |
           ((tms_val & 1UL) << 25) |
           bm1;
}

static inline uint32_t agpx_cmd_jtag_tms(uint32_t bits, uint32_t tms_lsb)
{
    uint32_t bm1 = (bits > 0U) ? ((bits - 1U) & 0x1FU) : 0U;
    return (AGPX_OP_JTAG_TMS << 28) | (bm1 << 23) | (tms_lsb & 0x7FFFFFUL);
}

static inline uint32_t agpx_cmd_jtag_pair(uint32_t cap_tdo, uint32_t clocks)
{
    uint32_t cm1 = (clocks > 0U) ? ((clocks - 1U) & 0xFFFU) : 0U;
    return (AGPX_OP_JTAG_PAIR << 28) | ((cap_tdo & 1UL) << 27) | cm1;
}

static inline uint32_t agpx_cmd_rvswd(uint32_t subop, uint32_t is_1wire,
                                      uint32_t push_stat, uint8_t addr)
{
    return (AGPX_OP_RVSWD_XFER << 28) |
           ((subop & 3UL) << 26) |
           ((is_1wire & 1UL) << 25) |
           ((push_stat & 1UL) << 24) |
           ((uint32_t)addr & 0x7FUL);
}

static inline uint32_t agpx_cmd_pace(uint32_t push_ts, uint32_t delay_cyc)
{
    return (AGPX_OP_PACE_MARK << 28) | ((push_ts & 1UL) << 24) | (delay_cyc & 0xFFFFFFUL);
}

static inline uint32_t agpx_cmd_arm_jtag_drw(uint32_t is_read, uint32_t bypass,
                                             uint32_t extra_idle, uint32_t words)
{
    uint32_t wm1       = (words > 0U) ? ((words - 1U) & 0xFFFU) : 0U;
    uint32_t post_clks = (extra_idle > 125U) ? 127U : (extra_idle + 2U);
    return (AGPX_OP_ARM_JTAG_DRW << 28) |
           ((is_read & 1UL) << 27) |
           ((bypass & 1UL) << 26) |
           ((post_clks & 0x7FUL) << 19) |
           wm1;
}

static inline uint32_t agpx_cmd_arm_jtag_drw_stream(uint32_t bypass, uint32_t extra_idle)
{
    return agpx_cmd_arm_jtag_drw(1U, bypass, extra_idle, 1U) | (1UL << 18);
}

/* Status word returned when push_stat=1 on SWD_XFER / RVSWD_XFER:
 *   [2:0]   ack (SWD: 1=OK,2=WAIT,4=FAULT; RVSWD: [1:0] ack_status)
 *   [3]     parity_err
 *   [15:4]  words_completed (1..4095)
 *   [31:16] reserved (0xA500 tag)
 */
#define AGPX_RSP_STAT_ACK(w)      ((uint8_t)((w) & 0x7U))
#define AGPX_RSP_STAT_PAR_ERR(w)  ((((w) >> 3) & 1U) != 0U)
#define AGPX_RSP_STAT_WORDS(w)    (((w) >> 4) & 0xFFFU)

typedef struct {
    volatile uint32_t MAGIC;
    volatile uint32_t CAPS;
    volatile uint32_t CTRL;
    volatile uint32_t STAT;
    volatile uint32_t FIFO_LVL;
    volatile uint32_t PINS;
    volatile uint32_t PACE_PERIOD;
    volatile uint32_t CYCLE_CNT;
    volatile uint32_t CMD_PUSH;
    volatile uint32_t RSP_POP;
    volatile uint32_t LOOP_COUNT;
    volatile uint32_t FAB_HZ;
    volatile uint32_t PIN_MUX;
} agpx_regs_t;

#define AGPX_REGS ((agpx_regs_t *)AGPX_MMIO_BASE)

#endif /* PROBEX_AG32_FPGA_ABI_H */
