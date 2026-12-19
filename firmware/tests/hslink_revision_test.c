// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>
#include "hslink_pro_v121/revision.h"

static void test_v10_through_v12(void)
{
    const hslink_revision_t blank = hslink_decode_revision(0U);
    const hslink_revision_t v11 = hslink_decode_revision(0x01010000U);
    const hslink_revision_t v121 = hslink_decode_revision(0x01020100U);

    assert(blank.version == 0x010000U && blank.rgb_bitbang && blank.srst_active_low);
    assert(v11.rgb_bitbang && !v11.srst_active_low);
    assert(!v121.rgb_bitbang && !v121.srst_active_low);
    assert(blank.pwm_mv && v11.pwm_mv && v121.pwm_mv);
    assert(blank.pwm_mv(3300U) == 1697U && v11.pwm_mv(3300U) == 1697U);
    assert(v121.port_en_pin == 4U && !v121.power_en_py00);
    assert(v121.pwm_mv(3300U) == 1697U);
    assert(v121.pwm_mv(5000U) == 0U);
}

static void test_v13_selection(void)
{
    for (unsigned patch = 0U; patch <= 255U; ++patch) {
        const uint32_t version = 0x010300U | patch;
        const hslink_revision_t rev = hslink_decode_revision((version << 8U) | 0xffU);
        assert(rev.version == version);
        assert(rev.port_en_pin == 31U && rev.power_en_py00);
        assert(!rev.rgb_bitbang && !rev.srst_active_low);
        assert((rev.pwm_mv != NULL) == (patch == 1U));
    }
}

static void test_v131_feedback(void)
{
    const hslink_revision_t rev = hslink_decode_revision(0x01030100U);
    assert(rev.pwm_mv != NULL);
    /* Independent reference from the voltage equation on the power sheet. */
    for (unsigned mv = 1700U; mv <= 5000U; ++mv) {
        const double pwm = 3390.64539007092 - 0.425531914893617 * mv;
        assert(rev.pwm_mv(mv) == (uint32_t)(pwm + 0.5));
    }
    assert(rev.pwm_mv(0U) == 3300U);
    assert(rev.pwm_mv(UINT16_MAX) == 0U);
}

int main(void)
{
    test_v10_through_v12();
    test_v13_selection();
    test_v131_feedback();
    return 0;
}
