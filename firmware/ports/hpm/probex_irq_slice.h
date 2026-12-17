/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_IRQ_SLICE_H
#define PROBEX_IRQ_SLICE_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    /* Take one bounded slice and return true, or return false immediately
     * while waiting for work. State that survives a slice belongs here. */
    bool (*step)(void *state);
    void *state;
} probex_slice_task_t;

/* Call from one timer IRQ. The caller initializes next to zero and keeps
 * the task table fixed until that IRQ is stopped. */
static inline void probex_slice_dispatch(const probex_slice_task_t *tasks, size_t count, size_t *next)
{
    for (size_t i = 0U; i < count; ++i) {
        const size_t index = *next;
        *next = index + 1U == count ? 0U : index + 1U;
        if (tasks[index].step(tasks[index].state)) {
            return;
        }
    }
}

#endif
