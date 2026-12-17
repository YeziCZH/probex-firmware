/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_paced_engine.h"

#include "probex_layout.h"

unsigned probex_paced_timer_tick(uint32_t clock_hz, unsigned period_us, unsigned words,
                                 bool bounded, bool extended_single_word, uint32_t cpu_hz, uint32_t word_cycles)
{
    unsigned tick_us;
    if (clock_hz == 20000000U) {
        tick_us = 6U;
    } else if (clock_hz == 30000000U) {
        tick_us = 5U;
    } else {
        return 0U;
    }
    if (extended_single_word && clock_hz == 30000000U && words == 1U &&
        period_us >= 10U && period_us <= 100U) {
        tick_us = period_us;
    }

    const uint64_t budget = (uint64_t)cpu_hz * tick_us * 65U;
    if (!bounded || words == 0U || words > 4U || period_us != words * tick_us ||
        word_cycles == 0U || (uint64_t)word_cycles * 100000000U > budget) {
        return 0U;
    }
    return tick_us;
}

void probex_paced_slots_init(probex_paced_slots_t *slots, uint8_t capacity)
{
    slots->capacity = capacity;
    slots->read = 0U;
    slots->write = (uint8_t)probex_paced_next_slot(0U, capacity);
    slots->state[0] = PROBEX_PACED_SLOT_FILLING;
    for (unsigned i = 1U; i < capacity; ++i) {
        slots->state[i] = PROBEX_PACED_SLOT_FREE;
    }
}

PROBER_DEBUG_RAMFUNC
uint8_t probex_paced_slots_reserve(probex_paced_slots_t *slots)
{
    const uint8_t slot = slots->write;
    if (slots->state[slot] != PROBEX_PACED_SLOT_FREE)
        return slots->capacity;
    __atomic_signal_fence(__ATOMIC_ACQUIRE);
    slots->state[slot] = PROBEX_PACED_SLOT_FILLING;
    slots->write = (uint8_t)probex_paced_next_slot(slot, slots->capacity);
    return slot;
}

PROBER_DEBUG_RAMFUNC
uint8_t probex_paced_slots_ready(const probex_paced_slots_t *slots)
{
    const uint8_t slot = slots->read;
    if (slots->state[slot] != PROBEX_PACED_SLOT_READY)
        return slots->capacity;
    __atomic_signal_fence(__ATOMIC_ACQUIRE);
    return slot;
}

PROBER_DEBUG_RAMFUNC
void probex_paced_slots_publish(probex_paced_slots_t *slots, uint8_t slot)
{
    __atomic_signal_fence(__ATOMIC_RELEASE);
    slots->state[slot] = PROBEX_PACED_SLOT_READY;
}

PROBER_DEBUG_RAMFUNC
void probex_paced_slots_release(probex_paced_slots_t *slots, uint8_t slot)
{
    slots->read = (uint8_t)probex_paced_next_slot(slot, slots->capacity);
    __atomic_signal_fence(__ATOMIC_RELEASE);
    slots->state[slot] = PROBEX_PACED_SLOT_FREE;
}
