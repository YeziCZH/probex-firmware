/* SPDX-License-Identifier: BSD-3-Clause */

#ifndef PROBEX_CPU_TRACE_HOOKS_H
#define PROBEX_CPU_TRACE_HOOKS_H

#include <stddef.h>
#include <stdint.h>

#include "probex_cpu_stats.h"
#include "probex_cpu_trace.h"

typedef void (*probex_cpu_trace_write_fn)(void *context, const void *data, size_t length);

typedef struct {
    probex_cpu_trace_write_fn write;
    void *context;
    uint64_t sequence;
    uint32_t clock_hz;
    uint8_t core_id;
    uint8_t reserved[3];
} probex_cpu_trace_emitter_t;

static inline void probex_cpu_trace_emitter_init(
    probex_cpu_trace_emitter_t *emitter,
    probex_cpu_trace_write_fn write,
    void *context,
    uint32_t clock_hz,
    uint8_t core_id) {
    emitter->write = write;
    emitter->context = context;
    emitter->sequence = 0;
    emitter->clock_hz = clock_hz;
    emitter->core_id = core_id;
    emitter->reserved[0] = 0;
    emitter->reserved[1] = 0;
    emitter->reserved[2] = 0;
}

static inline void probex_cpu_trace_emit(
    probex_cpu_trace_emitter_t *emitter,
    uint16_t kind,
    uint16_t task_id,
    uint8_t state,
    uint64_t timestamp_cycles,
    uint32_t arg) {
    if (emitter->write == NULL) {
        return;
    }
    probex_cpu_trace_record_t record = {
        .magic = PROBEX_CPU_TRACE_MAGIC,
        .version = PROBEX_CPU_TRACE_VERSION,
        .kind = kind,
        .sequence = ++emitter->sequence,
        .timestamp_cycles = timestamp_cycles,
        .task_id = task_id,
        .core_id = emitter->core_id,
        .state = state,
        .arg = arg,
    };
    emitter->write(emitter->context, &record, sizeof(record));
}

static inline void probex_cpu_stats_init(
    probex_cpu_stats_t *stats,
    uint16_t task_count,
    uint32_t clock_hz,
    uint32_t core_id) {
    *stats = (probex_cpu_stats_t){0};
    stats->magic = PROBEX_CPU_STATS_MAGIC;
    stats->version = PROBEX_CPU_STATS_VERSION;
    stats->task_count = task_count > PROBEX_CPU_STATS_TASK_MAX
                            ? PROBEX_CPU_STATS_TASK_MAX
                            : task_count;
    stats->clock_hz = clock_hz;
    stats->core_id = core_id;
}

static inline void probex_cpu_stats_define_task(
    probex_cpu_stats_t *stats,
    uint16_t slot,
    uint16_t task_id,
    uint16_t priority,
    uint16_t stack_free,
    uint8_t state) {
    if (slot >= PROBEX_CPU_STATS_TASK_MAX) {
        return;
    }
    stats->task_id[slot] = task_id;
    stats->task_priority[slot] = priority;
    stats->task_stack_free[slot] = stack_free;
    stats->task_state[slot] = state;
}

static inline void probex_cpu_stats_publish(probex_cpu_stats_t *stats) {
    ++stats->sequence;
}

#endif
