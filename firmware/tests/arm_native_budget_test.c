/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "tunnel_arm_native.c"

int main(void)
{
    assert(tunnel_arm_native_actions() == 0x1ffeU);
    uint8_t body[28] = {ARM_NATIVE_APV2, ARM_NATIVE_STEP_REGS};
    tunnel_frame_t frame = {.body = body, .body_length = 24U};
    probex_store_le64(body + 16, UINT64_C(0x100009000));
    assert(valid_request(ARM_NATIVE_STEP_REGS, 0, 1, 0, &frame));
    assert(!valid_request(ARM_NATIVE_STEP_REGS, 0, 0, 0, &frame));
    assert(valid_request(ARM_NATIVE_READ_REGS, 0, 0, 0, &frame));
    assert(!valid_request(ARM_NATIVE_INSTALL, 0, 1, 0, &frame));
    frame.body_length = 28U;
    body[24] = ARM_POINT_ACCESS;
    body[26] = 32;
    assert(valid_request(ARM_NATIVE_INSTALL, 0, 1, 0x2000, &frame));
    assert(!valid_request(ARM_NATIVE_INSTALL, 0, 1, 0x2001, &frame));
    frame.body_length = 24U;
    assert(valid_request(ARM_NATIVE_REMOVE, 0, 2, 1, &frame));
    assert(valid_request(ARM_NATIVE_INVENTORY, 0, 0, 0, &frame));
    body[16] = 1;
    assert(!valid_request(ARM_NATIVE_STEP_REGS, 0, 1, 0, &frame));
    body[16] = 0;
    frame.body_length = 16;
    assert(!valid_request(ARM_NATIVE_STEP_REGS, 0, 1, 0, &frame));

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
