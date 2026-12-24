// SPDX-License-Identifier: BSD-3-Clause
#include "arm_worker.h"
#include "arm_dap.h"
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

static block_t blocks[2];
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
    for (unsigned i = 0; i < sizeof(*b); ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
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
    enum { table = 13, data = table + batch / 4, tail = batch - 1 + 4 };
    if (data + costs[use_xor] + tail >= 8 + batch * 5 - 1)
        return 0;
    probex_store_le32(dst + 8, b->records[0][1]);
    dst[12] = use_xor;
    memset(dst + table, 0, batch / 4);
    unsigned pos = data;
    for (unsigned i = 1; i < batch; ++i) {
        uint32_t v = change(b->records[i-1][1], b->records[i][1], use_xor);
        unsigned t = tag(v);
        dst[table + i / 4] |= (uint8_t)(t << (2 * (i % 4)));
        for (unsigned j = 0; j < bytes_for(t); ++j)
            dst[pos++] = (uint8_t)(v >> (8 * j));
    }
    probex_store_le32(dst + pos + batch - 1, block_crc(b));
    return pos;
}

static uint16_t encode(uint8_t *dst, const block_t *b)
{
    if (encoding) {
        probex_store_le32(dst, b->first);
        probex_store_le32(dst + 4, b->records[0][0]);
        unsigned pos = encoding == 2 ? pack_values(dst, b) : 0;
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

static probex_status_t take(void *ctx, struct probex_vendor_tx_slot *slot, tunnel_reply_t *reply)
{
    (void)ctx;
    (void)slot;
    reply->opcode = ARM_OP_SAMPLE_STREAM;
    reply->status = PROBER_STATUS_OK;
    const bool done = !atomic_load(&running);
    const unsigned i = atomic_load(&consumed);
    if (i != atomic_load(&published)) {
        reply->body_length = encode(reply->body, &blocks[i & 1]);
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
    abort_reason = PROBER_STATUS_OK;
    atomic_store(&cancel, false);
    atomic_store(&published, 0);
    atomic_store(&consumed, 0);
    return probex_stream_register(&ops, NULL);
}

void arm_stream_unregister(void) { probex_stream_unregister(&ops, NULL); }

/* Core 1 copies all parameters before releasing the request slot. */
probex_status_t arm_stream_begin(const probex_session_t *session, const uint8_t *p)
{
    count = probex_load_le32(p + 9);
    encoding = p[13];
    if (encoding > 2 || !count || count % batch || count > 6000000 || (p[5] & 3) ||
        probex_load_le32(p) != 30000000 || probex_pal_cycles_hz() != 150000000)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (tunnel_response_limit(session) < sizeof(block_t))
        return PROBER_STATUS_OVERFLOW;
    ap = p[4];
    probex_status_t status = arm_dap_sample_begin(probex_load_le32(p), ap, probex_load_le32(p + 5));
    if (status == PROBER_STATUS_OK)
        atomic_store(&running, true);
    return status;
}

/* Private, free-running core 1 SysTick. Subtract modulo 24 bits, keeping
 * the original 1500-cycle grid across all USB frames and counter wraps. */
void __attribute__((noinline)) arm_stream_run(void)
{
    systick_hw->rvr = mask;
    systick_hw->cvr = 0;
    systick_hw->csr = 5;
    uint32_t deadline = systick_hw->cvr - period;
    uint8_t scratch[4], *pending = NULL;
    unsigned out = 0;
    dropped = missed = 0;
    result = PROBER_STATUS_OK;
    for (unsigned first = 0; first < count; first += batch) {
        /* The first post completes the preceding block. Never wait for USB
         * or overwrite an unconsumed block, even during host stalls. */
        const bool save = out - atomic_load(&consumed) < 2;
        block_t *b = &blocks[out & 1];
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
            do {
                now = systick_hw->cvr;
                late = (deadline - now) & mask;
            } while (late > mask / 2);
            result = arm_dap_sample_post(pending);
            if (result != PROBER_STATUS_OK)
                goto finish;
            if (!i && pending && pending != scratch)
                atomic_store(&published, out);
            if (save) {
                b->records[i][0] = (-now) & mask;
                pending = (uint8_t *)&b->records[i][1];
            } else {
                pending = scratch;
            }
            const unsigned skip = late / period;
            missed += skip;
            deadline -= (skip + 1) * period;
        }
        out += save;
    }
    result = arm_dap_sample_flush(pending);
finish:;
    const probex_status_t end = arm_dap_sample_end(ap, false);
    if (result == PROBER_STATUS_OK)
        result = end;
    if (result == PROBER_STATUS_OK)
        atomic_store(&published, out);
    atomic_store(&running, false);
    __dsb();
    __sev();
}
