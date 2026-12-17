/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdio.h>

#include "probex_pin_arbiter.h"
#include "spi0_dma.h"
#include "tunnel_workspace.h"
#include "tunnel_spi.h"

tunnel_workspace_t g_tunnel_workspace;

static uint32_t clocks[2];
static uint8_t modes[2];
static bool selected[2];
static unsigned debug_owner;

unsigned probex_pin_current_owner(void)
{
    return clocks[0] ? PROBEX_PIN_SPI : debug_owner;
}

bool tunnel_riscv_debug_any_stream_active(void)
{
    return false;
}

uint8_t probex_spi_count(void)
{
    return 2;
}

uint16_t probex_spi_rx_limit(void)
{
    return 2048U;
}

uint8_t probex_spi_lane_mask(uint8_t id)
{
    return id == 0 ? 3 : 7;
}

probex_status_t probex_spi_open(uint8_t id, uint32_t hz, uint8_t mode)
{
    assert(id < 2 && !clocks[id]);
    clocks[id] = hz;
    modes[id] = mode;
    return PROBER_STATUS_OK;
}

void probex_spi_close(uint8_t id)
{
    assert(id < 2);
    clocks[id] = 0;
    modes[id] = 0;
    selected[id] = false;
}

uint32_t probex_spi_clock_hz(uint8_t id)
{
    assert(id < 2);
    return clocks[id];
}

uint8_t probex_spi_mode(uint8_t id)
{
    return modes[id];
}

bool probex_spi_selected(uint8_t id)
{
    return selected[id];
}

static bool transfer_done;
static probex_status_t transfer_status;
static unsigned phased_writes;
static uint16_t raw_tx_length;
static bool fail_raw_start;

probex_status_t probex_spi_transfer_start(uint8_t id, bool begin, bool end, bool duplex,
                                         const uint8_t *tx, uint16_t tx_length,
                                         uint8_t *rx, uint16_t rx_length)
{
    assert(clocks[id] && !duplex && (!tx_length || tx[0] == 0x9f));
    if (fail_raw_start) {
        probex_spi_close(id);
        return PROBER_STATUS_IO_FAULT;
    }
    raw_tx_length = tx_length;
    if (tx_length > 1U)
        assert(tx[tx_length - 1U] == 0x5aU);
    if (begin)
        selected[id] = true;
    if (end)
        selected[id] = false;
    for (uint16_t i = 0; i < rx_length; ++i)
        rx[i] = 0xa0U + id;
    transfer_status = PROBER_STATUS_OK;
    transfer_done = true;
    return PROBER_STATUS_OK;
}

probex_status_t probex_spi_read_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                            uint8_t *rx, uint16_t length)
{
    assert(id == 1 && clocks[id] && !selected[id]);
    assert(phases->command == 0xeb && phases->data_lanes == 4 && length == 1);
    rx[0] = 0x5a;
    transfer_status = PROBER_STATUS_OK;
    transfer_done = true;
    return PROBER_STATUS_OK;
}

probex_status_t probex_spi_write_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                             const uint8_t *tx, uint16_t length)
{
    assert(id == 1 && clocks[id] && !selected[id]);
    assert(phases->command == 0x32 && phases->data_lanes == 4 && length == 1 && tx[0] == 0x7e);
    assert(phases->address_len == 1 && phases->address == 0x12 && phases->address_lanes == 1);
    assert(phases->dummy_clocks == 2);
    ++phased_writes;
    transfer_status = PROBER_STATUS_OK;
    transfer_done = true;
    return PROBER_STATUS_OK;
}

void probex_spi_poll(void)
{
}

bool probex_spi_transfer_done(probex_status_t *status)
{
    if (!transfer_done)
        return false;
    *status = transfer_status;
    return true;
}

void probex_spi_transfer_reap(void)
{
    transfer_done = false;
}

void probex_spi_transfer_cancel(void)
{
    transfer_done = false;
}

probex_status_t probex_spi_aux(uint8_t id, bool change, uint8_t drive, uint8_t *done)
{
    (void)change;
    (void)drive;
    *done = 0;
    return id == 0 ? PROBER_STATUS_OK : PROBER_STATUS_UNAVAILABLE;
}

static tunnel_reply_t reply;

static void send(uint8_t id, uint8_t opcode, const uint8_t *body, uint16_t length,
                 probex_status_t expected)
{
    probex_session_t session = { .hello_complete = true, .host_max_rx_body = PROBER_MAX_WIRE_PAYLOAD };
    const tunnel_frame_t request = { .instance = id, .opcode = opcode, .body = body, .body_length = length };
    probex_status_t status = tunnel_spi_handle(&session, &request, &reply);
    if (status == PROBER_STATUS_OK && reply.deferred)
        status = tunnel_spi_poll(&reply);
    assert(status == expected);
    assert(reply.status == expected && reply.opcode == opcode);
}

int main(void)
{
    static const uint8_t open0[] = {0x80, 0xf0, 0xfa, 0x02, 0};
    static const uint8_t open1[] = {0x40, 0x78, 0x7d, 0x01, 3};
    static const uint8_t begin[] = {1, 0, 0, 0, 0x9f};
    static const uint8_t end[] = {2, 0, 1, 0};
    static const uint8_t write[] = {0x32, 1, 4, 1, 2, 1, 0, 0x12, 0x7e};
    static const uint8_t read[] = {0xeb, 4, 4, 1, 4, 1, 0, 0x12};
    static uint8_t max_transfer[PROBER_MAX_WIRE_PAYLOAD + 1U] = {3U, 0U, 0U, 0U, 0x9fU};
    send(0, 1, NULL, 0, PROBER_STATUS_OK);
    assert(reply.body[0] == 3);
    const uint16_t max_rx = probex_load_le16(reply.body + 14U);
    assert(max_rx == (PROBER_MAX_WIRE_PAYLOAD < 2048U ? PROBER_MAX_WIRE_PAYLOAD : 2048U));
    const uint16_t max_tx = probex_load_le16(reply.body + 12U);
    assert(max_tx == PROBER_MAX_WIRE_PAYLOAD - PROBEX_SPI_TRANSFER_HEADER_SIZE);
    send(1, 5, NULL, 0, PROBER_STATUS_OK);
    assert(reply.body[0] == 7 && reply.body[1] == 7);
    send(2, 1, NULL, 0, PROBER_STATUS_UNAVAILABLE);

    send(1, 1, NULL, 0, PROBER_STATUS_OK);
    assert(reply.body[2] == 0x37U);
    debug_owner = PROBEX_PIN_JTAG;
    send(0, 2, open0, sizeof(open0), PROBER_STATUS_RESOURCE_CONFLICT);
    send(1, 2, open1, sizeof(open1), PROBER_STATUS_OK);
    debug_owner = 0;
    send(0, 2, open0, sizeof(open0), PROBER_STATUS_OK);
    uint8_t receive[] = {3U, 0U, 0U, 0U};
    probex_store_le16(receive + 2U, max_rx);
    send(0, 0x10, receive, sizeof(receive), PROBER_STATUS_OK);
    assert(reply.body_length == max_rx);
    probex_store_le16(receive + 2U, max_rx + 1U);
    send(0, 0x10, receive, sizeof(receive), PROBER_STATUS_OVERFLOW);
    uint8_t oversized_read[] = {0xeb, 4, 4, 1, 4, 0, 0, 0x12};
    probex_store_le16(oversized_read + 5U, max_rx + 1U);
    send(1, 0x12, oversized_read, sizeof(oversized_read), PROBER_STATUS_OVERFLOW);
    assert(!tunnel_spi_deferred());
    /* A second request must not release CS or reuse the pending DMA buffer. */
    probex_session_t session = { .hello_complete = true, .host_max_rx_body = PROBER_MAX_WIRE_PAYLOAD };
    const tunnel_frame_t start = { .instance = 0, .opcode = 0x10, .body = begin, .body_length = sizeof(begin) };
    tunnel_reply_t pending = {0};
    assert(tunnel_spi_handle(&session, &start, &pending) == PROBER_STATUS_OK);
    assert(pending.deferred && selected[0]);
    send(0, 0x10, end, sizeof(end), PROBER_STATUS_BUSY);
    assert(selected[0] && tunnel_spi_deferred());
    send(0, 3, NULL, 0, PROBER_STATUS_BUSY);
    assert(tunnel_spi_poll(&pending) == PROBER_STATUS_OK);
    assert(!pending.deferred && selected[0]);
    send(1, 0x10, end, sizeof(end), PROBER_STATUS_INVALID_STATE);
    send(1, 0x13, write, sizeof(write), PROBER_STATUS_OK);
    assert(phased_writes == 1U && reply.body_length == 0U);
    send(0, 4, NULL, 0, PROBER_STATUS_OK);
    assert(reply.body[5] == 1 && probex_load_le32(reply.body) == 50000000);
    send(1, 4, NULL, 0, PROBER_STATUS_OK);
    assert(reply.body[4] == 3 && reply.body[5] == 0 && probex_load_le32(reply.body) == 25000000);
    send(0, 0x10, end, sizeof(end), PROBER_STATUS_OK);
    assert(reply.body_length == 1 && reply.body[0] == 0xa0);
    max_transfer[PROBER_MAX_WIRE_PAYLOAD - 1U] = 0x5a;
    send(0, 0x10, max_transfer, PROBER_MAX_WIRE_PAYLOAD, PROBER_STATUS_OK);
    assert(raw_tx_length == max_tx);
    send(0, 0x10, max_transfer, sizeof(max_transfer), PROBER_STATUS_OVERFLOW);
    send(0, 0x10, begin, sizeof(begin), PROBER_STATUS_OK);
    fail_raw_start = true;
    send(0, 0x10, end, sizeof(end), PROBER_STATUS_IO_FAULT);
    assert(!tunnel_spi_deferred());
    fail_raw_start = false;
    send(0, 2, open0, sizeof(open0), PROBER_STATUS_OK);
    send(0, 0x10, max_transfer, PROBER_MAX_WIRE_PAYLOAD, PROBER_STATUS_OK);
    send(0, 3, NULL, 0, PROBER_STATUS_OK);
    send(1, 0x12, read, sizeof(read), PROBER_STATUS_OK);
    assert(reply.body_length == 1 && reply.body[0] == 0x5a && clocks[0] == 0);
    send(1, 3, NULL, 0, PROBER_STATUS_OK);
    puts("SPI instance routing and separate CS state passed.");
}
