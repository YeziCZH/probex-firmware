// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>
#include "akalink_lite/status_led.h"

int main(void)
{
    akalink_vtref_t ref = {0};
    akalink_leds_t leds = {0};
    assert(akalink_led_state(false, false, &ref) == PROBEX_STATUS_LED_OFF);
    assert(akalink_led_state(true, false, &ref) == PROBEX_STATUS_LED_ERROR);
    for (unsigned i = 0; i < 3; ++i) {
        akalink_vtref_update(&ref, true, 20U);
    }
    assert(akalink_led_state(true, true, &ref) == PROBEX_STATUS_LED_WAIT_TARGET);
    akalink_led_update(&leds, PROBEX_STATUS_LED_WAIT_TARGET, 499U, true);
    assert(leds.blue && !leds.yellow);
    akalink_led_update(&leds, PROBEX_STATUS_LED_WAIT_TARGET, 500U, false);
    assert(!leds.blue && !leds.yellow);
    akalink_vtref_update(&ref, true, 3300U);
    akalink_vtref_update(&ref, true, 3300U);
    assert(akalink_led_state(true, true, &ref) == PROBEX_STATUS_LED_READY);
    const uint32_t start = UINT32_MAX - 40U;
    for (unsigned i = 0; i < 400; ++i) {
        akalink_led_update(&leds, PROBEX_STATUS_LED_READY, start + i, i < 300U);
        assert(leds.blue && leds.yellow == (i < 320U && i % 160U < 80U));
    }
    akalink_led_update(&leds, PROBEX_STATUS_LED_READY, 900U, true);
    akalink_led_update(&leds, PROBEX_STATUS_LED_READY, 979U, false);
    assert(leds.blue && leds.yellow);
    akalink_led_update(&leds, PROBEX_STATUS_LED_READY, 980U, false);
    assert(leds.blue && !leds.yellow);
    akalink_vtref_update(&ref, true, 5100U);
    akalink_vtref_update(&ref, true, 5100U);
    assert(akalink_led_state(true, true, &ref) == PROBEX_STATUS_LED_READY);
    akalink_vtref_update(&ref, true, 5100U);
    assert(akalink_led_state(true, true, &ref) == PROBEX_STATUS_LED_ERROR);
    akalink_led_update(&leds, PROBEX_STATUS_LED_ERROR, 990U, true);
    assert(!leds.blue && leds.yellow);
    akalink_led_update(&leds, PROBEX_STATUS_LED_OFF, 991U, true);
    assert(!leds.blue && !leds.yellow);
    akalink_vtref_update(&ref, false, 0U);
    assert(akalink_led_state(true, true, &ref) == PROBEX_STATUS_LED_ERROR);
    return 0;
}
