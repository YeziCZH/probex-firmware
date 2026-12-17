/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_BOARD_COMMON_H
#define PROBEX_BOARD_COMMON_H

#include <stdbool.h>
#include <stdint.h>

_Noreturn void probex_board_reset_to_rom_isp(void);
void evk_board_common_init(bool reclock_pll0_720m);

#endif
