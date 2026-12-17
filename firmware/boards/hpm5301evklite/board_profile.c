/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_hal.h"
#include "board_common.h"

void probex_board_init(void)
{
    evk_board_common_init(false);
}
