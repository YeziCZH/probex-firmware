/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_io.h"

#include "hpm_otp_drv.h"

static hslink_revision_t s_revision;

void hslink_detect_hardware(void)
{
    s_revision = hslink_decode_revision(otp_read_from_shadow(70U));
}

const hslink_revision_t *hslink_revision(void)
{
    return &s_revision;
}

uint32_t hslink_hardware_version(void)
{
    return s_revision.version;
}
