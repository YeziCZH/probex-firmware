/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_hal.h"
#include "cdc_uart_bridge.h"
#include "probex_pal.h"
#include "probex_sched.h"
#include "probex_usb.h"
#include "probex_watchdog.h"
#include "probex_stream.h"
#include "tunnel_dispatch.h"

#ifdef PROBEX_BOOT_DEBUG
#define PROBEX_MAIN_MARK(v) (*(volatile uint32_t *)0x0127FFF0U = (v))
#else
#define PROBEX_MAIN_MARK(v) ((void)0)
#endif

_Noreturn void probex_fatal_reset(uint32_t cause, uint32_t pc, uint32_t value)
{
    probex_pal_fatal_reset(cause, pc, value);
}

void probex_watchdog_progress(void)
{
    probex_pal_watchdog_kick();
}

static PROBER_DEBUG_RAMFUNC void run_usb(probex_rt_poll_t sample_poll)
{
    if (sample_poll != NULL && probex_stream_is_active())
        sample_poll(true);
    probex_usb_poll(sample_poll);
    probex_watchdog_progress();
}

static PROBER_DEBUG_RAMFUNC void run_board(probex_rt_poll_t sample_poll)
{
    (void)sample_poll;
    if (probex_board_poll(cdc_uart_bridge_is_open())) {
        cdc_uart_bridge_reset();
        probex_protocol_engine_reset();
    }
}

static PROBER_DEBUG_RAMFUNC void run_cdc(probex_rt_poll_t sample_poll)
{
    const probex_bootloader_t destination = probex_usb_take_reboot_request();
    if (destination != PROBEX_BOOTLOADER_NONE) {
        (void)probex_board_enter_bootloader(destination);
    }
    cdc_uart_bridge_poll(sample_poll);
}

static void run_led(probex_rt_poll_t sample_poll)
{
    (void)sample_poll;
    probex_status_led_poll();
}

static probex_task_t g_probex_foreground_tasks[] = {
    {.run = run_usb},
    {.run = run_board, .wcet_us = 15U},
    {.run = probex_protocol_engine_poll},
    {.run = run_cdc},
    /* Legacy boards send a 24-bit WS2812 frame at 1.25 us per bit. */
    {.run = run_led, .wcet_us = 40U},
};

#ifdef PROBEX_SCHED_AUDIT
void probex_sched_task_peaks(uint32_t cycles[PROBEX_SCHED_AUDIT_TASKS], bool clear)
{
    _Static_assert(sizeof(g_probex_foreground_tasks) / sizeof(g_probex_foreground_tasks[0]) ==
                   PROBEX_SCHED_AUDIT_TASKS, "Audit task count");
    for (size_t i = 0U; i < PROBEX_SCHED_AUDIT_TASKS; ++i) {
        cycles[i] = g_probex_foreground_tasks[i].max_observed_cycles;
        if (clear) {
            g_probex_foreground_tasks[i].max_observed_cycles = 0U;
        }
    }
}
#endif

static PROBER_DEBUG_RAMFUNC _Noreturn void run_foreground(void)
{
    const uint32_t hz = probex_pal_cycles_hz();
    const uint32_t cycles_per_us = hz / 1000000U + (hz % 1000000U != 0U);
    while (1) {
        const probex_rt_source_t *source = probex_stream_rt_source();
        probex_sched_run(g_probex_foreground_tasks,
                         sizeof(g_probex_foreground_tasks) / sizeof(g_probex_foreground_tasks[0]),
                         source, cycles_per_us);
    }
}

int main(void)
{
    uintptr_t usb_reg_base = 0U;

    probex_board_init();
#ifdef PROBEX_USB_ONLY_TEST
    PROBEX_MAIN_MARK(0x11111111U);
    probex_pal_usb_hw_init(PROBER_USB_BUS_ID, &usb_reg_base);
    PROBEX_MAIN_MARK(0x22222222U);
    probex_usb_init(PROBER_USB_BUS_ID, usb_reg_base);
    PROBEX_MAIN_MARK(0x33333333U);
    while (1) {
        probex_usb_poll(NULL);
        PROBEX_MAIN_MARK(0x44444444U);
    }
#else
    probex_pal_watchdog_start();
    probex_status_led_init();
    cdc_uart_bridge_init();
    probex_protocol_engine_init();

#ifdef PROBEX_BOOT_DEBUG
    probex_board_debug_log("usb hw init begin\n");
#endif
    probex_pal_usb_hw_init(PROBER_USB_BUS_ID, &usb_reg_base);
#ifdef PROBEX_BOOT_DEBUG
    probex_board_debug_log("usb hw init ok\n");
#endif
    probex_usb_init(PROBER_USB_BUS_ID, usb_reg_base);
#ifdef PROBEX_BOOT_DEBUG
    probex_board_debug_log("usb device init ok\n");
#endif
    probex_board_mark_boot_success();
    run_foreground();
#endif
}
