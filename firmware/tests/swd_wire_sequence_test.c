/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "swd_wire.h"

#include <assert.h>
#include <stddef.h>

static struct {
    unsigned bits;
    bool drive;
    uint32_t tx;
    bool capture;
} phases[2];

static const uint64_t samples = UINT64_C(0x96badc1f82345678);
static unsigned phase_count;
static unsigned fail_phase;

static const uint8_t *packet_acks;
static unsigned packet_attempts;
static unsigned packet_phase;
static unsigned packet_writes;
static bool packet_orun;
static uint32_t packet_data;

static bool check_write_phase(unsigned bits, bool drive, uint32_t tx, uint32_t *capture)
{
    enum { header, turnaround_ack, data_or_idle };
    switch (packet_phase) {
    case header:
        assert(bits == 8U && drive && tx == 0xbbU && !capture);
        packet_phase = turnaround_ack;
        break;
    case turnaround_ack:
        assert(bits == 5U && !drive && capture);
        *capture = (uint32_t)packet_acks[packet_attempts++] << 1U;
        packet_phase = data_or_idle;
        break;
    case data_or_idle: {
        const uint8_t ack = packet_acks[packet_attempts - 1U];
        assert(!capture);
        if (ack == SWD_ACK_OK || packet_orun) {
            assert(bits == 34U && drive && tx == packet_data);
            packet_writes += ack == SWD_ACK_OK;
        } else if (ack == SWD_ACK_WAIT || ack == SWD_ACK_FAULT) {
            assert(bits == 8U && drive && tx == 0U);
        } else {
            assert(bits == 33U && !drive);
        }
        packet_phase = header;
        break;
    }
    default:
        assert(false);
    }
    return true;
}

static void check_write(const uint8_t *acks, unsigned count, bool orun, uint32_t word, unsigned writes)
{
    packet_acks = acks;
    packet_attempts = packet_writes = packet_phase = 0U;
    packet_orun = orun;
    packet_data = word;
    uint8_t ack = 0U;
    assert(swd_wire_packet_retry(3U, 0xdU | (orun ? SWD_REQ_ORUN : 0U), &word, &ack, 1U, false));
    assert(packet_attempts == count && packet_writes == writes && packet_phase == 0U);
    assert(ack == acks[count - 1U] && word == packet_data);
}

bool swd_wire_phase(unsigned period, unsigned bits, bool drive, uint32_t tx,
                    uint32_t *capture, uint32_t *prefix)
{
    if (packet_acks != NULL) {
        assert(period == 3U && prefix == NULL);
        return check_write_phase(bits, drive, tx, capture);
    }
    assert(period == 3U && bits >= 1U && bits <= 32U && prefix == NULL);
    assert(phase_count < sizeof(phases) / sizeof(phases[0]));
    const unsigned index = phase_count++;
    phases[index].bits = bits;
    phases[index].drive = drive;
    phases[index].tx = tx;
    phases[index].capture = capture != NULL;
    if (phase_count == fail_phase)
        return false;
    if (capture)
        *capture = (uint32_t)(samples >> (32U * index)) & (UINT32_MAX >> (32U - bits));
    return true;
}

int main(void)
{
    const unsigned lengths[] = {1U, 31U, 32U, 33U, 63U, 64U};
    const uint64_t tx = UINT64_C(0x891abcfe0123def0);
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        const unsigned bits = lengths[i];
        phase_count = 0U;
        assert(swd_wire_sequence(3U, bits, true, tx, NULL));
        assert(phase_count == (bits > 32U ? 2U : 1U));
        assert(phases[0].bits == (bits > 32U ? 32U : bits));
        assert(phases[0].drive && !phases[0].capture && phases[0].tx == (uint32_t)tx);
        if (bits > 32U) {
            assert(phases[1].bits == bits - 32U);
            assert(phases[1].drive && !phases[1].capture && phases[1].tx == (uint32_t)(tx >> 32U));
        }

        uint64_t rx = 0U;
        phase_count = 0U;
        assert(swd_wire_sequence(3U, bits, false, 0U, &rx));
        assert(rx == (samples & (UINT64_MAX >> (64U - bits))));
        for (unsigned phase = 0; phase < phase_count; ++phase)
            assert(!phases[phase].drive && phases[phase].capture);
    }

    phase_count = 0U;
    assert(swd_wire_sequence(3U, 33U, false, 0U, NULL));
    assert(phase_count == 2U && !phases[0].drive && !phases[1].drive);
    assert(!phases[0].capture && !phases[1].capture);

    phase_count = 0U;
    assert(!swd_wire_sequence(0U, 1U, true, 0U, NULL));
    assert(!swd_wire_sequence(3U, 0U, true, 0U, NULL));
    assert(!swd_wire_sequence(3U, 65U, true, 0U, NULL));
    assert(phase_count == 0U);

    phase_count = 0U;
    fail_phase = 2U;
    uint64_t rx = UINT64_MAX;
    assert(!swd_wire_sequence(3U, 64U, false, 0U, &rx));
    assert(phase_count == 2U && rx == UINT64_MAX);

    phase_count = 0U;
    fail_phase = 1U;
    assert(!swd_wire_sequence(3U, 64U, false, 0U, &rx));
    assert(phase_count == 1U && rx == UINT64_MAX);
    const uint8_t wait_ok[] = {SWD_ACK_WAIT, SWD_ACK_OK};
    const uint8_t fault[] = {SWD_ACK_FAULT};
    const uint8_t no_ack[] = {SWD_NO_ACK};
    uint8_t busy[SWD_MAX_ATTEMPTS];
    for (unsigned i = 0U; i < SWD_MAX_ATTEMPTS; ++i) {
        busy[i] = SWD_ACK_WAIT;
    }
    check_write(wait_ok, 2U, false, 0xabcdef00U, 1U);
    check_write(wait_ok, 2U, false, 0xabcdef01U, 1U);
    check_write(busy, SWD_MAX_ATTEMPTS, false, 1U, 0U);
    check_write(fault, 1U, false, 1U, 0U);
    check_write(no_ack, 1U, false, 1U, 0U);
    check_write(busy, 1U, true, 1U, 0U);
    return 0;
}
