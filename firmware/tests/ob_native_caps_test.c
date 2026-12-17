/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "tunnel_control.c"

/* Link the production transport filter and RV32 action mask. */
bool jtag_gpio_is_available(void)
{
    return true;
}

bool cjtag_gpio_is_available(void)
{
    return true;
}

int main(void)
{
    const probex_session_t session = {.hello_complete = true, .host_max_rx_body = 12U};
    tunnel_reply_t reply = {0};
    const uint8_t expected[] = {0x2a, 0, 1, 0, 3, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0};
    assert(handle_native_debug_caps(&session, &reply) == PROBER_STATUS_OK);
    assert(reply.body_length == 12U);
    assert(memcmp(&reply, expected, sizeof(expected)) == 0);
    return 0;
}
