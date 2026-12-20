// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>

/* HPM5301 IOC pad numbers for the SDK-independent host test. */
#define IOC_PAD_PA04 4U
#define IOC_PAD_PA05 5U
#define IOC_PAD_PA07 7U
#define IOC_PAD_PA31 31U
#define IOC_PAD_PY00 448U
#include "hslink_pro/revision.h"

static void test_v10(uint32_t otp)
{
    const hslink_revision_t rev = hslink_decode_revision(otp);
    assert(rev.version == 0x010000U);
    assert(rev.power_en_pin == IOC_PAD_PA31);
    assert(rev.port_en_pin == HSLINK_PIN_NONE);
    assert(rev.uart_en_pin == HSLINK_PIN_NONE && rev.uart_rts_pin == IOC_PAD_PA07);
    assert(rev.rgb_bitbang && rev.srst_active_low && !rev.tvcc_out_adc);
    assert(rev.pwm_mv != NULL);
    for (unsigned mv = 1700U; mv <= 5000U; ++mv)
        assert(rev.pwm_mv(mv) == (mv < 4997U ? 4997U - mv : 0U));
}

static void test_v11_and_v12(void)
{
    const hslink_revision_t v11 = hslink_decode_revision(0x01010000U);
    const hslink_revision_t v121 = hslink_decode_revision(0x01020100U);
    assert(v11.rgb_bitbang && !v11.srst_active_low);
    assert(v11.uart_rts_pin == IOC_PAD_PA07);
    assert(!v121.rgb_bitbang && !v121.srst_active_low);
    assert(v121.uart_rts_pin == IOC_PAD_PA05 && v121.uart_en_pin == HSLINK_PIN_NONE);
    assert(v121.port_en_pin == IOC_PAD_PA04 && v121.power_en_pin == IOC_PAD_PA31);
    assert(!v11.tvcc_out_adc && !v121.tvcc_out_adc);
    assert(v121.pwm_mv(3300U) == 1697U);
    assert(v121.pwm_mv(5000U) == 0U);
}

static void test_v13_selection(void)
{
    for (unsigned patch = 0U; patch <= 255U; ++patch) {
        const uint32_t version = 0x010300U | patch;
        const hslink_revision_t rev = hslink_decode_revision((version << 8U) | 0xffU);
        assert(rev.version == version);
        assert(rev.port_en_pin == IOC_PAD_PA31 && rev.power_en_pin == IOC_PAD_PY00);
        assert(rev.uart_en_pin == IOC_PAD_PA04 && rev.uart_rts_pin == IOC_PAD_PA05);
        assert(!rev.rgb_bitbang && !rev.srst_active_low && rev.tvcc_out_adc);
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
    test_v10(0U);
    test_v10(0x01000000U);
    test_v10(0x010000ffU);
    test_v11_and_v12();
    test_v13_selection();
    test_v131_feedback();
    return 0;
}
