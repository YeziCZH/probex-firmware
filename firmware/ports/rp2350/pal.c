// SPDX-License-Identifier: BSD-3-Clause
#include "probex_pal.h"
#include "hardware/watchdog.h"
#include "pico/unique_id.h"
#include <string.h>

uint32_t probex_pal_cycles_hz(void) { return 150000000U; }
uint64_t probex_pal_timer_ticks(void) { return time_us_64(); }
uint32_t probex_pal_timer_hz(void) { return 1000000U; }
void probex_pal_delay_us(uint32_t us) { busy_wait_us_32(us); }

uint32_t probex_pal_take_reset_flags(void)
{
    return watchdog_caused_reboot() ? PROBEX_RESET_REASON_WATCHDOG : 0;
}

size_t probex_pal_read_uid_words(uint32_t *words, size_t capacity)
{
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    size_t count = sizeof(id.id) / sizeof(*words);
    if (count > capacity)
        count = capacity;
    if (count)
        memcpy(words, id.id, count * sizeof(*words));
    return count;
}

/* Scratch 4..7 are reserved for SDK reboot and boot ROM handoff. */
#define FAULT_MAGIC 0x50584654U
void probex_pal_fault_write(uint32_t cause, uint32_t pc, uint32_t value)
{
    watchdog_hw->scratch[0] = 0;
    watchdog_hw->scratch[1] = cause;
    watchdog_hw->scratch[2] = pc;
    watchdog_hw->scratch[3] = value;
    watchdog_hw->scratch[0] = FAULT_MAGIC;
}

bool probex_pal_fault_read(uint32_t *cause, uint32_t *pc, uint32_t *value, bool clear)
{
    if (watchdog_hw->scratch[0] != FAULT_MAGIC)
        return false;
    if (cause) *cause = watchdog_hw->scratch[1];
    if (pc) *pc = watchdog_hw->scratch[2];
    if (value) *value = watchdog_hw->scratch[3];
    if (clear) watchdog_hw->scratch[0] = 0;
    return true;
}

void probex_pal_watchdog_start(void) { watchdog_enable(8000, true); }
void probex_pal_watchdog_kick(void) { watchdog_update(); }

_Noreturn void probex_pal_fatal_reset(uint32_t cause, uint32_t pc, uint32_t value)
{
    probex_pal_fault_write(cause, pc, value);
    watchdog_reboot(0, 0, 0);
    for (;;) tight_loop_contents();
}

void probex_pal_usb_hw_init(uint8_t busid, uintptr_t *reg_base)
{
    (void)busid;
    *reg_base = USBCTRL_REGS_BASE; /* CherryUSB initializes the controller and IRQ. */
}
