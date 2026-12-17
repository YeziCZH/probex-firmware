/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>

#define main probex_firmware_main
#include "../src/main.c"
#undef main

static unsigned s_usb_polls;
static unsigned s_watchdog_kicks;

void probex_usb_poll(void (*sample_poll)(bool wait))
{
    assert(sample_poll == NULL);
    ++s_usb_polls;
}

bool probex_usb_is_configured(void)
{
    return false;
}

bool probex_stream_is_active(void)
{
    return false;
}

void probex_pal_watchdog_kick(void)
{
    assert(s_usb_polls > s_watchdog_kicks);
    ++s_watchdog_kicks;
}

int main(void)
{
    run_usb(NULL);
    run_usb(NULL);
    assert(s_watchdog_kicks == 2U);
    return 0;
}
