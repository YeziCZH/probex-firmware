/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>

#include "probex_usb_rx_queue.h"

int main(void)
{
    probex_usb_rx_queue_t queue;
    uint8_t storage[PROBER_USB_RX_QUEUE_BUFFER_COUNT];
    uint8_t *buffers[PROBER_USB_RX_QUEUE_BUFFER_COUNT];
    for (uint8_t i = 0U; i < sizeof(storage); ++i) {
        buffers[i] = &storage[i];
    }
    probex_usb_rx_queue_init(&queue, buffers, 1U);
    /* Run twice to wrap both ring indices. Exercise cancellation on the last slot. */
    for (unsigned pass = 0U; pass < 2U; ++pass) {
        uint8_t index;
        uint8_t *data;
        for (uint8_t i = 0U; i < sizeof(storage); ++i) {
            assert(probex_usb_rx_queue_acquire_usb(&queue, &index, &data));
            if (i + 1U == sizeof(storage)) {
                probex_usb_rx_queue_cancel_usb(&queue, index);
                assert(probex_usb_rx_queue_acquire_usb(&queue, &index, &data));
            }
            assert(index == i && data == buffers[i]);
            *data = i;
            assert(probex_usb_rx_queue_complete_usb(&queue, index, 1U, NULL));
        }
        assert(probex_usb_rx_queue_free_count(&queue) == 0U);
        for (uint8_t i = 0U; i < sizeof(storage); ++i) {
            assert(probex_usb_rx_queue_peek(&queue, &data) == 1U && *data == i);
            probex_usb_rx_queue_consume(&queue, 1U);
        }
        assert(probex_usb_rx_queue_free_count(&queue) == sizeof(storage));
    }
    /* Keep a full queue under backpressure while both ring indices wrap.
     * The producer must reuse the single released slot, never a ready one. */
    uint8_t index, *data;
    for (unsigned i = 0; i < sizeof(storage) * 4U; ++i) {
        if (i >= sizeof(storage)) {
            assert(!probex_usb_rx_queue_acquire_usb(&queue, &index, &data));
            assert(probex_usb_rx_queue_peek(&queue, &data) == 1U);
            assert(*data == (uint8_t)(i - sizeof(storage)));
            probex_usb_rx_queue_consume(&queue, 1U);
        }
        assert(probex_usb_rx_queue_acquire_usb(&queue, &index, &data));
        *data = (uint8_t)i;
        assert(probex_usb_rx_queue_complete_usb(&queue, index, 1U, NULL));
    }
    probex_usb_rx_queue_flush(&queue);
    assert(probex_usb_rx_queue_free_count(&queue) == sizeof(storage));
    return 0;
}
