/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_PACED_ENGINE_H
#define PROBEX_PACED_ENGINE_H

#include "probex_stream.h"

enum {
    PROBEX_PACED_SLOT_FREE,
    PROBEX_PACED_SLOT_FILLING,
    PROBEX_PACED_SLOT_READY,
    PROBEX_PACED_SLOT_COPYING,
    PROBEX_PACED_SLOT_MAX = 14U,
};

typedef struct {
    volatile uint8_t state[PROBEX_PACED_SLOT_MAX];
    uint8_t capacity;
    uint8_t read;
    uint8_t write;
} probex_paced_slots_t;

/** Select the paced profile from the qualified cadence and backend bound.
 * @param[in] clock_hz Debug wire frequency.
 * @param[in] period_us Microseconds per complete group.
 * @param[in] words Number of words acquired in consecutive timer releases.
 * @param[in] bounded Whether the request fits one prepared address window.
 * @param[in] extended_single_word Allow the qualified 30 MHz single-word cadence from 10 to 100 us.
 * @param[in] cpu_hz Counter frequency for the backend cost.
 * @param[in] word_cycles Worst-case CPU budget to acquire one word.
 * @return The timer tick in microseconds, or zero for cooperative sampling.
 */
unsigned probex_paced_timer_tick(uint32_t clock_hz, unsigned period_us, unsigned words,
                                 bool bounded, bool extended_single_word, uint32_t cpu_hz, uint32_t word_cycles);

/** Reset the slot queue with one slot already owned by the producer.
 * @param[out] slots Queue state.
 * @param[in] capacity Number of physical slots (1 through PROBEX_PACED_SLOT_MAX).
 */
void probex_paced_slots_init(probex_paced_slots_t *slots, uint8_t capacity);
/** Reserve the next slot for the only producer.
 * @param[in,out] slots Queue state.
 * @return Reserved slot or capacity if the ring is full.
 */
uint8_t probex_paced_slots_reserve(probex_paced_slots_t *slots);
/** Inspect the oldest completed slot without releasing it.
 * @param[in] slots Queue state.
 * @return Oldest completed slot or capacity when there is no complete slot.
 */
uint8_t probex_paced_slots_ready(const probex_paced_slots_t *slots);
/** Publish a complete slot to the consumer.
 * @param[in,out] slots Queue state.
 * @param[in] slot Filled slot.
 */
void probex_paced_slots_publish(probex_paced_slots_t *slots, uint8_t slot);
/** Release the oldest slot after its last use.
 * @param[in,out] slots Queue state.
 * @param[in] slot Consumed slot.
 */
void probex_paced_slots_release(probex_paced_slots_t *slots, uint8_t slot);

/* Arm and RISC-V both prime USB/UART for 100 us before the first timer release. */
static inline bool probex_paced_io_warmed(uint32_t started, uint32_t now, uint32_t cpu_hz)
{
    return now - started >= cpu_hz / 10000U;
}

static inline unsigned probex_paced_next_slot(unsigned slot, unsigned capacity)
{
    ++slot;
    return slot == capacity ? 0U : slot;
}

static inline bool probex_paced_buffer_full(unsigned produced, unsigned sent, unsigned frame, unsigned slots)
{
    return produced - sent >= slots * frame;
}

static inline unsigned probex_paced_frame_limit(unsigned response, unsigned header, unsigned storage, unsigned stride)
{
    if (response < header || stride == 0U)
        return 0U;
    const unsigned wire = (response - header) / stride;
    const unsigned local = storage / stride;
    return wire < local ? wire : local;
}

#endif
