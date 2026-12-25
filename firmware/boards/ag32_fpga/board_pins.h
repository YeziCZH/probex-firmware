/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Central board pinout table for AG32 ProbeX (standalone FPGA or onboard debugger).
 * Retargeting to a different AG32VF407/VH407 board only requires editing this file
 * and the matching pin lines in fpga/ag32_fpga/build_ag32_fpga.py.
 */
#ifndef PROBEX_AG32_BOARD_PINS_H
#define PROBEX_AG32_BOARD_PINS_H

#include <stdint.h>

#ifndef PROBEX_AG32_HOST_TEST
#include "alta.h"

/* PL061 GPIO port used by the 0-LUT 200 MHz ITIM GPIO bit-bang fallback backend
 * (also serves as the onboard WCH/ARM debug port when another FPGA profile is loaded). */
#ifndef AG32_DBG_GPIO_BASE
#define AG32_DBG_GPIO_BASE      ((uintptr_t)GPIO8)
#define AG32_DBG_GPIO_APB_MASK  APB_MASK_GPIO8
#endif

/* Bit assignments inside AG32_DBG_GPIO_BASE (PL061 8-bit port):
 *   bit 0: SWDIO / TMS   (PIN_44 on reference AG32VF407 board)
 *   bit 1: SWCLK / TCK   (PIN_41)
 *   bit 2: nSRST         (PIN_38, open-drain)
 *   bit 3: TDI           (PIN_98, optional for 4-wire JTAG fallback)
 *   bit 4: TDO           (optional input for 4-wire JTAG fallback)
 */
#ifndef AG32_DBG_PIN_SWDIO_BIT
#define AG32_DBG_PIN_SWDIO_BIT  (1U << 0)
#endif
#ifndef AG32_DBG_PIN_SWCLK_BIT
#define AG32_DBG_PIN_SWCLK_BIT  (1U << 1)
#endif
#ifndef AG32_DBG_PIN_NRST_BIT
#define AG32_DBG_PIN_NRST_BIT   (1U << 2)
#endif
#ifndef AG32_DBG_PIN_TDI_BIT
#define AG32_DBG_PIN_TDI_BIT    (1U << 3)
#endif
#ifndef AG32_DBG_PIN_TDO_BIT
#define AG32_DBG_PIN_TDO_BIT    (1U << 4)
#endif

#endif /* PROBEX_AG32_HOST_TEST */

/* =========================================================================
 * Runtime C-Configurable 8-Pin FPGA Crossbar (`PIN_MUX` @ 0x30)
 *
 * Edit these pad indices (0..7) in C or via `-DAG32_FPGA_PAD_*=N` to remap
 * debug pins WITHOUT installing AGM Supra or rebuilding the FPGA bitstream!
 *
 * Prebuilt bitstream `dbg_pad[0..7]` physical pin mapping by package:
 *   Pad | AGRV2KL100 (LQFP100) | AGRV2KL48 (LQFP48) | AGRV2KQ32 (QFN32)
 *   ----+----------------------+--------------------+-------------------
 *    0  | PIN_4                | PIN_15 (PA5)       | PIN_12 (PA5)
 *    1  | PIN_3                | PIN_17 (PA7)       | PIN_14 (PA7)
 *    2  | PIN_2                | PIN_16 (PA6)       | PIN_13 (PA6)
 *    3  | PIN_7                | PIN_14 (PA4)       | PIN_11 (PA4)
 *    4  | PIN_15               | PIN_18 (PB0)       | PIN_15
 *    5  | PIN_1                | PIN_19 (PB1)       | PIN_10 (PA3)
 *    6  | PIN_5                | PIN_13 (PA3)       | PIN_9  (PA2)
 *    7  | PIN_16               | PIN_12 (PA2)       | PIN_8  (PA1)
 * ========================================================================= */
#ifndef AG32_FPGA_PAD_SWCLK
#define AG32_FPGA_PAD_SWCLK     0U
#endif
#ifndef AG32_FPGA_PAD_SWDIO
#define AG32_FPGA_PAD_SWDIO     1U
#endif
#ifndef AG32_FPGA_PAD_TDI
#define AG32_FPGA_PAD_TDI       2U
#endif
#ifndef AG32_FPGA_PAD_TDO
#define AG32_FPGA_PAD_TDO       3U
#endif
#ifndef AG32_FPGA_PAD_NRST
#define AG32_FPGA_PAD_NRST      4U
#endif
#ifndef AG32_FPGA_PAD_NTRST
#define AG32_FPGA_PAD_NTRST     5U
#endif
#ifndef AG32_FPGA_PAD_DIR
#define AG32_FPGA_PAD_DIR       6U
#endif

/* Board identity & clock defaults (actual CPU & FPGA Hz are queried at runtime) */
#define AG32_BOARD_CPU_HZ        160000000UL
#define AG32_BOARD_FPGA_SWD_MAX  20000000UL
#define AG32_BOARD_FPGA_JTAG_MAX 20000000UL
#define AG32_BOARD_GPIO_SWD_MAX  10000000UL

#endif /* PROBEX_AG32_BOARD_PINS_H */
