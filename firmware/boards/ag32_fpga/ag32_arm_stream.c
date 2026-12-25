/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Hardware-Paced Continuous ARM Sampling (`ARM_OP_SAMPLE_STREAM 0x10`) on AG32:
 *   - 80 MHz FPGA `dbg_cmd_streamer` (OP_PACE_MARK + OP_SWD_XFER / OP_ARM_JTAG_DRW)
 *     executes the exact hardware sampling grid (12.5 ns resolution, zero drift,
 *     zero USB-ISR jitter) and buffers up to 512 words (256 samples = 1.28 ms @ 200 kS/s)
 *     autonomously in dual-M9K RX FIFO.
 *   - Single-core RV32 CPU drains M9K batches into a 16-block (32 KiB) SRAM ring
 *     queue, applies ProbeX 0x10 Encodings 0..5 (grid + CRC32 + optional ZigZag/XOR/step
 *     compression), and coalesces multiple blocks per chained USB FS Bulk IN transfer.
 */
#include "arm_worker.h"

#include "ag32_dbg_fpga.h"
#include "arm_dap.h"
#include "arm_jtag.h"
#include "board_hal.h"
#include "debug_transport.h"
#include "probex_pal.h"
#include "probex_stream.h"
#include "probex_usb.h"
#include "probex_vendor_tx_slots.h"
#include "tunnel_arm.h"

#include <string.h>

/* Provided by boards/ag32_fpga/board_profile.c */
extern ag32_dbg_fpga_t *ag32_board_fpga_ctx(void);

enum {
    AG32_STREAM_BATCH       = 256U,
    AG32_STREAM_TS_MASK     = 0x00FFFFFFUL,
    AG32_STREAM_BLOCKS      = 16U,  /* 16 x 2052 B = 32.8 KiB SRAM (20.5 ms @ 200 kS/s) */
    AG32_STREAM_GRID_ADAPT  = 4U,
    AG32_STREAM_GRID_RAW    = 5U,
    AG32_STREAM_BURST_MAX   = 3U,   /* 3 x 1049 B = 3147 B <= 4080 B USB FS payload */
    AG32_STREAM_MAX_GRID    = 1031U + 1030U,
};

typedef struct {
    uint32_t first;
    uint32_t records[AG32_STREAM_BATCH][2];
} ag32_stream_block_t;

static ag32_stream_block_t s_blocks[AG32_STREAM_BLOCKS];
static uint32_t            s_crc_table[256];
static bool                s_crc_ready;

static struct {
    bool            active;
    bool            hw_running;
    bool            cancel;
    bool            jtag;
    bool            bypass;
    bool            restore_orun;
    bool            has_prev_ts;
    uint8_t         ap;
    uint8_t         encoding;
    uint8_t         selection;
    uint8_t         period_code;
    uint8_t         lanes;
    uint8_t         requests[4];
    uint32_t        saved_ctrl;
    uint32_t        fab_hz;
    uint32_t        interval;       /* Hardware ticks @ fab_hz (80 MHz -> 400 ticks = 5.000 us) */
    uint32_t        default_period; /* Legacy 10 us period in fab_hz ticks (800 @ 80 MHz) */
    uint32_t        count;          /* Total requested groups (multiple of 256) */
    uint32_t        seen;           /* Loop iterations drained from FPGA (0..count) */
    uint32_t        published;      /* Completed blocks written to s_blocks[] */
    uint32_t        consumed;       /* Completed blocks encoded & handed to USB */
    uint32_t        dropped;        /* Groups discarded due to host USB stall */
    uint32_t        missed;         /* Hardware grid slots missed (overrun) */
    uint32_t        prev_ts;
    uint32_t        queue_depth;
    bool            cur_save;
    ag32_stream_block_t *cur_blk;
    uint32_t        cur_idx;        /* Sample index within current 256-sample block */
    probex_status_t result;
    probex_status_t abort_reason;
} s_st;

static const probex_stream_ops_t s_ops;

static inline ag32_stream_block_t *queue_block(uint32_t index)
{
    if (s_st.lanes <= 1U) {
        return &s_blocks[index & (AG32_STREAM_BLOCKS - 1U)];
    }
    return &s_blocks[(index & ((AG32_STREAM_BLOCKS / 4U) - 1U)) * 4U];
}

static void init_crc_table(void)
{
    if (s_crc_ready) {
        return;
    }
    for (uint32_t i = 0U; i < 256U; ++i) {
        uint32_t crc = i;
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
        }
        s_crc_table[i] = crc;
    }
    s_crc_ready = true;
}

static bool stream_orun(bool restore)
{
    uint32_t ctrl = 0U;
    if (!restore) {
        if (arm_jtag_exchange(6U, &ctrl) != ARM_JTAG_REPLY_OK || (ctrl & 0xB2U) != 0U) {
            return false;
        }
        s_st.saved_ctrl   = ctrl & 0x54FFFF0DUL;
        s_st.restore_orun = (s_st.saved_ctrl & 1UL) != 0U;
        if (!s_st.restore_orun) {
            return true;
        }
    }
    ctrl = restore ? s_st.saved_ctrl : (s_st.saved_ctrl & ~1UL);
    return arm_jtag_exchange(4U, &ctrl) == ARM_JTAG_REPLY_OK &&
           arm_jtag_exchange(6U, &ctrl) == ARM_JTAG_REPLY_OK &&
           (ctrl & 0xB3U) == (uint32_t)(restore ? 1U : 0U);
}

static void stop_hw_and_cleanup(void)
{
    if (!s_st.hw_running) {
        return;
    }
    s_st.hw_running = false;
    ag32_dbg_fpga_t *const fpga = ag32_board_fpga_ctx();
    if (fpga != NULL && fpga->present) {
        ag32_dbg_fpga_paced_stop(fpga);
    }
    if (!probex_usb_protocol_reset_pending()) {
        const probex_status_t end = arm_dap_sample_end(s_st.ap, false);
        if (s_st.result == PROBER_STATUS_OK) {
            s_st.result = end;
        }
        if (s_st.restore_orun && !stream_orun(true)) {
            if (s_st.result == PROBER_STATUS_OK) {
                s_st.result = PROBER_STATUS_IO_FAULT;
            }
        }
    }
}

/* Hot FPGA RX M9K FIFO drainer: pops complete (ts, val[0..lanes-1]) groups into s_blocks[].
 * Because ARM MEM-AP reads are posted by 1 access, iteration k delivers:
 *   - ts[k]     : exact 80 MHz FPGA timestamp of access k
 *   - val[k-1]  : data sampled at access (k-1) (discarded when k == 0)
 * Total loop iterations drained = count + 1, yielding exact 1:1 (ts[i], val[i]) alignment! */
static void drain_fpga(void)
{
    if (!s_st.hw_running) {
        return;
    }
    ag32_dbg_fpga_t *const fpga = ag32_board_fpga_ctx();
    if (fpga == NULL || !fpga->present) {
        s_st.result = PROBER_STATUS_IO_FAULT;
        stop_hw_and_cleanup();
        return;
    }
    agpx_regs_t *const regs = fpga->regs;
    const unsigned words_per_group = 1U + (unsigned)s_st.lanes;

    if (s_st.cancel || probex_usb_protocol_reset_pending()) {
        s_st.result = PROBER_STATUS_CANCELLED;
        stop_hw_and_cleanup();
        return;
    }

    for (;;) {
        const uint16_t avail = (uint16_t)((regs->FIFO_LVL >> 16) & 0xFFFFU);
        if (avail < words_per_group) {
            break;
        }
        const unsigned groups = avail / words_per_group;
        for (unsigned g = 0U; g < groups; ++g) {
            const uint32_t ts = regs->RSP_POP & AG32_STREAM_TS_MASK;
            uint32_t vals[4];
            for (unsigned lane = 0U; lane < s_st.lanes; ++lane) {
                vals[lane] = regs->RSP_POP;
            }

            const uint32_t k = s_st.seen;
            if (k > 0U && k <= s_st.count) {
                /* Retire last lane of sample (k - 1) from lane 0's posted response. */
                if (s_st.cur_save && s_st.cur_blk != NULL) {
                    s_st.cur_blk[s_st.lanes - 1U].records[s_st.cur_idx][1] = vals[0];
                }
                ++s_st.cur_idx;
                if (s_st.cur_idx >= AG32_STREAM_BATCH) {
                    if (s_st.cur_save) {
                        ++s_st.published;
                    }
                    s_st.cur_idx = 0U;
                    s_st.cur_blk = NULL;
                }
            }

            if (k < s_st.count) {
                /* Start new 256-group block on boundary. */
                if (s_st.cur_idx == 0U) {
                    const uint32_t in_use = s_st.published - s_st.consumed;
                    s_st.cur_save = (in_use < s_st.queue_depth);
                    if (s_st.cur_save) {
                        s_st.cur_blk        = queue_block(s_st.published);
                        s_st.cur_blk->first = k;
                    } else {
                        s_st.cur_blk  = NULL;
                        s_st.dropped += AG32_STREAM_BATCH;
                    }
                }
                /* Track missed hardware slots (if target WAIT stretched past pace_period). */
                if (s_st.has_prev_ts && s_st.interval > 0U) {
                    const uint32_t dt = (ts - s_st.prev_ts) & AG32_STREAM_TS_MASK;
                    if (dt >= s_st.interval + (s_st.interval >> 1)) {
                        const uint32_t slots = dt / s_st.interval;
                        if (slots > 1U) {
                            s_st.missed += (slots - 1U);
                        }
                    }
                }
                s_st.prev_ts     = ts;
                s_st.has_prev_ts = true;

                if (s_st.cur_save && s_st.cur_blk != NULL) {
                    s_st.cur_blk->records[s_st.cur_idx][0] = ts;
                    /* For multi-lane banked reads, response[lane] carries value of (lane - 1). */
                    for (unsigned lane = 1U; lane < s_st.lanes; ++lane) {
                        s_st.cur_blk[lane - 1U].records[s_st.cur_idx][1] = vals[lane];
                    }
                }
            }

            ++s_st.seen;
            if (s_st.seen > s_st.count) {
                /* Final posted word val[count - 1] has been retired! */
                stop_hw_and_cleanup();
                return;
            }
        }
    }

    const uint32_t st = regs->STAT;
    if ((st & (AGPX_STAT_ERR | AGPX_STAT_RX_OVF)) != 0U) {
        s_st.result = ((st & AGPX_STAT_RX_OVF) != 0U)
                          ? PROBER_STATUS_OVERFLOW
                          : PROBER_STATUS_IO_FAULT;
        stop_hw_and_cleanup();
    }
}

/* =========================================================================
 * ProbeX 0x10 Block Encoders (wire-compatible with RP2350 Encodings 0..5)
 * ========================================================================= */

static uint32_t stream_crc(const uint8_t *bytes, unsigned length)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0U; i < length; ++i) {
        crc = (crc >> 8) ^ s_crc_table[(crc ^ bytes[i]) & 0xFFU];
    }
    return ~crc;
}

static uint32_t block_crc(const ag32_stream_block_t *b)
{
    return stream_crc((const uint8_t *)b, sizeof(*b));
}

static inline uint32_t change_val(uint32_t prev, uint32_t next, bool use_xor)
{
    if (use_xor) {
        return prev ^ next;
    }
    const uint32_t delta = next - prev;
    return (delta << 1) ^ (0UL - (delta >> 31));
}

static inline unsigned tag_for(uint32_t v)
{
    return (v == 0U) ? 0U : (v <= 0xFFU) ? 1U : (v <= 0xFFFFU) ? 2U : 3U;
}

static inline unsigned bytes_for(unsigned t)
{
    return (t == 3U) ? 4U : t;
}

static uint16_t pack_values(uint8_t *dst, const ag32_stream_block_t *b)
{
    unsigned costs[2] = {0U, 0U};
    for (unsigned i = 1U; i < AG32_STREAM_BATCH; ++i) {
        const uint32_t prev = b->records[i - 1U][1];
        const uint32_t cur  = b->records[i][1];
        costs[0] += bytes_for(tag_for(change_val(prev, cur, false)));
        costs[1] += bytes_for(tag_for(change_val(prev, cur, true)));
    }
    const bool use_xor = (costs[1] < costs[0]);
    enum { TABLE_OFF = 5U, DATA_OFF = TABLE_OFF + (AG32_STREAM_BATCH / 4U) };
    if (DATA_OFF + costs[use_xor ? 1 : 0] >= AG32_STREAM_BATCH * 4U - (s_st.selection ? 0U : 4U)) {
        return 0U;
    }
    probex_store_le32(dst, b->records[0][1]);
    dst[4] = use_xor ? 1U : 0U;
    memset(dst + TABLE_OFF, 0, AG32_STREAM_BATCH / 4U);
    unsigned pos = DATA_OFF;
    for (unsigned i = 1U; i < AG32_STREAM_BATCH; ++i) {
        const uint32_t v = change_val(b->records[i - 1U][1], b->records[i][1], use_xor);
        const unsigned t = tag_for(v);
        dst[TABLE_OFF + (i >> 2)] |= (uint8_t)(t << (2U * (i & 3U)));
        const unsigned n = bytes_for(t);
        for (unsigned j = 0U; j < n; ++j) {
            dst[pos++] = (uint8_t)(v >> (8U * j));
        }
    }
    return (uint16_t)pos;
}

static uint16_t encode_legacy(uint8_t *dst, const ag32_stream_block_t *b)
{
    if (s_st.encoding != 0U) {
        const uint32_t nom = s_st.default_period;
        probex_store_le32(dst, b->first);
        probex_store_le32(dst + 4U, b->records[0][0]);
        unsigned pos = (s_st.encoding == 2U) ? pack_values(dst + 8U, b) : 0U;
        if (pos != 0U) {
            pos += 8U;
            probex_store_le32(dst + pos + AG32_STREAM_BATCH - 1U, block_crc(b));
        }
        for (unsigned i = 0U; i < AG32_STREAM_BATCH; ++i) {
            if (pos == 0U) {
                probex_store_le32(dst + 8U + i * 4U, b->records[i][1]);
            }
            if (i > 0U) {
                const uint32_t dt = (b->records[i][0] - b->records[i - 1U][0]) & AG32_STREAM_TS_MASK;
                if (dt + 128U < nom || dt >= nom + 128U) {
                    goto raw;
                }
                dst[(pos ? pos : 8U + AG32_STREAM_BATCH * 4U) + i - 1U] = (uint8_t)(dt - nom);
            }
        }
        return (uint16_t)(pos ? (pos + AG32_STREAM_BATCH - 1U + 4U)
                              : (8U + AG32_STREAM_BATCH * 5U - 1U));
    }
raw:
    memcpy(dst, b, sizeof(*b));
    return (uint16_t)sizeof(*b);
}

static unsigned pack_steps(uint8_t *dst, const ag32_stream_block_t *b,
                           unsigned field, unsigned limit)
{
    const uint32_t wrap = (field != 0U) ? UINT32_MAX : AG32_STREAM_TS_MASK;
    const uint32_t step = (b->records[128][field] - b->records[127][field]) & wrap;
    probex_store_le32(dst, step);
    memset(dst + 4U, 0, AG32_STREAM_BATCH / 2U);
    unsigned pos = 4U + AG32_STREAM_BATCH / 2U;
    for (unsigned i = 1U; i < AG32_STREAM_BATCH; ++i) {
        const uint32_t word = b->records[i][field];
        unsigned code = (word - b->records[i - 1U][field] - step + 7U) & wrap;
        if (code >= 15U) {
            if (pos + 4U >= limit) {
                return 0U;
            }
            probex_store_le32(dst + pos, word);
            pos += 4U;
            code = 15U;
        }
        dst[4U + (i >> 1)] |= (uint8_t)(code << (4U * (i & 1U)));
    }
    return pos;
}

static unsigned encode_grid(uint8_t *dst, ag32_stream_block_t *b)
{
    unsigned pos = 11U;
    probex_store_le16(dst + 8U, (uint16_t)s_st.interval);
    dst[10] = 0U;
    for (unsigned i = 1U; i < AG32_STREAM_BATCH; ++i) {
        const uint32_t expected = (b->records[i - 1U][0] + s_st.interval) & AG32_STREAM_TS_MASK;
        const uint32_t actual   = b->records[i][0];
        if (((actual - expected + 8U) & AG32_STREAM_TS_MASK) <= 16U) {
            b->records[i][0] = expected;
        } else {
            probex_store_le32(dst + pos, (actual << 8) | i);
            pos += 4U;
            ++dst[10];
        }
    }
    return pos;
}

static unsigned encode_times(uint8_t *dst, ag32_stream_block_t *b)
{
    probex_store_le32(dst, b->first);
    probex_store_le32(dst + 4U, b->records[0][0]);
    if (s_st.encoding >= AG32_STREAM_GRID_ADAPT) {
        return encode_grid(dst, b);
    }
    dst[8]  = s_st.selection;
    dst[9]  = s_st.period_code;
    dst[10] = 1U;
    const unsigned packed = (s_st.encoding == 3U) ? pack_steps(dst + 11U, b, 0U, AG32_STREAM_BATCH - 1U) : 0U;
    if (packed != 0U) {
        dst[10] = 0U;
    }
    unsigned pos = 11U + packed;
    for (unsigned i = 1U; packed == 0U && i < AG32_STREAM_BATCH; ++i) {
        const uint32_t dt = (b->records[i][0] - b->records[i - 1U][0]) & AG32_STREAM_TS_MASK;
        if (dt - s_st.interval + 128U > 255U) {
            dst[10] = 4U;
            pos     = 11U;
            for (unsigned k = 1U; k < AG32_STREAM_BATCH; ++k, pos += 4U) {
                probex_store_le32(dst + pos, b->records[k][0]);
            }
            break;
        }
        dst[pos++] = (uint8_t)(dt - s_st.interval);
    }
    return pos;
}

static unsigned encode_vector(uint8_t *dst, ag32_stream_block_t *b)
{
    unsigned pos = encode_times(dst, b);
    for (unsigned k = 0U; k < s_st.lanes; ++k) {
        if (k > 0U) {
            b[k].first = b->first;
            for (unsigned i = 0U; i < AG32_STREAM_BATCH; ++i) {
                b[k].records[i][0] = b->records[i][0];
            }
        }
        uint8_t *const payload = dst + pos + 2U;
        unsigned end = 0U;
        if (s_st.encoding != AG32_STREAM_GRID_RAW && s_st.encoding >= 3U &&
            b[k].records[128][1] != b[k].records[127][1]) {
            const unsigned steps = pack_steps(payload + 5U, &b[k], 1U, AG32_STREAM_BATCH);
            if (steps != 0U) {
                probex_store_le32(payload, b[k].records[0][1]);
                payload[4] = 2U;
                end        = 5U + steps;
            }
        }
        if (end == 0U && s_st.encoding != AG32_STREAM_GRID_RAW) {
            end = pack_values(payload, &b[k]);
        }
        if (s_st.encoding >= 3U && end == 69U) {
            end = 4U; /* Constant lane: omit empty tag table */
        }
        const unsigned size = (end != 0U) ? end : (AG32_STREAM_BATCH * 4U);
        probex_store_le16(dst + pos, (uint16_t)size);
        pos += 2U;
        if (end == 0U) {
            for (unsigned i = 0U; i < AG32_STREAM_BATCH; ++i) {
                probex_store_le32(dst + pos + i * 4U, b[k].records[i][1]);
            }
        }
        pos += size;
        probex_store_le32(dst + pos, block_crc(&b[k]));
        pos += 4U;
    }
    return pos;
}

static uint16_t encode_block(uint8_t *dst, ag32_stream_block_t *b)
{
    return (uint16_t)(s_st.selection ? encode_vector(dst, b) : encode_legacy(dst, b));
}

/* =========================================================================
 * `probex_stream_ops_t` Cooperative Main-Loop Hooks
 * ========================================================================= */

static bool burst_enabled(void)
{
    return (s_st.encoding >= AG32_STREAM_GRID_ADAPT) &&
           (s_st.interval > 0U) &&
           (s_st.interval <= (s_st.fab_hz / 150000U)); /* >= 150 kS/s: coalesce blocks */
}

static bool stream_active(void *ctx)
{
    (void)ctx;
    return s_st.active;
}

static bool stream_allow(const tunnel_frame_t *request)
{
    (void)request;
    return false;
}

static probex_stream_profile_t stream_profile(void *ctx)
{
    (void)ctx;
    return PROBEX_STREAM_PROFILE_COOPERATIVE;
}

static bool stream_ready(void *ctx)
{
    (void)ctx;
    drain_fpga();
    if (!s_st.hw_running) {
        return true;
    }
    const uint32_t queued = s_st.published - s_st.consumed;
    return queued >= (burst_enabled() ? AG32_STREAM_BURST_MAX : 1U);
}

static void stream_abort(void *ctx, probex_status_t reason)
{
    (void)ctx;
    s_st.abort_reason = reason;
    s_st.cancel       = true;
    stop_hw_and_cleanup();
}

static void stream_reset(void *ctx)
{
    stream_abort(ctx, PROBER_STATUS_CANCELLED);
    arm_worker_release();
}

static probex_status_t stream_take(void *ctx, struct probex_vendor_tx_slot *slot,
                                   tunnel_reply_t *reply)
{
    (void)ctx;
    drain_fpga();
    reply->opcode      = ARM_OP_SAMPLE_STREAM;
    reply->status      = PROBER_STATUS_OK;
    reply->body_length = 0U;

    const uint32_t i = s_st.consumed;
    if (i != s_st.published) {
        reply->body_length = encode_block(reply->body, queue_block(i));
        drain_fpga();
        unsigned used = reply->body_length;
        unsigned n    = 1U;
        while (burst_enabled() && n < AG32_STREAM_BURST_MAX && (i + n) < s_st.published &&
               used + PROBER_FRAME_HEADER_SIZE + AG32_STREAM_MAX_GRID <= sizeof(reply->body)) {
            const uint16_t len = encode_block(
                reply->body + used + PROBER_FRAME_HEADER_SIZE,
                queue_block(i + n));
            drain_fpga();
            if (!probex_vendor_tx_slot_stream_tail(slot, len)) {
                break;
            }
            used += PROBER_FRAME_HEADER_SIZE + len;
            ++n;
        }
        s_st.consumed = i + n;
        return PROBER_STATUS_OK;
    }

    if (!s_st.hw_running) {
        arm_worker_release();
        probex_stream_unregister(&s_ops, NULL);
        s_st.active   = false;
        reply->status = (s_st.abort_reason != PROBER_STATUS_OK) ? s_st.abort_reason : s_st.result;
        probex_store_le32(reply->body,      s_st.count);
        probex_store_le32(reply->body + 4U, s_st.dropped);
        probex_store_le32(reply->body + 8U, s_st.missed);
        reply->body_length = 12U;
        if (s_st.encoding >= 3U) {
            probex_store_le32(reply->body + 12U, 0U); /* retries (handled in HW) */
            probex_store_le32(reply->body + 16U, 0U); /* max consecutive WAITs */
            probex_store_le32(reply->body + 20U, s_st.fab_hz); /* report exact FPGA tick Hz */
            probex_store_le32(reply->body + 24U, s_st.interval);
            reply->body_length = 28U;
        }
    }
    return reply->status;
}

static const probex_stream_ops_t s_ops = {
    .name             = "ag32-fpga-arm",
    .tunnel           = PROBER_TUNNEL_ARM,
    .owns_debug_batch = true,
    .allows_request   = stream_allow,
    .is_active        = stream_active,
    .has_ready_frame  = stream_ready,
    .take_ready_frame = stream_take,
    .abort            = stream_abort,
    .reset            = stream_reset,
    .profile          = stream_profile,
};

/* =========================================================================
 * Public Worker / Stream Entry Points (`arm_worker.h`)
 * ========================================================================= */

void arm_worker_init(void) {}

bool arm_worker_abort(void)
{
    if (!s_st.active) {
        return false;
    }
    s_st.cancel       = true;
    s_st.abort_reason = PROBER_STATUS_CANCELLED;
    /* Stop fetching new commands & hardware loop immediately without blocking in USB ISR! */
    ag32_dbg_fpga_t *const fpga = ag32_board_fpga_ctx();
    if (fpga != NULL && fpga->present) {
        fpga->regs->CTRL = 0U;
    }
    return true;
}

void arm_worker_release(void)
{
    s_st.active = false;
}

bool arm_stream_register(void)
{
    init_crc_table();
    memset(&s_st, 0, sizeof(s_st));
    s_st.result       = PROBER_STATUS_OK;
    s_st.abort_reason = PROBER_STATUS_OK;
    if (!probex_stream_register(&s_ops, NULL)) {
        return false;
    }
    s_st.active = true;
    return true;
}

void arm_stream_unregister(void)
{
    probex_stream_unregister(&s_ops, NULL);
    s_st.active = false;
}

probex_status_t arm_worker_submit(probex_session_t *session,
                                  const tunnel_frame_t *request,
                                  tunnel_reply_t *reply)
{
    const bool is_stream = (request->opcode == ARM_OP_SAMPLE_STREAM);
    if (is_stream && !arm_stream_register()) {
        reply->opcode      = request->opcode;
        reply->status      = PROBER_STATUS_BUSY;
        reply->body_length = 0U;
        return PROBER_STATUS_BUSY;
    }

    const probex_status_t status = tunnel_arm_handle(session, request, reply);
    if (is_stream) {
        if (status == PROBER_STATUS_OK && reply->deferred) {
            return status;
        }
        arm_stream_unregister();
    }
    return status;
}

probex_status_t arm_stream_begin(const probex_session_t *session,
                                 const uint8_t *p, unsigned length)
{
    if (length != 14U && length != 16U) {
        return PROBER_STATUS_LENGTH_MISMATCH;
    }
    ag32_dbg_fpga_t *const fpga = ag32_board_fpga_ctx();
    if (fpga == NULL || !fpga->present || (fpga->caps & AGPX_FEAT_PACED_LOOP) == 0U) {
        return PROBER_STATUS_UNAVAILABLE;
    }

    const bool     vector   = (length == 16U);
    const uint32_t hz       = probex_load_le32(p);
    const uint8_t  ap       = p[4];
    const uint32_t address  = probex_load_le32(p + 5U);
    const uint32_t count    = probex_load_le32(p + 9U);
    const uint8_t  encoding = p[13];

    if (count == 0U || count > 6000000U || (count % AG32_STREAM_BATCH) != 0U ||
        (address & 3U) != 0U) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    if (encoding > (vector ? AG32_STREAM_GRID_RAW : 2U)) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }

    const uint8_t selection   = vector ? p[14] : 0U;
    const uint8_t period_code = vector ? p[15] : 10U;
    const bool    single      = (selection != 0U) && ((selection & (selection - 1U)) == 0U);
    const bool    single_fast = (encoding >= 3U) && (period_code <= 1U) && single;
    const bool    rate_mode   = (encoding >= AG32_STREAM_GRID_ADAPT) &&
                                (period_code >= 100U) && (period_code <= 199U);

    if (encoding >= AG32_STREAM_GRID_ADAPT && (!single || period_code == 0U)) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    if (vector && (encoding < 2U || selection == 0U || selection > 15U || (address & 15U) != 0U ||
                   (period_code < 4U && !single_fast) || (period_code > 10U && !rate_mode) ||
                   (period_code < 7U && selection == 15U))) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }

    const bool jtag = arm_jtag_selected();
    unsigned lanes = 0U;
    uint8_t  requests[4] = {0};
    if (vector) {
        for (unsigned i = 0U; i < 4U; ++i) {
            if ((selection & (1U << i)) != 0U) {
                /* SWD banked BD0..BD3: APnDP=1, RnW=1, A[3:2]=i -> req byte */
                const uint8_t a2  = (uint8_t)((i >> 0) & 1U);
                const uint8_t a3  = (uint8_t)((i >> 1) & 1U);
                const uint8_t par = (uint8_t)(1U ^ 1U ^ a2 ^ a3);
                requests[lanes++] = (uint8_t)(0x81U | (1U << 1) | (1U << 2) |
                                              (a2 << 3) | (a3 << 4) | (par << 5));
            }
        }
        if (jtag && lanes > 1U) {
            /* Hardware ARM-JTAG DRW stream mode currently targets single-word DRW. */
            return PROBER_STATUS_UNAVAILABLE;
        }
    } else {
        lanes       = 1U;
        requests[0] = 0x9FU; /* AP DRW Read */
    }

    const unsigned resp_needed = vector ? (1031U + lanes * 1030U) : (unsigned)sizeof(ag32_stream_block_t);
    if (tunnel_response_limit(session) < resp_needed) {
        return PROBER_STATUS_OVERFLOW;
    }

    const uint32_t fab_hz = (fpga->fab_hz != 0U) ? fpga->fab_hz : 80000000UL;
    const uint32_t us_cyc = fab_hz / 1000000UL;
    uint32_t interval     = vector ? ((uint32_t)period_code * us_cyc) : (10U * us_cyc);
    if (rate_mode) {
        const uint32_t khz = (uint32_t)period_code + 100U;
        interval = ((fab_hz / 1000U) + (khz / 2U)) / khz;
    } else if (single_fast) {
        /* code=0 -> free-run (PACE_PERIOD=0); code=1 -> 300 kS/s */
        interval = (period_code != 0U) ? (((fab_hz / 1000U) + 150U) / 300U) : 0U;
    }

    if (interval > 65535U) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }

    /* Configure target MEM-AP & DP before handing the wire to the FPGA loop. */
    s_st.restore_orun = false;
    probex_status_t status;
    uint32_t target_addr = address;
    if (vector && single) {
        for (unsigned i = 0U; i < 4U; ++i) {
            if ((selection & (1U << i)) != 0U) {
                target_addr = address + i * 4U;
                break;
            }
        }
    }

    if (jtag) {
        if (!stream_orun(false)) {
            if (s_st.restore_orun) {
                (void)stream_orun(true);
            }
            return PROBER_STATUS_UNAVAILABLE;
        }
        status = arm_jtag_sample_begin(ap, target_addr);
        if (status != PROBER_STATUS_OK && s_st.restore_orun) {
            (void)stream_orun(true);
        }
    } else if (vector && lanes > 1U) {
        status = arm_dap_sample_banked_begin(hz, ap, address);
    } else {
        /* Single-word SWD uses DRW (0x9F) at exact target_addr (even for vector single lane!). */
        requests[0] = 0x9FU;
        status = arm_dap_sample_begin(hz, ap, target_addr);
    }
    if (status != PROBER_STATUS_OK) {
        return status;
    }

    s_st.jtag           = jtag;
    s_st.bypass         = jtag && arm_jtag_sample_bypass();
    s_st.ap             = ap;
    s_st.encoding       = encoding;
    s_st.selection      = selection;
    s_st.period_code    = period_code;
    s_st.lanes          = (uint8_t)lanes;
    memcpy(s_st.requests, requests, sizeof(requests));
    s_st.fab_hz         = fab_hz;
    s_st.interval       = interval;
    s_st.default_period = 10U * us_cyc;
    s_st.count          = count;
    s_st.seen           = 0U;
    s_st.published      = 0U;
    s_st.consumed       = 0U;
    s_st.dropped        = 0U;
    s_st.missed         = 0U;
    s_st.has_prev_ts    = false;
    s_st.cur_idx        = 0U;
    s_st.cur_blk        = NULL;
    s_st.cur_save       = false;
    s_st.queue_depth    = (lanes <= 1U) ? AG32_STREAM_BLOCKS : (AG32_STREAM_BLOCKS / 4U);
    s_st.result         = PROBER_STATUS_OK;

    /* Assemble compact hardware-paced micro-instruction loop in FPGA TX M9K FIFO:
     *   [0] OP_CFG (SWD/JTAG mode, 20 MHz clk_div, hardware auto-WAIT retry=255)
     *   [1] OP_PACE_MARK (wait exact PACE_PERIOD @ 80 MHz, push 32-bit cycle_cnt)
     *   [2..] 1..4 hardware AP reads (zero-stat, push 32-bit RDATA directly to RX M9K)
     * Note: loop_count=0 runs continuously until CPU drains (count + 1) groups and stops cleanly. */
    uint32_t loop_cmds[8];
    uint16_t n_cmds = 0U;
    const uint32_t mode = jtag ? AGPX_MODE_JTAG : AGPX_MODE_SWD;
    loop_cmds[n_cmds++] = agpx_cmd_cfg(fpga->clk_div, mode, 0U, fpga->nrst_lo ? 1U : 0U, 255U);
    loop_cmds[n_cmds++] = agpx_cmd_pace(1U, 0U);
    if (jtag) {
        loop_cmds[n_cmds++] = agpx_cmd_arm_jtag_drw_stream(s_st.bypass ? 1U : 0U, 2U);
    } else {
        for (unsigned k = 0U; k < lanes; ++k) {
            loop_cmds[n_cmds++] = agpx_cmd_swd_xfer(1U, 0U, 0U, requests[k], 1U);
        }
    }

    if (!ag32_dbg_fpga_paced_start(fpga, interval, 0U, loop_cmds, n_cmds)) {
        (void)arm_dap_sample_end(ap, false);
        if (s_st.restore_orun) {
            (void)stream_orun(true);
        }
        return PROBER_STATUS_IO_FAULT;
    }

    s_st.hw_running = true;
    return PROBER_STATUS_OK;
}
