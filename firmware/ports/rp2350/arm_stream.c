// SPDX-License-Identifier: BSD-3-Clause
#include "arm_worker.h"
#include "arm_dap.h"
#include "arm_jtag.h"
#include "board_hal.h"
#include "probex_pal.h"
#include "probex_stream.h"
#include "probex_usb.h"
#include "hardware/structs/systick.h"
#include <stdatomic.h>
#include <string.h>

enum { batch = 256, mask = 0xffffff, period = 1500 };
typedef struct {
    uint32_t first;
    uint32_t records[batch][2];
} block_t;

/* At 5 us each 256-group slot covers 1.28 ms of USB backpressure. */
enum { queue_depth = 16 };
static block_t blocks[queue_depth][4];
static unsigned lanes, interval;
static uint8_t requests[4], selection;
static bool jtag, bypass;
static uint32_t crc_table[256];
static atomic_uint published, consumed;
static atomic_bool running, cancel;
static uint32_t count, dropped, missed;
static uint8_t ap;
static uint8_t encoding;
static probex_status_t result, abort_reason;
static const probex_stream_ops_t ops;

static bool active(void *ctx) { (void)ctx; return true; }
static bool allow(const tunnel_frame_t *request) { (void)request; return false; }
static probex_stream_profile_t profile(void *ctx) { (void)ctx; return PROBEX_STREAM_PROFILE_COOPERATIVE; }

static bool ready(void *ctx)
{
    (void)ctx;
    return !atomic_load(&running) || atomic_load(&published) != atomic_load(&consumed);
}

static void abort_stream(void *ctx, probex_status_t reason)
{
    (void)ctx;
    abort_reason = reason;
    atomic_store(&cancel, true);
}

static void reset(void *ctx)
{
    abort_stream(ctx, PROBER_STATUS_CANCELLED);
    while (atomic_load(&running))
        __wfe();
    arm_worker_release();
}

/* IEEE CRC32 of the uncompressed block for end-to-end decoder checks. */
static uint32_t block_crc(const block_t *b)
{
    const uint8_t *bytes = (const uint8_t *)b;
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < sizeof(*b); ++i)
        crc = (crc >> 8) ^ crc_table[(crc ^ bytes[i]) & 255];
    return ~crc;
}

static uint32_t change(uint32_t prev, uint32_t next, bool use_xor)
{
    if (use_xor)
        return prev ^ next;
    uint32_t delta = next - prev;
    return (delta << 1) ^ (0U - (delta >> 31));
}

/* Core 0 only. Each changed word uses a byte-width tag in a packed
 * two-bit table (0/1/2/4 bytes). Select the cheaper predictor per block.
 * Keep legacy layouts whenever packing would not save space. */
static unsigned tag(uint32_t v)
{
    return !v ? 0 : v <= 0xff ? 1 : v <= 0xffff ? 2 : 3;
}

static unsigned bytes_for(unsigned t)
{
    return t == 3 ? 4 : t;
}

static uint16_t pack_values(uint8_t *dst, const block_t *b)
{
    unsigned costs[2] = {0};
    for (unsigned i = 1; i < batch; ++i) {
        for (unsigned k = 0; k < 2; ++k)
            costs[k] += bytes_for(tag(change(b->records[i-1][1], b->records[i][1], k)));
    }
    const bool use_xor = costs[1] < costs[0];
    enum { table = 5, data = table + batch / 4 };
    if (data + costs[use_xor] >= batch * 4 - (selection ? 0 : 4))
        return 0;
    probex_store_le32(dst, b->records[0][1]);
    dst[4] = use_xor;
    memset(dst + table, 0, batch / 4);
    unsigned pos = data;
    for (unsigned i = 1; i < batch; ++i) {
        uint32_t v = change(b->records[i-1][1], b->records[i][1], use_xor);
        unsigned t = tag(v);
        dst[table + i / 4] |= (uint8_t)(t << (2 * (i % 4)));
        for (unsigned j = 0; j < bytes_for(t); ++j)
            dst[pos++] = (uint8_t)(v >> (8 * j));
    }
    return pos;
}

static uint16_t encode(uint8_t *dst, const block_t *b)
{
    if (encoding) {
        probex_store_le32(dst, b->first);
        probex_store_le32(dst + 4, b->records[0][0]);
        unsigned pos = encoding == 2 ? pack_values(dst + 8, b) : 0;
        if (pos) {
            pos += 8;
            probex_store_le32(dst + pos + batch - 1, block_crc(b));
        }
        for (unsigned i = 0; i < batch; ++i) {
            if (!pos)
                probex_store_le32(dst + 8 + i * 4, b->records[i][1]);
            if (i) {
                uint32_t dt = (b->records[i][0] - b->records[i - 1][0]) & mask;
                if (dt < period - 128 || dt >= period + 128)
                    goto raw;
                dst[(pos ? pos : 8 + batch * 4) + i - 1] = (uint8_t)(dt - period);
            }
        }
        return pos ? pos + batch - 1 + 4 : 8 + batch * 5 - 1;
    }
raw:
    memcpy(dst, b, sizeof(*b));
    return sizeof(*b);
}

/* One common time axis. Per-lane CRC covers the first index and all
 * reconstructed timestamp/value pairs, just like legacy encoding 2. */
static unsigned encode_vector(uint8_t *dst, block_t *b)
{
    probex_store_le32(dst, b->first);
    probex_store_le32(dst + 4, b->records[0][0]);
    dst[8] = selection;
    dst[9] = interval / 150;
    dst[10] = 1;
    unsigned pos = 11;
    for (unsigned i = 1; i < batch; ++i) {
        unsigned dt = (b->records[i][0] - b->records[i-1][0]) & mask;
        if (dt - interval + 128U > 255U) {
            dst[10] = 4;
            pos = 11;
            for (unsigned k = 1; k < batch; ++k, pos += 4)
                probex_store_le32(dst + pos, b->records[k][0]);
            break;
        }
        dst[pos++] = (uint8_t)(dt - interval);
    }
    for (unsigned k = 0; k < lanes; ++k) {
        if (k) {
            b[k].first = b->first;
            for (unsigned i = 0; i < batch; ++i)
                b[k].records[i][0] = b->records[i][0];
        }
        unsigned end = pack_values(dst + pos + 2, &b[k]);
        unsigned size = end ? end : batch * 4;
        probex_store_le16(dst + pos, size);
        pos += 2;
        if (!end)
            for (unsigned i = 0; i < batch; ++i)
                probex_store_le32(dst + pos + 4*i, b[k].records[i][1]);
        pos += size;
        probex_store_le32(dst + pos, block_crc(&b[k]));
        pos += 4;
    }
    return pos;
}

static probex_status_t take(void *ctx, struct probex_vendor_tx_slot *slot, tunnel_reply_t *reply)
{
    (void)ctx;
    (void)slot;
    reply->opcode = ARM_OP_SAMPLE_STREAM;
    reply->status = PROBER_STATUS_OK;
    const bool done = !atomic_load(&running);
    const unsigned i = atomic_load(&consumed);
    if (i != atomic_load(&published)) {
        reply->body_length = selection ? encode_vector(reply->body, blocks[i % queue_depth])
                                       : encode(reply->body, blocks[i % queue_depth]);
        atomic_store(&consumed, i + 1);
    } else if (done) {
        arm_worker_release();
        probex_stream_unregister(&ops, NULL);
        reply->status = abort_reason ? abort_reason : result;
        probex_store_le32(reply->body, count);
        probex_store_le32(reply->body + 4, dropped);
        probex_store_le32(reply->body + 8, missed);
        reply->body_length = 12;
    }
    return reply->status;
}

static const probex_stream_ops_t ops = {
    .name = "pico2-arm", .tunnel = PROBER_TUNNEL_ARM, .owns_debug_batch = true,
    .allows_request = allow, .is_active = active, .has_ready_frame = ready,
    .take_ready_frame = take, .abort = abort_stream, .reset = reset, .profile = profile,
};

bool arm_stream_register(void)
{
    for (unsigned i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
        crc_table[i] = crc;
    }
    abort_reason = PROBER_STATUS_OK;
    atomic_store(&cancel, false);
    atomic_store(&published, 0);
    atomic_store(&consumed, 0);
    return probex_stream_register(&ops, NULL);
}

void arm_stream_unregister(void) { probex_stream_unregister(&ops, NULL); }

/* Core 1 copies all parameters before releasing the request slot. */
probex_status_t arm_stream_begin(const probex_session_t *session, const uint8_t *p, bool vector)
{
    count = probex_load_le32(p + 9);
    encoding = p[13];
    if (encoding > 2 || !count || count % batch || count > 6000000 || (p[5] & 3) ||
        probex_load_le32(p) != 30000000 || probex_pal_cycles_hz() != 150000000)
        return PROBER_STATUS_INVALID_ARGUMENT;
    selection = vector ? p[14] : 0;
    if (vector && (encoding != 2 || !selection || selection > 15 || (p[5] & 15) ||
                   p[15] < 5 || p[15] > 10 || (p[15] < 7 && selection == 15)))
        return PROBER_STATUS_INVALID_ARGUMENT;
    interval = vector ? p[15] * 150U : period;
    jtag = arm_jtag_selected();
    lanes = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (selection & (1U << i)) {
            unsigned code = 3 + 4*i;
            requests[lanes++] = jtag ? 1 + 2*i : 0x81U | (code << 1) | (__builtin_parity(code) << 5);
        }
    if (tunnel_response_limit(session) < (vector ? 1031 + lanes * 1030 : sizeof(block_t)))
        return PROBER_STATUS_OVERFLOW;
    ap = p[4];
    const uint32_t address = probex_load_le32(p + 5);
    probex_status_t status;
    if (!vector)
        status = arm_dap_sample_begin(probex_load_le32(p), ap, address);
    else if (jtag) {
        status = arm_jtag_timer_begin(ap, address, true);
        bypass = arm_jtag_sample_bypass();
    } else
        status = arm_dap_sample_banked_begin(probex_load_le32(p), ap, address);
    if (status == PROBER_STATUS_OK)
        atomic_store(&running, true);
    return status;
}

/* Private, free-running core 1 SysTick. Subtract modulo 24 bits, keeping
 * the original sampling grid across all USB frames and counter wraps. */
void __attribute__((noinline)) arm_stream_run(void)
{
    systick_hw->rvr = mask;
    systick_hw->cvr = 0;
    systick_hw->csr = 5;
    uint32_t deadline = systick_hw->cvr - interval;
    uint8_t scratch[4], *pending = NULL;
    unsigned out = 0;
    dropped = missed = 0;
    result = PROBER_STATUS_OK;
    if (selection)
        pico2_sample_start(jtag, bypass, requests, lanes, interval, count);
    for (unsigned first = 0; first < count; first += batch) {
        /* The first post completes the preceding block. Never wait for USB
         * or overwrite an unconsumed block, even during host stalls. */
        const bool save = out - atomic_load(&consumed) < queue_depth;
        block_t *b = blocks[out % queue_depth];
        if (save)
            b->first = first;
        else
            dropped += batch;
        for (unsigned i = 0; i < batch; ++i) {
            if (atomic_load(&cancel) || probex_usb_protocol_reset_pending()) {
                result = PROBER_STATUS_CANCELLED;
                goto finish;
            }
            uint32_t now, late;

            /* A posted read returns the previous lane. Retire the last
             * word of the previous block before publishing that block. */
            const bool publish = !i && pending && pending != scratch;
            if (!selection) {
                do {
                    now = systick_hw->cvr;
                    late = (deadline - now) & mask;
                } while (late > mask / 2);
                result = arm_dap_sample_post(pending);
                if (result != PROBER_STATUS_OK)
                    goto finish;
                pending = save ? (uint8_t *)&b->records[i][1] : scratch;
            } else {
                result = pico2_sample_words(&now, pending,
                    save ? (uint8_t *)&b[0].records[i][1] : NULL, sizeof(*b));
                if (result != PROBER_STATUS_OK)
                    goto finish;
                /* PIO keeps the grid. Center the first RX observation
                 * in its slot so FIFO polling jitter cannot count as loss. */
                if (!i && !first)
                    deadline = now + interval / 2;
                late = (deadline - now) & mask;
                pending = save ? (uint8_t *)&b[lanes-1].records[i][1] : scratch;
            }
            if (publish)
                atomic_store(&published, out);
            if (save)
                b->records[i][0] = (-now) & mask;
            const unsigned skip = late >= interval ? late / interval : 0;
            missed += skip;
            deadline -= (skip + 1) * interval;
        }
        out += save;
    }
finish:
    if (selection)
        pico2_sample_stop();
    if (result == PROBER_STATUS_OK)
        result = arm_dap_sample_flush(pending);
    const probex_status_t end = arm_dap_sample_end(ap, false);
    if (result == PROBER_STATUS_OK)
        result = end;
    if (result == PROBER_STATUS_OK)
        atomic_store(&published, out);
    atomic_store(&running, false);
    __dsb();
    __sev();
}
