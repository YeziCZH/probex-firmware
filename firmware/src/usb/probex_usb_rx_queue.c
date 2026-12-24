/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_usb_rx_queue.h"

#include "probex_layout.h"

enum {
    PROBER_USB_RX_QUEUE_FREE = 0U,
    PROBER_USB_RX_QUEUE_USB,
    PROBER_USB_RX_QUEUE_READY,
};

static uint8_t next_index(uint8_t index)
{
    ++index;
    return (index == PROBER_USB_RX_QUEUE_INDEX_COUNT) ? 0U : index;
}

void probex_usb_rx_queue_init(probex_usb_rx_queue_t *queue, uint8_t *const buffers[], uint16_t buffer_size)
{
    uint8_t index;

    if (queue == NULL) {
        return;
    }
    queue->ready_head = 0U;
    queue->ready_tail = 0U;
    queue->ready_slot = NULL;
    queue->buffer_size = buffer_size;
    for (index = 0U; index < PROBER_USB_RX_QUEUE_BUFFER_COUNT; ++index) {
        queue->slots[index].data = (buffers == NULL) ? NULL : buffers[index];
        queue->slots[index].length = 0U;
        queue->slots[index].offset = 0U;
        queue->slots[index].state = PROBER_USB_RX_QUEUE_FREE;
    }
    for (index = 0U; index < PROBER_USB_RX_QUEUE_INDEX_COUNT; ++index) {
        queue->ready_indices[index] = 0U;
    }
}

void probex_usb_rx_queue_reset(probex_usb_rx_queue_t *queue)
{
    uint8_t index;

    if (queue == NULL) {
        return;
    }
    queue->ready_head = 0U;
    queue->ready_tail = 0U;
    queue->ready_slot = NULL;
    for (index = 0U; index < PROBER_USB_RX_QUEUE_BUFFER_COUNT; ++index) {
        queue->slots[index].length = 0U;
        queue->slots[index].offset = 0U;
        queue->slots[index].state = PROBER_USB_RX_QUEUE_FREE;
        queue->ready_indices[index] = 0U;
    }
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_rx_queue_acquire_usb(probex_usb_rx_queue_t *queue, uint8_t *index, uint8_t **buffer)
{
    uint8_t candidate;
    probex_usb_rx_queue_slot_t *slot;

    if ((queue == NULL) || (index == NULL) || (buffer == NULL)) {
        return false;
    }
    *index = 0U;
    *buffer = NULL;
    /* On packet-oriented ports start after the last completed buffer.
     * The ready ring has one more index than there are buffers. */
    candidate = 0U;
    if (PROBER_USB_RX_QUEUE_BUFFER_COUNT > 8U && queue->ready_head != queue->ready_tail) {
        unsigned last = queue->ready_head ? queue->ready_head - 1U : PROBER_USB_RX_QUEUE_BUFFER_COUNT;
        candidate = queue->ready_indices[last] + 1U;
    }
    for (unsigned i = 0; i < PROBER_USB_RX_QUEUE_BUFFER_COUNT; ++i, ++candidate) {
        if (candidate == PROBER_USB_RX_QUEUE_BUFFER_COUNT)
            candidate = 0U;
        slot = &queue->slots[candidate];
        if ((slot->state == PROBER_USB_RX_QUEUE_FREE) && (slot->data != NULL)) {
            slot->length = 0U;
            slot->offset = 0U;
            slot->state = PROBER_USB_RX_QUEUE_USB;
            *index = candidate;
            *buffer = slot->data;
            return true;
        }
    }
    return false;
}

PROBER_DEBUG_RAMFUNC
void probex_usb_rx_queue_cancel_usb(probex_usb_rx_queue_t *queue, uint8_t index)
{
    if ((queue == NULL) || (index >= PROBER_USB_RX_QUEUE_BUFFER_COUNT)) {
        return;
    }
    {
        probex_usb_rx_queue_slot_t *slot = &queue->slots[index];

        if (slot->state == PROBER_USB_RX_QUEUE_USB) {
            slot->length = 0U;
            slot->offset = 0U;
            slot->state = PROBER_USB_RX_QUEUE_FREE;
        }
    }
}

PROBER_DEBUG_RAMFUNC
bool probex_usb_rx_queue_complete_usb(probex_usb_rx_queue_t *queue, uint8_t index, size_t length, bool *truncated)
{
    uint8_t next_head;
    bool was_truncated;
    probex_usb_rx_queue_slot_t *slot;

    if (truncated != NULL) {
        *truncated = false;
    }
    if ((queue == NULL) || (index >= PROBER_USB_RX_QUEUE_BUFFER_COUNT)) {
        return false;
    }

    slot = &queue->slots[index];
    if (slot->state != PROBER_USB_RX_QUEUE_USB) {
        return false;
    }

    was_truncated = length > queue->buffer_size;
    if (was_truncated) {
        length = queue->buffer_size;
    }
    if (truncated != NULL) {
        *truncated = was_truncated;
    }

    /* Empty bulk transfers do not carry parser input and must not occupy a
     * queue slot indefinitely. */
    if (length == 0U) {
        probex_usb_rx_queue_cancel_usb(queue, index);
        return true;
    }

    next_head = next_index(queue->ready_head);
    if (next_head == queue->ready_tail) {
        probex_usb_rx_queue_cancel_usb(queue, index);
        return false;
    }
    slot->length = (uint16_t)length;
    slot->offset = 0U;
    slot->state = PROBER_USB_RX_QUEUE_READY;
    queue->ready_indices[queue->ready_head] = index;
    if (queue->ready_tail == queue->ready_head) {
        queue->ready_slot = slot;
    }
    queue->ready_head = next_head;
    return true;
}

PROBER_DEBUG_RAMFUNC
size_t probex_usb_rx_queue_peek(const probex_usb_rx_queue_t *queue, uint8_t **data)
{
    const probex_usb_rx_queue_slot_t *slot;

    if (data != NULL) {
        *data = NULL;
    }
    if ((queue == NULL) || (data == NULL) || (queue->ready_tail == queue->ready_head)) {
        return 0U;
    }
    slot = queue->ready_slot;
    if ((slot->state != PROBER_USB_RX_QUEUE_READY) || (slot->offset >= slot->length)) {
        return 0U;
    }
    *data = &slot->data[slot->offset];
    return (size_t)(slot->length - slot->offset);
}

PROBER_DEBUG_RAMFUNC
void probex_usb_rx_queue_consume(probex_usb_rx_queue_t *queue, size_t length)
{
    probex_usb_rx_queue_slot_t *slot;
    size_t available;

    if ((queue == NULL) || (queue->ready_tail == queue->ready_head)) {
        return;
    }
    slot = queue->ready_slot;
    if ((slot->state != PROBER_USB_RX_QUEUE_READY) || (slot->offset >= slot->length)) {
        return;
    }
    available = (size_t)(slot->length - slot->offset);
    if (length > available) {
        length = available;
    }
    slot->offset = (uint16_t)(slot->offset + length);
    if (slot->offset == slot->length) {
        slot->length = 0U;
        slot->offset = 0U;
        slot->state = PROBER_USB_RX_QUEUE_FREE;
        queue->ready_tail = next_index(queue->ready_tail);
        queue->ready_slot = (queue->ready_tail == queue->ready_head) ? NULL : &queue->slots[queue->ready_indices[queue->ready_tail]];
    }
}

PROBER_DEBUG_RAMFUNC
void probex_usb_rx_queue_flush(probex_usb_rx_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }
    while (queue->ready_tail != queue->ready_head) {
        uint8_t index = queue->ready_indices[queue->ready_tail];

        queue->slots[index].length = 0U;
        queue->slots[index].offset = 0U;
        queue->slots[index].state = PROBER_USB_RX_QUEUE_FREE;
        queue->ready_tail = next_index(queue->ready_tail);
    }
    queue->ready_head = queue->ready_tail;
    queue->ready_slot = NULL;
}

size_t probex_usb_rx_queue_ready_count(const probex_usb_rx_queue_t *queue)
{
    if (queue == NULL) {
        return 0U;
    }
    return (queue->ready_head >= queue->ready_tail) ? (size_t)(queue->ready_head - queue->ready_tail) :
                                                      (size_t)(PROBER_USB_RX_QUEUE_INDEX_COUNT - queue->ready_tail + queue->ready_head);
}

size_t probex_usb_rx_queue_free_count(const probex_usb_rx_queue_t *queue)
{
    uint8_t index;
    size_t count = 0U;

    if (queue == NULL) {
        return 0U;
    }
    for (index = 0U; index < PROBER_USB_RX_QUEUE_BUFFER_COUNT; ++index) {
        if (queue->slots[index].state == PROBER_USB_RX_QUEUE_FREE) {
            ++count;
        }
    }
    return count;
}
