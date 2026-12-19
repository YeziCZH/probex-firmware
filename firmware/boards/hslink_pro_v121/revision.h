/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HSLINK_REVISION_H
#define PROBEX_HSLINK_REVISION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t version;
    uint32_t (*pwm_mv)(uint16_t target_mv); /* NULL keeps the target port disabled. */
    uint8_t port_en_pin; /* GPIOA */
    bool power_en_py00;
    bool rgb_bitbang;
    bool srst_active_low;
} hslink_revision_t;

static inline uint32_t hslink_clamp_pwm_mv(int32_t mv)
{
    if (mv <= 0)
        return 0U;
    return mv > 3300 ? 3300U : (uint32_t)mv;
}

static inline uint32_t hslink_v121_pwm_mv(uint16_t target_mv)
{
    return hslink_clamp_pwm_mv(4997 - (int32_t)target_mv);
}

/* Power.kicad_sch, v1.3.1. R4 connects FB to TRANS_VCC, R5 to the PWM
 * filter and R6 to ground. Scale by R4*R6 to round just once. */
static inline uint32_t hslink_v131_pwm_mv(uint16_t target_mv)
{
    enum { fb_mv = 1229, r4 = 47, r5 = 20, r6 = 15 }; /* kOhm */
    const int32_t scale = r4 * r6;
    const int32_t offset = fb_mv * (scale + r5 * r6 + r4 * r5);
    return hslink_clamp_pwm_mv((offset - r5 * r6 * target_mv + scale / 2) / scale);
}

static inline hslink_revision_t hslink_decode_revision(uint32_t otp)
{
    /* OTP word 70 is major.minor.patch.reserved. Treat blank OTP as v1.0. */
    const uint32_t stored = otp >> 8U;
    const uint32_t version = stored ? stored : 0x010000U;
    const uint32_t family = version >> 8U;
    hslink_revision_t rev = {
        .version = version,
        .pwm_mv = hslink_v121_pwm_mv,
        .port_en_pin = 4U,
        .rgb_bitbang = family == 0x0100U || family == 0x0101U,
        .srst_active_low = family == 0x0100U,
    };
    if (family == 0x0103U) {
        rev.port_en_pin = 31U;
        rev.power_en_py00 = true;
        /* Keep PORT_EN and P_EN low on unverified 1.3.x revisions. */
        rev.pwm_mv = version == 0x010301U ? hslink_v131_pwm_mv : NULL;
    }
    return rev;
}

#endif
