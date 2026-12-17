/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_cdc_copy_audit.h"

#include "cdc_uart_bridge.h"
#include "probex_memory.h"
#include "probex_pal.h"

enum {
    copies, bytes, wall_sum, irq_sum, preempted, net_max, wall_max,
    irq_at_max, irq_max, length_at_max, first_at_max, src_mod4_at_max, dst_mod4_at_max
};

_Static_assert(dst_mod4_at_max + 1U == PROBEX_CDC_COPY_AUDIT_FIELDS, "CDC audit layout");
static uint32_t s_rows[PROBEX_CDC_COPY_AUDIT_BUCKETS][PROBEX_CDC_COPY_AUDIT_FIELDS];
static volatile bool s_active;
static uint32_t s_copy_start;
static uint32_t s_irq_depth;
static uint32_t s_irq_start;
static uint32_t s_irq_cycles;

PROBER_DEBUG_RAMFUNC
void probex_cdc_copy_audit_irq_enter(void)
{
    if (s_active && s_irq_depth++ == 0U) {
        s_irq_start = probex_pal_cycles32_now();
    }
}

PROBER_DEBUG_RAMFUNC
void probex_cdc_copy_audit_irq_leave(void)
{
    if (s_active && s_irq_depth != 0U && --s_irq_depth == 0U) {
        s_irq_cycles += probex_pal_cycles32_now() - s_irq_start;
    }
}

PROBER_DEBUG_RAMFUNC
bool probex_cdc_copy_audit_begin(void)
{
    const uint32_t irq = probex_pal_irq_lock();
    const bool start = !s_active;
    if (start) {
        s_irq_depth = 0U;
        s_irq_cycles = 0U;
        s_active = true;
        s_copy_start = probex_pal_cycles32_now();
    }
    probex_pal_irq_unlock(irq);
    return start;
}

PROBER_DEBUG_RAMFUNC
void probex_cdc_copy_audit_end(const void *source, const void *destination, size_t length, size_t first)
{
    const uint32_t irq = probex_pal_irq_lock();
    const uint32_t wall = probex_pal_cycles32_now() - s_copy_start;
    const uint32_t preemption = s_irq_cycles;
    s_active = false;
    probex_pal_irq_unlock(irq);

    const uintptr_t src = (uintptr_t)source;
    const uintptr_t dst = (uintptr_t)destination;
    const bool wrap = first != length;
    const bool unaligned = ((src | dst) & 3U) != 0U || (wrap && ((src + first) & 3U) != 0U);
    const unsigned bucket = (length != 512U) | ((unsigned)unaligned << 1U) | ((unsigned)wrap << 2U);
    uint32_t *const row = s_rows[bucket];
    const uint32_t net = wall - preemption;
    ++row[copies];
    row[bytes] += (uint32_t)length;
    row[wall_sum] += wall;
    row[irq_sum] += preemption;
    row[preempted] += preemption != 0U;
    if (net > row[net_max]) {
        row[net_max] = net;
    }
    if (preemption > row[irq_max]) {
        row[irq_max] = preemption;
    }
    if (wall > row[wall_max]) {
        row[wall_max] = wall;
        row[irq_at_max] = preemption;
        row[length_at_max] = (uint32_t)length;
        row[first_at_max] = (uint32_t)first;
        row[src_mod4_at_max] = (uint32_t)(src & 3U);
        row[dst_mod4_at_max] = (uint32_t)(dst & 3U);
    }
}

void cdc_uart_copy_audit_peaks(
    uint32_t rows[PROBEX_CDC_COPY_AUDIT_BUCKETS][PROBEX_CDC_COPY_AUDIT_FIELDS], bool clear)
{
    const uint32_t irq = probex_pal_irq_lock();
    probex_memcpy(rows, s_rows, sizeof(s_rows));
    if (clear) {
        probex_memset(s_rows, 0, sizeof(s_rows));
    }
    probex_pal_irq_unlock(irq);
}
