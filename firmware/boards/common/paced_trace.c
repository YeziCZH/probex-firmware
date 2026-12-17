/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "paced_trace.h"

#include "probex_pal.h"
#include "probex_protocol.h"

enum { trace_size = 160U, record_size = 8U, header_size = 8U };

/* Frame-level events only. The AHB SRAM log leaves the DLM and hot sample
 * record layout intact. IRQ masking serializes the three event producers. */
static struct {
    struct {
        uint32_t cycles;
        uint16_t event;
        uint16_t detail;
    } events[trace_size];
    uint32_t start;
    uint16_t count;
} s_trace __attribute__((section(".ahb_sram.paced_trace")));

static volatile bool s_trace_enabled;
static uint16_t s_trace_lead = UINT16_MAX;
uint32_t g_paced_trace_tick_max;
uint32_t g_paced_trace_late_pc;
int16_t g_paced_trace_late_slack;
uint16_t g_paced_trace_late_entry_to_sample;

void paced_trace_set_lead(uint16_t cycles)
{
    s_trace_lead = cycles;
}

uint16_t paced_trace_lead(uint16_t default_cycles)
{
    return s_trace_lead == UINT16_MAX ? default_cycles : s_trace_lead;
}

void paced_trace_start(uint32_t period_us)
{
    const uint32_t irq = probex_pal_irq_lock();
    s_trace.start = probex_pal_cycles32_now();
    s_trace.count = 0U;
    g_paced_trace_tick_max = 0U;
    g_paced_trace_late_pc = 0U;
    s_trace_enabled = true;
    probex_pal_irq_unlock(irq);
    paced_trace_event(PACED_TRACE_START, (uint16_t)period_us);
}

PROBER_DEBUG_RAMFUNC
void paced_trace_event(uint16_t event, uint16_t detail)
{
    if (!s_trace_enabled)
        return;
    const uint32_t irq = probex_pal_irq_lock();
    if (s_trace_enabled && s_trace.count < trace_size) {
        const uint16_t index = s_trace.count++;
        s_trace.events[index].cycles = probex_pal_cycles32_now() - s_trace.start;
        s_trace.events[index].event = event;
        s_trace.events[index].detail = detail;
    }
    probex_pal_irq_unlock(irq);
}

uint16_t paced_trace_read(uint8_t *body, uint16_t capacity)
{
    if (capacity < header_size)
        return 0U;

    const uint32_t irq = probex_pal_irq_lock();
    uint16_t recorded = 0U;
    if (s_trace_enabled) {
        /* Keep the ISR maximum even if a long capture filled the event log. */
        uint16_t index = s_trace.count < trace_size - 4U ? s_trace.count : trace_size - 5U;
        if (g_paced_trace_late_pc != 0U) {
            s_trace.events[index].event = PACED_TRACE_LATE_PC_LOW;
            s_trace.events[index].detail = (uint16_t)g_paced_trace_late_pc;
            s_trace.events[index++].cycles = 0U;
            s_trace.events[index].event = PACED_TRACE_LATE_PC_HIGH;
            s_trace.events[index].detail = (uint16_t)(g_paced_trace_late_pc >> 16U);
            s_trace.events[index++].cycles = 0U;
            s_trace.events[index].event = PACED_TRACE_LATE_ENTRY_SLACK;
            s_trace.events[index].detail = (uint16_t)g_paced_trace_late_slack;
            s_trace.events[index++].cycles = 0U;
            s_trace.events[index].event = PACED_TRACE_LATE_ENTRY_TO_SAMPLE;
            s_trace.events[index].detail = g_paced_trace_late_entry_to_sample;
            s_trace.events[index++].cycles = 0U;
        }
        s_trace.events[index].cycles = probex_pal_cycles32_now() - s_trace.start;
        s_trace.events[index].event = PACED_TRACE_TICK_MAX;
        s_trace.events[index].detail = (uint16_t)(g_paced_trace_tick_max > UINT16_MAX ?
                                                   UINT16_MAX : g_paced_trace_tick_max);
        recorded = index + 1U;
    }
    s_trace_enabled = false;
    probex_pal_irq_unlock(irq);
    uint16_t count = (capacity - header_size) / record_size;
    if (count > recorded)
        count = recorded;
    /* Header is Hz, returned count, recorded count. Each little-endian record
     * is elapsed cycles, event ID and detail. The cycle counter wraps at 32 bits. */
    probex_store_le32(body, probex_pal_cycles_hz());
    probex_store_le16(body + 4U, count);
    probex_store_le16(body + 6U, recorded);
    for (uint16_t index = 0U; index < count; ++index) {
        uint8_t *record = body + header_size + index * record_size;
        probex_store_le32(record, s_trace.events[index].cycles);
        probex_store_le16(record + 4U, s_trace.events[index].event);
        probex_store_le16(record + 6U, s_trace.events[index].detail);
    }
    return header_size + count * record_size;
}
