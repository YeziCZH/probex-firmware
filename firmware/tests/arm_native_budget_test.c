/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "tunnel_arm_native.c"

int main(void)
{
    const uint8_t actions[] = {ARM_NATIVE_INSTALL, ARM_NATIVE_REMOVE};
    for (unsigned i = 0U; i < sizeof(actions); ++i) {
        assert(native_budget_ms(actions[i], 0U, 100000U, true) == 160U);
        assert(native_budget_ms(actions[i], 0U, 100000U, false) == 80U);
        assert(native_budget_ms(actions[i], 0U, 500000U, true) == 32U);
        assert(native_budget_ms(actions[i], 0U, 30000000U, true) == 20U);
    }
    assert(native_budget_ms(ARM_NATIVE_STEP, 0U, 100000U, true) == 20U);
    assert(native_budget_ms(ARM_NATIVE_WAIT, 7U, 100000U, true) == 7U);
    return 0;
}
