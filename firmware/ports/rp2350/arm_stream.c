// SPDX-License-Identifier: BSD-3-Clause
#include "arm_worker.h"
#include "arm_dap.h"
#include "arm_jtag.h"
#include "board_hal.h"
#include "probex_pal.h"
#include "probex_stream.h"
#include "probex_usb.h"
#include "probex_vendor_tx_slots.h"
#include "hardware/structs/systick.h"
#include <stdatomic.h>
#include <string.h>

enum { batch = 256, mask = 0xffffff, period = 1500 };
typedef struct {
    uint32_t first;
    union {
        uint32_t records[batch][2];
        struct {
            uint32_t ticks[batch / 2];
            uint32_t values[batch];
        } sparse;
    };
} block_t;

/* Reuse all four lane slots for single-word captures. */
static block_t blocks[64];
static unsigned queue_depth;

static inline block_t *queue_block(unsigned index)
{
    return &blocks[queue_depth == 64 ? index % 64 : (index % 16) * 4];
}
static unsigned lanes, interval;
static uint8_t requests[4], selection, period_code;
static bool jtag, bypass, restore_orun;
static uint32_t saved_ctrl;

/* Preserve the original DP settings. With overrun detection enabled,
 * a WAIT latches STICKYORUN and suppresses subsequent AP requests. */
static bool stream_orun(bool restore)
{
    uint32_t ctrl = 0;
    if (!restore) {
        if (arm_jtag_exchange(6, &ctrl) != ARM_JTAG_REPLY_OK || (ctrl & 0xb2U))
            return false;
        saved_ctrl = ctrl & 0x54ffff0dU;
        restore_orun = (saved_ctrl & 1U) != 0;
        if (!restore_orun)
            return true;
    }
    ctrl = restore ? saved_ctrl : saved_ctrl & ~1U;
    return arm_jtag_exchange(4, &ctrl) == ARM_JTAG_REPLY_OK &&
           arm_jtag_exchange(6, &ctrl) == ARM_JTAG_REPLY_OK &&
           (ctrl & 0xb3U) == (unsigned)restore;
}

static uint32_t crc_table[256];
static atomic_uint published, consumed;
static atomic_bool running, cancel;
static uint32_t count, dropped, missed;
static uint8_t ap;
enum { grid_adaptive = 4, grid_raw = 5 };
static uint32_t addresses[16];
static unsigned groups_per_block, retries, max_read, sequential;
static uint8_t encoding;
static probex_status_t result, abort_reason;
static const probex_stream_ops_t ops;

static bool active(void *ctx) { (void)ctx; return true; }
static bool allow(const tunnel_frame_t *request) { (void)request; return false; }
static probex_stream_profile_t profile(void *ctx) { (void)ctx; return PROBEX_STREAM_PROFILE_COOPERATIVE; }

/* Five 1049-byte frames occupy 82 full-speed IN packets, with only
 * three bytes unused in the final packet. Keep low rates responsive. */
enum { burst = 5, max_grid_body = 1031 + 1030 };

static bool burst_enabled(void)
{
    if (encoding >= ARM_STREAM_SPARSE_RAW)
        return interval <= lanes * 900;
    return encoding >= grid_adaptive && interval <= 600;
}

static bool ready(void *ctx)
{
    (void)ctx;
    return !atomic_load(&running) ||
           atomic_load(&published) - atomic_load(&consumed) >= (burst_enabled() ? burst : 1);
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
static uint32_t stream_crc(const uint8_t *bytes, unsigned length)
{
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < length; ++i)
        crc = (crc >> 8) ^ crc_table[(crc ^ bytes[i]) & 255];
    return ~crc;
}

static uint32_t block_crc(const block_t *b)
{
    return stream_crc((const uint8_t *)b, sizeof(*b));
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
/* Encode nearly linear counters and clocks. Each nibble offsets the
 * typical step by -7..7. Escape 15 stores the full next word instead.
 * Limit expansion to the caller's fallback size. */
static unsigned pack_steps(uint8_t *dst, const block_t *b, unsigned field, unsigned limit)
{
    uint32_t wrap = field ? UINT32_MAX : mask;
    uint32_t step = (b->records[128][field] - b->records[127][field]) & wrap;
    probex_store_le32(dst, step);
    memset(dst + 4, 0, batch / 2);
    unsigned pos = 4 + batch / 2;
    for (unsigned i = 1; i < batch; ++i) {
        uint32_t word = b->records[i][field];
        unsigned code = (word - b->records[i-1][field] - step + 7) & wrap;
        if (code >= 15) {
            if (pos + 4 >= limit)
                return 0;
            probex_store_le32(dst + pos, word);
            pos += 4;
            code = 15;
        }
        dst[4 + i/2] |= code << (4 * (i % 2));
    }
    return pos;
}

/* Core 0 owns this block until consumed advances. Replace FIFO polling
 * noise with the PIO grid before CRC. Re-anchor at every outlier so the
 * reconstruction error stays bounded even across a SysTick wrap. */
static unsigned encode_grid(uint8_t *dst, block_t *b)
{
    unsigned pos = 11;
    probex_store_le16(dst + 8, interval);
    dst[10] = 0;
    for (unsigned i = 1; i < batch; ++i) {
        uint32_t expected = (b->records[i-1][0] + interval) & mask;
        uint32_t actual = b->records[i][0];
        if (((actual - expected + 8) & mask) <= 16) {
            b->records[i][0] = expected;
        } else {
            probex_store_le32(dst + pos, (actual << 8) | i);
            pos += 4;
            ++dst[10];
        }
    }
    return pos;
}

static unsigned encode_times(uint8_t *dst, block_t *b)
{
    probex_store_le32(dst, b->first);
    probex_store_le32(dst + 4, b->records[0][0]);
    if (encoding >= grid_adaptive)
        return encode_grid(dst, b);
    dst[8] = selection;
    dst[9] = period_code;
    dst[10] = 1;
    unsigned packed = encoding == 3 ? pack_steps(dst + 11, b, 0, batch - 1) : 0;
    if (packed)
        dst[10] = 0;
    unsigned pos = 11 + packed;
    for (unsigned i = 1; !packed && i < batch; ++i) {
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
    return pos;
}

static unsigned encode_vector(uint8_t *dst, block_t *b)
{
    unsigned pos = encode_times(dst, b);
    for (unsigned k = 0; k < lanes; ++k) {
        if (k) {
            b[k].first = b->first;
            for (unsigned i = 0; i < batch; ++i)
                b[k].records[i][0] = b->records[i][0];
        }
        uint8_t *payload = dst + pos + 2;
        unsigned end = 0;
        if (encoding != grid_raw && encoding >= 3 && b[k].records[128][1] != b[k].records[127][1]) {
            unsigned steps = pack_steps(payload + 5, &b[k], 1, batch);
            if (steps) {
                probex_store_le32(payload, b[k].records[0][1]);
                payload[4] = 2;
                end = 5 + steps;
            }
        }
        if (!end && encoding != grid_raw)
            end = pack_values(payload, &b[k]);
        if (encoding >= 3 && end == 69) /* constant lane, omit empty tag table */
            end = 4;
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

static unsigned encode_block(uint8_t *dst, block_t *b)
{
    if (encoding < ARM_STREAM_SPARSE_RAW)
        return selection ? encode_vector(dst, b) : encode(dst, b);

    /* Raw little-endian ticks and values, in the requested address order. */
    probex_store_le32(dst, b->first);
    memcpy(dst + 4, b->sparse.ticks, groups_per_block * 4);
    unsigned words = groups_per_block * lanes;
    memcpy(dst + 4 + groups_per_block * 4, b->sparse.values, words * 4);
    unsigned pos = 4 + (groups_per_block + words) * 4;
    probex_store_le32(dst + pos, stream_crc(dst, pos));
    return pos + 4;
}

static probex_status_t take(void *ctx, struct probex_vendor_tx_slot *slot, tunnel_reply_t *reply)
{
    (void)ctx;
    reply->opcode = ARM_OP_SAMPLE_STREAM;
    reply->status = PROBER_STATUS_OK;
    const bool done = !atomic_load(&running);
    const unsigned i = atomic_load(&consumed);
    if (i != atomic_load(&published)) {
        reply->body_length = encode_block(reply->body, queue_block(i));
        unsigned used = reply->body_length;
        unsigned n = 1;
        while (burst_enabled() && n < burst && i + n < atomic_load(&published) &&
               used + PROBER_FRAME_HEADER_SIZE + max_grid_body <= sizeof(reply->body)) {
            unsigned len = encode_block(reply->body + used + PROBER_FRAME_HEADER_SIZE, queue_block(i + n));
            if (!probex_vendor_tx_slot_stream_tail(slot, len))
                break;
            used += PROBER_FRAME_HEADER_SIZE + len;
            ++n;
        }
        atomic_store(&consumed, i + n);
    } else if (done) {
        arm_worker_release();
        probex_stream_unregister(&ops, NULL);
        reply->status = abort_reason ? abort_reason : result;
        probex_store_le32(reply->body, count);
        probex_store_le32(reply->body + 4, dropped);
        probex_store_le32(reply->body + 8, missed);
        reply->body_length = 12;
        if (encoding >= 3) {
            if (encoding >= ARM_STREAM_SPARSE_RAW) {
                probex_store_le32(reply->body + 12, retries);
                probex_store_le32(reply->body + 16, lanes);
                probex_store_le32(reply->body + 20, max_read);
            } else {
                pico2_wait_stats(reply->body + 12);
            }
            probex_store_le32(reply->body + 24, interval);
            reply->body_length = 28;
        }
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

/* Region widths are bytes. Preserve order, including repeated addresses.
 * MEM-AP guarantees auto-increment within a 1 KiB window only. */
static probex_status_t plan_regions(const uint8_t *p, unsigned length)
{
    if (length < 18 || length % 6 || length > 108)
        return PROBER_STATUS_LENGTH_MISMATCH;
    lanes = 0;
    for (unsigned offset = 16; offset < length; offset += 6) {
        uint32_t addr = probex_load_le32(p + (offset == 16 ? 5 : offset - 4));
        unsigned bytes = probex_load_le16(p + offset);
        if (!bytes || ((addr | bytes) & 3U) || bytes > (16 - lanes) * 4 ||
            addr > UINT32_MAX - (bytes - 1))
            return PROBER_STATUS_INVALID_ARGUMENT;
        for (unsigned j = 0; j < bytes; j += 4)
            addresses[lanes++] = addr + j;
    }
    if (lanes < 2)
        return PROBER_STATUS_INVALID_ARGUMENT;
    for (unsigned i = 1; i < lanes; ++i)
        if ((addresses[i] & 1023U) && addresses[i] == addresses[i-1] + 4)
            sequential |= 1U << (i - 1);
    return PROBER_STATUS_OK;
}

static probex_status_t sparse_begin(const probex_session_t *session, const uint8_t *p, unsigned length)
{
    sequential = 0;
    if (encoding == ARM_STREAM_REGIONS_RAW) {
        probex_status_t status = plan_regions(p, length);
        if (status != PROBER_STATUS_OK)
            return status;
    } else {
        if (length != 20 && length != 28 && length != 44 && length != 76)
            return PROBER_STATUS_LENGTH_MISMATCH;
        lanes = (length - 12) / 4;
        addresses[0] = probex_load_le32(p + 5);
        for (unsigned i = 1; i < lanes; ++i) {
            addresses[i] = probex_load_le32(p + 12 + i * 4);
            if (addresses[i] & 3U)
                return PROBER_STATUS_INVALID_ARGUMENT;
        }
    }
    groups_per_block = batch / lanes;
    interval = probex_load_le16(p + 14);
    if (count % groups_per_block || interval < lanes * 400U)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (tunnel_response_limit(session) < 8 + groups_per_block * (lanes + 1) * 4)
        return PROBER_STATUS_OVERFLOW;

    queue_depth = 64;
    selection = 0;
    ap = p[4];
    jtag = arm_jtag_selected();
    restore_orun = false;
    if (jtag && !stream_orun(false)) {
        if (restore_orun)
            (void)stream_orun(true);
        return PROBER_STATUS_UNAVAILABLE;
    }
    probex_status_t status;
    if (jtag) {
        status = arm_jtag_timer_begin(ap, addresses[0], false);
        if (status == PROBER_STATUS_OK && sequential) {
            /* The fixed-address lease leaves CSW.AddrInc disabled.
             * Preserve protection bits and verify single-word increment. */
            uint32_t csw = 0;
            bool ok = arm_jtag_exchange(3, &csw) == ARM_JTAG_REPLY_OK;
            csw = (csw & ~0x37U) | 0x12U;
            if (!ok || arm_jtag_exchange(1, &csw) != ARM_JTAG_REPLY_OK ||
                arm_jtag_exchange(3, &csw) != ARM_JTAG_REPLY_OK || (csw & 0x37U) != 0x12U) {
                (void)arm_jtag_sample_end(ap);
                status = PROBER_STATUS_IO_FAULT;
            }
        }
    } else if (sequential) {
        uint8_t ack;
        uint32_t start = addresses[0];
        arm_dap_close_batch();
        status = arm_dap_prepare_read_batch(30000000, ap);
        if (status == PROBER_STATUS_OK)
            status = arm_dap_batch_word(5, &start, &ack);
        if (status != PROBER_STATUS_OK)
            arm_dap_close_batch();
    } else {
        status = arm_dap_sample_begin(30000000, ap, addresses[0]);
    }
    if (status != PROBER_STATUS_OK) {
        if (restore_orun)
            (void)stream_orun(true);
        return status;
    }
    bypass = jtag && arm_jtag_sample_bypass();
    atomic_store(&running, true);
    return PROBER_STATUS_OK;
}

/* Core 1 copies all parameters before releasing the request slot. */
probex_status_t arm_stream_begin(const probex_session_t *session, const uint8_t *p, unsigned length)
{
    if (length < 14)
        return PROBER_STATUS_LENGTH_MISMATCH;
    const bool vector = length == 16;
    count = probex_load_le32(p + 9);
    encoding = p[13];
    if (!count || count > 6000000 || (p[5] & 3) ||
        probex_load_le32(p) != 30000000 || probex_pal_cycles_hz() != 150000000)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (encoding == ARM_STREAM_SPARSE_RAW || encoding == ARM_STREAM_REGIONS_RAW)
        return sparse_begin(session, p, length);
    if (!vector && length != 14)
        return PROBER_STATUS_LENGTH_MISMATCH;
    if (encoding > (vector ? grid_raw : 2) || count % batch)
        return PROBER_STATUS_INVALID_ARGUMENT;
    selection = vector ? p[14] : 0;
    period_code = vector ? p[15] : 10;
    bool single = selection && !(selection & (selection - 1));
    bool single_fast = encoding >= 3 && period_code <= 1 && single;
    bool rate = encoding >= grid_adaptive && period_code >= 100 && period_code <= 199;
    if (encoding >= grid_adaptive && (!single || !period_code))
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (vector && (encoding < 2 || !selection || selection > 15 || (p[5] & 15) ||
                   (p[15] < 5 && !single_fast) || (p[15] > 10 && !rate) || (p[15] < 7 && selection == 15)))
        return PROBER_STATUS_INVALID_ARGUMENT;
    interval = vector ? p[15] * 150U : period;
    if (rate) {
        unsigned khz = period_code + 100U;
        interval = (150000U + khz / 2) / khz;
    }
    jtag = arm_jtag_selected();
    restore_orun = false;
    lanes = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (selection & (1U << i)) {
            unsigned code = 3 + 4*i;
            requests[lanes++] = jtag ? 1 + 2*i : 0x81U | (code << 1) | (__builtin_parity(code) << 5);
        }
    queue_depth = lanes <= 1 ? 64 : 16;
    if (tunnel_response_limit(session) < (vector ? 1031 + lanes * 1030 : sizeof(block_t)))
        return PROBER_STATUS_OVERFLOW;
    ap = p[4];
    const uint32_t address = probex_load_le32(p + 5);
    probex_status_t status;
    if (!vector)
        status = arm_dap_sample_begin(probex_load_le32(p), ap, address);
    else if (jtag) {
        status = stream_orun(false) ? arm_jtag_timer_begin(ap, address, true) : PROBER_STATUS_UNAVAILABLE;
        if (status != PROBER_STATUS_OK && restore_orun)
            (void)stream_orun(true);
        bypass = arm_jtag_sample_bypass();
    } else
        status = arm_dap_sample_banked_begin(probex_load_le32(p), ap, address);
    if (single_fast)
        interval = period_code ? 500U : (jtag ? 235U + 5U * bypass : 248U);
    if (status == PROBER_STATUS_OK)
        atomic_store(&running, true);
    return status;
}

/* One scope for the entire list. Retire the final TAR and check
 * sticky status before publishing each complete block to core 0. */
static void run_sparse(void)
{
    unsigned deadline = systick_hw->cvr - interval;
    unsigned out = 0;
    retries = max_read = 0;
    uint32_t discard[16];
    for (unsigned first = 0; first < count; first += groups_per_block) {
        bool save = out - atomic_load(&consumed) < queue_depth;
        block_t *b = queue_block(out);
        if (save)
            b->first = first;
        else
            dropped += groups_per_block;
        for (unsigned i = 0; i < groups_per_block; ++i) {
            if (atomic_load(&cancel) || probex_usb_protocol_reset_pending()) {
                result = PROBER_STATUS_CANCELLED;
                return;
            }
            unsigned now, late;
            do {
                now = systick_hw->cvr;
                late = (deadline - now) & mask;
            } while (late > mask / 2);
            unsigned skip = late >= interval ? late / interval : 0;
            missed += skip;
            deadline -= (skip + 1) * interval;
            if (save)
                b->sparse.ticks[i] = (-now) & mask;
            uint32_t *data = save ? b->sparse.values + i * lanes : discard;
            /* The status drain selected DPACC. Re-select APACC once,
             * then keep it selected across all remaining groups. */
            if (jtag && !i) {
                result = arm_jtag_sample_post(NULL);
                if (result != PROBER_STATUS_OK)
                    return;
            }
            if (!pico2_sparse_read(jtag, bypass, addresses, lanes, sequential, data, !i, &retries)) {
                result = PROBER_STATUS_IO_FAULT;
                return;
            }
            unsigned elapsed = (now - systick_hw->cvr) & mask;
            if (elapsed > max_read)
                max_read = elapsed;
        }
        uint8_t tail[4];
        result = arm_dap_sample_flush(tail);
        if (result != PROBER_STATUS_OK)
            return;
        if (save)
            atomic_store(&published, ++out);
    }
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
    probex_status_t end;
    dropped = missed = 0;
    result = PROBER_STATUS_OK;
    if (encoding >= ARM_STREAM_SPARSE_RAW) {
        run_sparse();
        goto cleanup;
    }
    if (selection)
        pico2_sample_start(jtag, bypass, requests, lanes, interval, count);
    for (unsigned first = 0; first < count; first += batch) {
        /* The first post completes the preceding block. Never wait for USB
         * or overwrite an unconsumed block, even during host stalls. */
        const bool save = out - atomic_load(&consumed) < queue_depth;
        block_t *b = queue_block(out);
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
                late = period_code ? (deadline - now) & mask : 0;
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
cleanup:
    end = arm_dap_sample_end(ap, false);
    if (result == PROBER_STATUS_OK)
        result = end;
    if (restore_orun && !stream_orun(true))
        result = PROBER_STATUS_IO_FAULT;
    if (result == PROBER_STATUS_OK && encoding < ARM_STREAM_SPARSE_RAW)
        atomic_store(&published, out);
    atomic_store(&running, false);
    __dsb();
    __sev();
}
