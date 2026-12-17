/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "tunnel_control.c"

static uint8_t links;

bool debug_transport_type_available(debug_transport_type_t type)
{
    return (links & (1U << (type - 1U))) != 0U;
}

uint32_t tunnel_arm_native_actions(void)
{
    return 0x3feU;
}

uint32_t tunnel_rv32_native_actions(void)
{
    return 0x7fU;
}

int main(void)
{
    probex_session_t session = {.hello_complete = true, .host_max_rx_body = 12U};
    tunnel_reply_t reply = {0};
    for (links = 0; links < 64U; ++links) {
        const uint8_t rv = links & 0x33U;
        const uint8_t actions = rv ? 0xffU : 0U;
        const uint8_t expected[] = {0x2a, 0, 1, 12, rv, 0, 0xfe, 3, 0, 0, actions, actions, 0, 0};
        assert(handle_native_debug_caps(&session, &reply) == PROBER_STATUS_OK);
        assert(reply.body_length == 12U);
        assert(memcmp(&reply, expected, sizeof(expected)) == 0);
    }
    session.host_max_rx_body = 10U;
    assert(handle_native_debug_caps(&session, &reply) == PROBER_STATUS_OVERFLOW);
    assert(reply.body_length == 0U);
    return 0;
}
