/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Host C11 unit tests for AG32 FPGA Command Streamer driver (`ag32_dbg_fpga.c`)
 * and automatic MAGIC probing / fallback detection.
 */
#include "ag32_dbg_fpga.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_magic_probe_and_fallback_detection(void)
{
    agpx_regs_t mock;
    memset(&mock, 0, sizeof(mock));

    ag32_dbg_fpga_t ctx;
    /* Absent bitstream (MAGIC != AGPX_MAGIC_VAL) must cleanly mark present=false */
    ag32_dbg_fpga_init(&ctx, (uintptr_t)&mock);
    assert(!ctx.present);
    assert(ag32_dbg_fpga_configure(&ctx, AGPX_MODE_SWD, 30000000U, false, 255U) == 0U);

    /* Present AGPX bitstream must expose capabilities and clock divider accurately */
    mock.MAGIC  = AGPX_MAGIC_VAL;
    mock.CAPS   = (1UL << 24) | (512UL << 12) | (255UL << 4) | 0xFUL;
    mock.FAB_HZ = 120000000UL;
    mock.FIFO_LVL = 0x000000FFUL; /* tx_free=255, rx_avail=0 */
    assert(ag32_dbg_fpga_probe(&ctx));
    assert(ctx.present);
    assert(ctx.fab_hz == 120000000UL);
    assert(ctx.tx_depth_w == 256U);
    assert(ctx.rx_depth_w == 512U);

    /* 30 MHz SWD @ 120 MHz fab_clk -> eff_div = 1 */
    const uint32_t act_30m = ag32_dbg_fpga_configure(&ctx, AGPX_MODE_SWD, 30000000U, false, 255U);
    assert(act_30m == 30000000U);
    assert(ctx.clk_div == 1U);
    assert(mock.CMD_PUSH == agpx_cmd_cfg(1U, AGPX_MODE_SWD, 0U, 0U, 255U));

    /* 4 MHz SWD @ 120 MHz fab_clk -> eff_div = 14 */
    const uint32_t act_4m = ag32_dbg_fpga_configure(&ctx, AGPX_MODE_SWD, 4000000U, true, 0U);
    assert(act_4m == 4000000U);
    assert(ctx.clk_div == 14U);
    assert(mock.CMD_PUSH == agpx_cmd_cfg(14U, AGPX_MODE_SWD, 1U, 0U, 0U));

    /* 10 MHz 2-wire RVSWD (4-phase) @ 120 MHz -> div = 2 */
    const uint32_t act_rv = ag32_dbg_fpga_configure(&ctx, AGPX_MODE_RVSWD, 10000000U, false, 0U);
    assert(act_rv == 10000000U);
    assert(ctx.clk_div == 2U);
}

static void test_command_word_encoding_and_pins(void)
{
    assert(agpx_cmd_nop(0x1234U, 1U) == 0x01001234UL);
    assert(agpx_cmd_swd_xfer(1U, 1U, 0U, 0x9FU, 4U) == 0x4C9F0003UL);
    assert(agpx_cmd_swd_xfer(0U, 1U, 0U, 0xBBU, 4U) == 0x44BB0003UL);
    assert(agpx_cmd_jtag_shift(1U, 1U, 0U, 32U) == 0x5C00001FUL);
    assert(agpx_cmd_jtag_tms(5U, 0x1FU) == 0x6200001FUL);
    assert(agpx_cmd_jtag_pair(1U, 16U) == 0x7800000FUL);
    assert(agpx_cmd_rvswd(2U, 0U, 1U, 0x04U) == 0x89000004UL);
    assert(agpx_cmd_pace(1U, 0U) == 0x91000000UL);

    agpx_regs_t mock;
    memset(&mock, 0, sizeof(mock));
    mock.MAGIC    = AGPX_MAGIC_VAL;
    mock.FAB_HZ   = 120000000UL;
    mock.FIFO_LVL = 0x000100FFUL; /* tx_free=255, rx_avail=1 */
    mock.PINS     = AGPX_PIN_IN_SWCLK | AGPX_PIN_IN_SWDIO | AGPX_PIN_IN_TDO | AGPX_PIN_IN_NRST;

    ag32_dbg_fpga_t ctx;
    ag32_dbg_fpga_init(&ctx, (uintptr_t)&mock);
    assert(ctx.present);

    uint8_t sample = 0U;
    assert(ag32_dbg_fpga_swj_pins(&ctx, true, 0x83U, 0x83U, &sample));
    assert((sample & 0x8BU) == 0x8BU); /* SWCLK | SWDIO | TDO | nRST */
    assert((mock.PINS & AGPX_PIN_RAW_EN) != 0U);

    /* Hardware-paced start encodes loop length and enables loop + run */
    const uint32_t loop_cmds[3] = {
        agpx_cmd_cfg(1U, AGPX_MODE_SWD, 0U, 0U, 255U),
        agpx_cmd_pace(1U, 0U),
        agpx_cmd_swd_xfer(1U, 0U, 0U, 0x9FU, 1U),
    };
    assert(ag32_dbg_fpga_paced_start(&ctx, 350U, 4U, loop_cmds, 3U));
    assert(mock.PACE_PERIOD == 350U);
    assert(mock.LOOP_COUNT == 4U);
    assert(mock.CTRL == ((3UL << 4) | AGPX_CTRL_LOOP_EN | AGPX_CTRL_RUN_EN));
    /* Hardware width guards (4-bit loop_len, 8-bit loop_count, 16-bit pace_period) */
    assert(!ag32_dbg_fpga_paced_start(&ctx, 350U, 4U, loop_cmds, 16U));
    assert(!ag32_dbg_fpga_paced_start(&ctx, 350U, 256U, loop_cmds, 3U));
    assert(!ag32_dbg_fpga_paced_start(&ctx, 70000U, 4U, loop_cmds, 3U));

    /* Runtime 8-pin Crossbar (PIN_MUX @ 0x30) encoding & write/readback */
    assert(agpx_pin_mux(0U, 1U, 2U, 3U, 4U, 5U, 6U) == AGPX_PIN_MUX_DEFAULT);
    const uint32_t swapped = agpx_pin_mux(7U, 1U, 2U, 3U, 4U, 5U, 6U);
    assert(swapped == 006543217UL);
    assert(ag32_dbg_fpga_set_pin_mux(&ctx, swapped));
    assert(ag32_dbg_fpga_get_pin_mux(&ctx) == swapped);

    /* Fast single-word SWD path: write OK, read OK (2 RX words), and read WAIT abort (1 RX word) */
    uint32_t swd_w = 0x12345678UL;
    uint8_t swd_ack = 0U;
    mock.STAT     = 0U;
    mock.FIFO_LVL = 0x000100FFUL;
    mock.RSP_POP  = 0xA5000011UL; /* words=1, ack=OK(1) */
    assert(ag32_dbg_fpga_swd_xfer_word(&ctx, 0xBBU, false, &swd_w, &swd_ack));
    assert(swd_ack == 1U);

    mock.FIFO_LVL = 0x000200FFUL;
    mock.RSP_POP  = 0xA5000011UL;
    swd_w = 0U;
    swd_ack = 0U;
    assert(ag32_dbg_fpga_swd_xfer_word(&ctx, 0x9FU, true, &swd_w, &swd_ack));
    assert(swd_ack == 1U && swd_w == 0xA5000011UL);

    mock.FIFO_LVL = 0x000100FFUL;
    mock.RSP_POP  = 0xA5000002UL; /* words=0, ack=WAIT(2) */
    swd_ack = 0U;
    assert(!ag32_dbg_fpga_swd_xfer_word(&ctx, 0x9FU, true, &swd_w, &swd_ack));
    assert(swd_ack == 2U);

    /* Zero-stat pipelined read path (ack == NULL): 1 RX word only, flag_push_stat=0 */
    mock.FIFO_LVL = 0x000100FFUL;
    mock.RSP_POP  = 0xCAFEBABEUL;
    swd_w = 0U;
    assert(ag32_dbg_fpga_swd_xfer_word(&ctx, 0x9FU, true, &swd_w, NULL));
    assert(swd_w == 0xCAFEBABEUL);
    assert(mock.CMD_PUSH == agpx_cmd_swd_xfer(1U, 0U, 0U, 0x9FU, 1U));
}

int main(void)
{
    test_magic_probe_and_fallback_detection();
    test_command_word_encoding_and_pins();
    printf("ag32_fpga_stream_test: ALL PASS\n");
    return 0;
}
