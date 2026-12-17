/* SPDX-License-Identifier: BSD-3-Clause */

#ifndef PROBEX_CPU_STATS_H
#define PROBEX_CPU_STATS_H

#include <stddef.h>
#include <stdint.h>

#define PROBEX_CPU_STATS_MAGIC 0x53435850u /* "PXCS", little-endian */
#define PROBEX_CPU_STATS_VERSION 1u
#define PROBEX_CPU_STATS_TASK_MAX 16u
#define PROBEX_CPU_STATS_BYTES 192u

typedef enum {
    PROBEX_CPU_STATS_TASK_UNKNOWN = 0,
    PROBEX_CPU_STATS_TASK_RUNNING = 1,
    PROBEX_CPU_STATS_TASK_READY = 2,
    PROBEX_CPU_STATS_TASK_BLOCKED = 3,
    PROBEX_CPU_STATS_TASK_SUSPENDED = 4,
} probex_cpu_stats_state_t;

/*
 * Snapshot periodically written by an RTOS/bare-metal resource hook. This is
 * intentionally separate from the event stream: event timestamps provide the
 * scheduler timeline, while this block carries high-water/resource state.
 */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t task_count;
    uint64_t sequence;
    uint32_t clock_hz;
    uint32_t core_id;
    uint64_t uptime_cycles;
    uint64_t idle_cycles;
    uint64_t isr_cycles;
    uint64_t isr_latency_cycles;
    uint32_t context_switches;
    uint32_t stack_free_bytes;
    uint32_t heap_used_bytes;
    uint32_t heap_free_bytes;
    uint16_t task_id[PROBEX_CPU_STATS_TASK_MAX];
    uint16_t task_priority[PROBEX_CPU_STATS_TASK_MAX];
    uint16_t task_stack_free[PROBEX_CPU_STATS_TASK_MAX];
    uint8_t task_state[PROBEX_CPU_STATS_TASK_MAX];
    uint8_t reserved[8];
} probex_cpu_stats_t;

_Static_assert(sizeof(probex_cpu_stats_t) == PROBEX_CPU_STATS_BYTES,
               "probex_cpu_stats_t ABI size changed");
_Static_assert(offsetof(probex_cpu_stats_t, sequence) == 8,
               "unexpected CPU stats sequence offset");
_Static_assert(offsetof(probex_cpu_stats_t, task_id) == 72,
               "unexpected CPU stats task array offset");

#endif
