// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "hardware/sync.h"
#include "hardware/timer.h"

/* Keep the per-record loop out of XIP flash, including the first result store. */
#define PROBEX_DAP_BATCH_RAMFUNC __attribute__((noinline, section(".time_critical.dap_batch")))

static inline uint32_t probex_pal_irq_lock(void) { return save_and_disable_interrupts(); }
static inline void probex_pal_irq_unlock(uint32_t state) { restore_interrupts(state); }

/* Use the same epoch for short deadlines and long captures, including wraps. */
static inline uint64_t probex_pal_cycles_now(void) { return time_us_64() * 150u; }
static inline uint32_t probex_pal_cycles32_now(void) { return time_us_32() * 150u; }
