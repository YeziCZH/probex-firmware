/* SPDX-License-Identifier: BSD-3-Clause */
#include <string.h>
#include "probex_pal.h"
#include "probex_usb_latency.h"
#include "tunnel_riscv_debug.h"

#ifndef PROBEX_USB_STOP_ROWS
#define PROBEX_USB_STOP_ROWS 400U
#endif

/* Lab-only 0x7e provider. Keep the measured reply unchanged. The fourth
 * timestamp uses the existing IN callback to bound host wakeup latency.
 * Subtract mcycle values modulo 2^32 (less than one wrap per request). */
typedef struct {
    uint16_t tag;
    uint8_t opcode;
    uint8_t stages;
    uint32_t out, reply, submit, complete;
} stop_row_t;

/* The HPM5300 build places rows after the aligned USB buffers. Arming
 * resets the header and every published row is initialized in full. */
#ifdef PROBEX_USB_STOP_ROWS_IN_DLM
__attribute__((section(".fast_ram.non_init")))
#endif
static struct stop_trace {
    uint32_t magic, cpu_hz, count, dropped;
    stop_row_t rows[PROBEX_USB_STOP_ROWS];
} s_trace;
_Static_assert(sizeof(s_trace) <= 8180U && sizeof(stop_row_t) == 20U, "trace must fit one reply");

static volatile bool s_enabled;
static stop_row_t *volatile s_pending[16];
static stop_row_t *volatile s_in;

static inline bool is_stop(uint8_t tunnel, uint8_t opcode)
{
    return tunnel == PROBER_TUNNEL_RISCV_DEBUG &&
           (opcode == RISCV_DEBUG_OP_STOP_SNAPSHOT || opcode == RISCV_DEBUG_OP_WAIT_STOP_SNAPSHOT);
}

static inline stop_row_t *lookup(uint16_t tag, uint8_t opcode, uint8_t stages)
{
    stop_row_t *row = s_pending[tag & 15U];
    if (row == NULL || row->tag != tag || row->opcode != opcode || row->stages != stages) {
        ++s_trace.dropped;
        return NULL;
    }
    return row;
}

PROBER_DEBUG_RAMFUNC
void probex_usb_stop_reply(uint8_t tunnel, uint8_t opcode, uint16_t tag)
{
    if (s_enabled && is_stop(tunnel, opcode)) {
        const uint32_t now = probex_pal_cycles32_now();
        stop_row_t *row = lookup(tag, opcode, 1U);
        if (row != NULL) {
            row->reply = now;
            row->stages = 2U;
        }
    }
}

PROBER_DEBUG_RAMFUNC
void probex_usb_latency_mark(enum probex_usb_stage stage, const uint8_t *header)
{
    if (!s_enabled) {
        return;
    }
    if (stage == PROBEX_USB_COMPLETE) {
        stop_row_t *row = s_in;
        if (row != NULL) {
            row->complete = probex_pal_cycles32_now();
            row->stages = 4U;
            s_in = NULL;
        }
        return;
    }
    if (header == NULL || !is_stop(header[0], header[6])) {
        return;
    }
    const uint32_t now = probex_pal_cycles32_now();
    const uint16_t tag = header[2] | ((uint16_t)header[3] << 8U);
    if (stage == PROBEX_USB_OUT) {
        if (s_trace.count >= PROBEX_USB_STOP_ROWS || s_pending[tag & 15U] != NULL) {
            ++s_trace.dropped;
            return;
        }
        stop_row_t *row = &s_trace.rows[s_trace.count++];
        *row = (stop_row_t){.tag = tag, .opcode = header[6], .stages = 1U, .out = now};
        s_pending[tag & 15U] = row;
    } else if (stage == PROBEX_USB_SUBMIT) {
        stop_row_t *row = lookup(tag, header[6], 2U);
        if (row != NULL) {
            row->submit = now;
            row->stages = 3U;
            s_pending[tag & 15U] = NULL;
            s_in = row;
        }
    }
}

void probex_board_jtag_lab_arm_trace(uint8_t mode)
{
    const uint32_t irq = probex_pal_irq_lock();
    s_enabled = false;
    s_in = NULL;
    for (unsigned i = 0; i < 16U; ++i) {
        s_pending[i] = NULL;
    }
    s_trace.magic = 0x31545355U; /* UST1 */
    s_trace.cpu_hz = probex_pal_cycles_hz();
    s_trace.count = s_trace.dropped = 0U;
    s_enabled = mode == 3U;
    probex_pal_irq_unlock(irq);
}

uint16_t probex_board_jtag_lab_snapshot(uint8_t *body, uint16_t limit)
{
    if (!s_enabled) {
        return 0U;
    }
    s_enabled = false;
    const size_t size = offsetof(struct stop_trace, rows) +
                        s_trace.count * sizeof(stop_row_t);
    if (size > limit) {
        return 0U;
    }
    memcpy(body, &s_trace, size);
    return (uint16_t)size;
}
