/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_LITE_TINYUF2_CONFIG_H
#define PROBEX_LITE_TINYUF2_CONFIG_H

#include "board_api.h"

#undef UF2_PRODUCT_NAME
#ifdef UF2_PRODUCT_NAME_OVERRIDE
#define UF2_PRODUCT_NAME UF2_PRODUCT_NAME_OVERRIDE
#else
#define UF2_PRODUCT_NAME "ProbeX Lite UF2"
#endif
#undef USB_PRODUCT
#define USB_PRODUCT UF2_PRODUCT_NAME

#endif
