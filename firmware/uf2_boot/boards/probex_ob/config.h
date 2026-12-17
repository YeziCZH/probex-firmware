/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_OB_TINYUF2_CONFIG_H
#define PROBEX_OB_TINYUF2_CONFIG_H

#include "board_api.h"

/* Match the existing HSLink-Lite TinyUF2 image on ProbeX OB. */
#undef UF2_PRODUCT_NAME
#define UF2_PRODUCT_NAME "HSLink-Lite"
#undef UF2_BOARD_ID
#define UF2_BOARD_ID "HSLink-Lite"
#undef USB_PRODUCT
#define USB_PRODUCT "HSLink-Lite"
#undef USB_PID
#define USB_PID 0x1001U

#endif
