/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_io.h"

#include "hpm_otp_drv.h"

uint32_t hslink_hardware_version(void)
{
    /* OTP word 70 stores major, minor, patch and a reserved byte. */
    const uint32_t version = otp_read_from_shadow(70U) >> 8U;
    return version != 0U ? version : 0x010000U;
}
