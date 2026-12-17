/* SPDX-License-Identifier: BSD-3-Clause */

#ifndef PROBEX_CPU_TRACE_H
#define PROBEX_CPU_TRACE_H

#include <stddef.h>
#include <stdint.h>

#define PROBEX_CPU_TRACE_MAGIC 0x54435850u /* "PXCT", little-endian */
#define PROBEX_CPU_TRACE_VERSION 1u
#define PROBEX_CPU_TRACE_RECORD_BYTES 32u
#define PROBEX_CPU_TRACE_TASK_NONE UINT16_MAX

typedef enum {
    PROBEX_CPU_EVENT_TASK_SWITCH = 1,
    PROBEX_CPU_EVENT_ISR_ENTER = 2,
    PROBEX_CPU_EVENT_ISR_EXIT = 3,
    PROBEX_CPU_EVENT_MARKER = 4,
    PROBEX_CPU_EVENT_TASK_READY = 5,
    PROBEX_CPU_EVENT_TASK_BLOCKED = 6,
    PROBEX_CPU_EVENT_TASK_SUSPENDED = 7,
} probex_cpu_trace_kind_t;

typedef enum {
    PROBEX_CPU_TASK_UNKNOWN = 0,
    PROBEX_CPU_TASK_RUNNING = 1,
    PROBEX_CPU_TASK_READY = 2,
    PROBEX_CPU_TASK_BLOCKED = 3,
    PROBEX_CPU_TASK_SUSPENDED = 4,
} probex_cpu_trace_state_t;

/*
 * Fixed-size record emitted by an RTOS trace hook. The natural field
 * alignment gives a 32-byte record on all supported C11 compilers; the
 * static assertions below make an ABI mismatch a compile error.
 */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t kind;
    uint64_t sequence;
    uint64_t timestamp_cycles;
    uint16_t task_id;
    uint8_t core_id;
    uint8_t state;
    uint32_t arg;
} probex_cpu_trace_record_t;

_Static_assert(sizeof(probex_cpu_trace_record_t) == PROBEX_CPU_TRACE_RECORD_BYTES,
               "probex_cpu_trace_record_t must remain 32 bytes");
_Static_assert(offsetof(probex_cpu_trace_record_t, sequence) == 8,
               "unexpected sequence offset");
_Static_assert(offsetof(probex_cpu_trace_record_t, timestamp_cycles) == 16,
               "unexpected timestamp offset");
_Static_assert(offsetof(probex_cpu_trace_record_t, task_id) == 24,
               "unexpected task_id offset");

#endif
