/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <string.h>

#include "tunnel_riscv_internal.h"

enum {
    CONTROL_A = 0x100U,
    CONTROL_B = 0x300U,
    HEADER_SIZE = 24U,
    DESCRIPTOR_SIZE = 24U,
    CHANNELS = 3U,
    CAPACITY = 32U,
    WRITE_OFFSET = 12U,
    READ_OFFSET = 16U,
    FLAGS_OFFSET = 20U,
    TRANSFER_SIZE = 4U,
};

tunnel_workspace_t g_tunnel_workspace;
static tunnel_reply_t s_reply;
static uint8_t s_target[0x1000U];
static unsigned s_change_address;
static uint32_t s_change_value;
static unsigned s_offset_commits;
static const probex_board_info_t s_board;

const probex_board_info_t *probex_board_info(void)
{
    return &s_board;
}

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){.type = DEBUG_TRANSPORT_JTAG_GPIO, .clock_hz = 1000000U, .generation = 1U};
}

void riscv_dtm_packed_scope_begin(bool enabled)
{
    (void)enabled;
}

void riscv_dtm_packed_scope_end(void)
{
}

bool riscv_debug_rtt_chain_begin(void)
{
    return false;
}

probex_status_t riscv_debug_rtt_chain_finish(probex_status_t status)
{
    return status;
}

static void target_changes_during_transfer(void)
{
    if (s_change_address != 0U) {
        probex_store_le32(s_target + s_change_address, s_change_value);
        s_change_address = 0U;
    }
}

probex_status_t riscv_debug_read_memory_sba(uint64_t address, uint8_t width, uint8_t *data, size_t length)
{
    assert(address % width == 0U && length % width == 0U);
    assert(address + length <= sizeof(s_target));
    memcpy(data, s_target + address, length);
    target_changes_during_transfer();
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_write_memory_sba(uint64_t address, uint8_t width, const uint8_t *data, size_t length)
{
    assert(address % width == 0U && length % width == 0U);
    assert(address + length <= sizeof(s_target));
    memcpy(s_target + address, data, length);
    target_changes_during_transfer();
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_read_rtt_metadata(uint64_t address, uint8_t *data, size_t length)
{
    assert(address + length <= sizeof(s_target));
    memcpy(data, s_target + address, length);
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_rtt_chain_write(uint64_t address, const uint8_t *data, size_t length)
{
    return riscv_debug_write_memory_sba(address, 4U, data, length);
}

probex_status_t riscv_debug_write_rtt_offset(uint64_t address, const uint8_t data[4])
{
    ++s_offset_commits;
    return riscv_debug_write_memory_sba(address, 4U, data, 4U);
}

probex_status_t trv_reply_status(tunnel_reply_t *reply, uint8_t opcode, probex_status_t status)
{
    reply->opcode = opcode;
    reply->status = status;
    reply->body_length = 0U;
    return status;
}

static unsigned descriptor_at(unsigned control, unsigned index)
{
    return control + HEADER_SIZE + index * DESCRIPTOR_SIZE;
}

static unsigned buffer_at(unsigned control, unsigned index)
{
    return 0x800U + control + index * CAPACITY;
}

static void configure_rtt(unsigned control)
{
    memcpy(s_target + control, "SEGGER RTT", 10U);
    probex_store_le32(s_target + control + 16U, CHANNELS);
    probex_store_le32(s_target + control + 20U, CHANNELS);
    for (unsigned i = 0; i < CHANNELS * 2U; ++i) {
        uint8_t *desc = s_target + descriptor_at(control, i);
        probex_store_le32(desc + 4U, buffer_at(control, i));
        probex_store_le32(desc + 8U, CAPACITY);
        probex_store_le32(desc + WRITE_OFFSET, 8U);
        probex_store_le32(desc + READ_OFFSET, 0U);
        probex_store_le32(desc + FLAGS_OFFSET, 1U);
    }
}

static void transfer(unsigned control, uint8_t channel, bool down, probex_status_t expected)
{
    const unsigned header_size = 27U;
    const unsigned buffer = buffer_at(control, channel + (down ? CHANNELS : 0U));
    uint8_t body[27U + TRANSFER_SIZE] = {0};
    body[0] = channel;
    probex_store_le16(body + 1U, TRANSFER_SIZE);
    probex_store_le32(body + 3U, buffer);
    probex_store_le64(body + 7U, control);
    probex_store_le64(body + 15U, buffer);
    probex_store_le32(body + 23U, CAPACITY);
    memcpy(body + header_size, "data", TRANSFER_SIZE);

    const tunnel_frame_t request = {
        .body = body,
        .body_length = header_size + (down ? TRANSFER_SIZE : 0U),
        .opcode = down ? RISCV_DEBUG_OP_RTT_WRITE_DOWN_SBA : RISCV_DEBUG_OP_RTT_READ_UP_SBA,
    };
    const unsigned commits = s_offset_commits;
    assert(trv_handle_rtt_transfer(&request, &s_reply, PROBER_MAX_WIRE_PAYLOAD) == expected);
    assert(s_reply.status == expected);
    if (expected == PROBER_STATUS_OK) {
        assert(probex_load_le16(s_reply.body) == TRANSFER_SIZE);
        assert(s_offset_commits == commits + 1U);
    } else {
        assert(s_offset_commits == commits);
    }
}

int main(void)
{
    configure_rtt(CONTROL_A);
    configure_rtt(CONTROL_B);
    transfer(CONTROL_A, 2U, false, PROBER_STATUS_OK);
    transfer(CONTROL_A, 2U, true, PROBER_STATUS_OK);
    assert(memcmp(s_target + buffer_at(CONTROL_A, 5U) + 8U, "data", TRANSFER_SIZE) == 0);
    transfer(CONTROL_A, 1U, false, PROBER_STATUS_OK);
    transfer(CONTROL_B, 0U, false, PROBER_STATUS_OK);
    transfer(CONTROL_B, 1U, false, PROBER_STATUS_OK);

    const unsigned up = descriptor_at(CONTROL_A, 0U);
    const unsigned down = descriptor_at(CONTROL_A, CHANNELS);
    const unsigned changed_fields[] = {CONTROL_A + 20U, up + 4U, up + 8U, up + FLAGS_OFFSET, up + READ_OFFSET};
    for (unsigned i = 0; i < sizeof(changed_fields) / sizeof(changed_fields[0]); ++i) {
        configure_rtt(CONTROL_A);
        s_change_address = changed_fields[i];
        s_change_value = 2U;
        transfer(CONTROL_A, 0U, false, PROBER_STATUS_INVALID_STATE);
    }
    configure_rtt(CONTROL_A);
    s_change_address = down + FLAGS_OFFSET;
    s_change_value = 2U;
    transfer(CONTROL_A, 0U, true, PROBER_STATUS_INVALID_STATE);
    assert(probex_load_le32(s_target + down + WRITE_OFFSET) == 8U);

    configure_rtt(CONTROL_A);
    s_change_address = up + WRITE_OFFSET;
    s_change_value = 12U;
    transfer(CONTROL_A, 0U, false, PROBER_STATUS_OK);
    assert(probex_load_le32(s_target + up + READ_OFFSET) == TRANSFER_SIZE);
    return 0;
}
