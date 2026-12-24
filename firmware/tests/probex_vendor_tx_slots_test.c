/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <string.h>
#include "probex_vendor_tx_slots.h"

int main(void)
{
    _Alignas(PROBER_VENDOR_TX_DMA_ALIGNMENT) uint8_t frame[32] = {0};
    probex_vendor_tx_slot_t *slot;
    probex_vendor_tx_slot_t *other;
    probex_vendor_tx_slots_init();
    tunnel_reply_t *reply = probex_vendor_tx_slot_acquire(&slot);
    assert(reply != NULL);
    reply->status = 0U;
    reply->opcode = 0x0fU;
    reply->body_length = 4U;
    assert(probex_vendor_tx_build_span(reply->body, sizeof(reply->body)));
    assert(probex_vendor_tx_build_span(reply->body + 1024U, 1024U));
    assert(!probex_vendor_tx_build_span(reply->body, 0U));
    assert(!probex_vendor_tx_build_span(reply->body + 1U, sizeof(reply->body)));
    assert(!probex_vendor_tx_build_span(&reply->opcode, 4U));
    assert(!probex_vendor_tx_build_span(frame, 4U));
    frame[8] = 0x5aU;
    assert(probex_vendor_tx_slot_bind_frame(slot, frame, sizeof(frame)));
    assert(!probex_vendor_tx_build_span(reply->body, 4U));
    assert(probex_vendor_tx_frame_owned(frame));

    assert(probex_vendor_tx_slot_acquire(&other) != NULL);
    assert(!probex_vendor_tx_slot_bind_frame(other, frame, sizeof(frame)));
    probex_vendor_tx_slot_release_build(other);

    assert(probex_vendor_tx_slot_queue(slot, 3U, 3U, 0x1234U));
    assert(probex_vendor_tx_slot_frame(slot) == frame);
    assert(frame[0] == 3U && frame[1] == 3U && frame[2] == 0x34U && frame[3] == 0x12U);
    assert(frame[4] == 4U && frame[5] == 0U && frame[6] == 0x0fU && frame[7] == 0U);
    assert(frame[8] == 0x5aU);

    const probex_vendor_tx_usb_transfer_t transfer = probex_vendor_tx_slot_prepare_usb(slot);
    assert(transfer.frame == frame && transfer.length == 12U);
    probex_vendor_tx_slots_cancel_pending();
    assert(probex_vendor_tx_frame_owned(frame));
    assert(probex_vendor_tx_slot_release_usb_hw(slot));
    assert(!probex_vendor_tx_frame_owned(frame));

    reply = probex_vendor_tx_slot_acquire(&slot);
    assert(reply != NULL && probex_vendor_tx_slot_bind_frame(slot, frame, sizeof(frame)));
    assert(probex_vendor_tx_slot_queue(slot, 3U, 3U, 1U));
    probex_vendor_tx_slots_cancel_pending();
    assert(!probex_vendor_tx_frame_owned(frame));
    /* First body has an odd length. The next header must not be padded. */
    const uint8_t first[] = {7U, 0U, 0x55U};
    for (unsigned err = 0U; err <= 1U; ++err) {
        reply = probex_vendor_tx_slot_acquire(&slot);
        assert(reply);
        reply->opcode = 2U;
        reply->status = PROBER_STATUS_OK;
        reply->body_length = sizeof(first);
        memcpy(reply->body, first, sizeof(first));
        tunnel_reply_t tail = {.opcode = 2U, .status = err ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK,
                               .body_length = err ? 0U : 34U};
        memset(tail.body, 0x66, tail.body_length);
        assert(!probex_vendor_tx_slot_append(slot, 5U, 0U, &tail));
        assert(!probex_vendor_tx_slot_append(slot, 5U, 1U, reply));
        assert(probex_vendor_tx_slot_append(slot, 5U, 1U, &tail));
        assert(!probex_vendor_tx_slot_append(slot, 5U, 2U, &tail));
        assert(probex_vendor_tx_slot_queue(slot, 5U, PROBER_FRAME_RESPONSE, 65535U));
        assert(probex_vendor_tx_slot_frame_count(slot) == 2U);
        const probex_vendor_tx_usb_transfer_t pair = probex_vendor_tx_slot_prepare_usb(slot);
        const uint8_t *a = pair.frame;
        const uint8_t *b = a + 11U;
        assert(pair.length == (err ? 19U : 53U));
        assert(a[0] == 5U && a[1] == 1U && a[2] == 255U && a[3] == 255U && a[4] == 3U && a[5] == 0U);
        assert(a[6] == 2U && a[7] == 0U && memcmp(a + 8U, first, sizeof(first)) == 0);
        assert(b[0] == 5U && b[1] == (err ? 5U : 1U) && b[2] == 1U && b[3] == 0U);
        assert(b[4] == (err ? 0U : 34U) && b[5] == 0U && b[6] == 2U);
        assert(b[7] == (err ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK));
        if (!err) {
            for (unsigned i = 8U; i < 42U; ++i)
                assert(b[i] == 0x66U);
        }
        assert(probex_vendor_tx_slot_release_usb_hw(slot));
    }
    reply = probex_vendor_tx_slot_acquire(&slot);
    assert(reply && probex_vendor_tx_slot_queue(slot, 5U, PROBER_FRAME_RESPONSE, 3U));
    assert(probex_vendor_tx_slot_frame_count(slot) == 1U);
    assert(probex_vendor_tx_slot_prepare_usb(slot).length == 8U);
    assert(probex_vendor_tx_slot_release_usb_hw(slot));
#ifdef PROBEX_ARM_WORKER
    reply = probex_vendor_tx_slot_acquire(&slot);
    assert(reply);
    reply->opcode = 16;
    reply->status = 0;
    reply->body_length = 1041;
    assert(!probex_vendor_tx_slot_stream_tail(slot, UINT16_MAX));
    for (unsigned i = 1; i < 5; ++i)
        assert(probex_vendor_tx_slot_stream_tail(slot, 1041));
    assert(probex_vendor_tx_slot_queue(slot, 3, PROBER_FRAME_STREAM | PROBER_FRAME_MORE, 0xabcd));
    assert(probex_vendor_tx_slot_frame_count(slot) == 5);
    probex_vendor_tx_usb_transfer_t burst = probex_vendor_tx_slot_prepare_usb(slot);
    assert(burst.length == 5245);
    for (unsigned i = 1; i < 5; ++i)
        assert(memcmp(burst.frame, burst.frame + 1049*i, 8) == 0);
    assert(probex_vendor_tx_slot_release_usb_hw(slot));
    reply = probex_vendor_tx_slot_acquire(&slot);
    assert(reply && probex_vendor_tx_slot_frame_count(slot) == 1);
    probex_vendor_tx_slot_release_build(slot);
#endif
    return 0;
}
