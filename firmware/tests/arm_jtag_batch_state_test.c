/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <string.h>

#include "arm_jtag.h"
#include "arm_dap.h"
#include "board_hal.h"
#include "debug_transport.h"

static bool s_configured;
static bool s_force_bad_reply;
static unsigned s_wire_calls;
static unsigned s_reset_requests;
static unsigned s_standard_selects;
static unsigned s_ctrl_writes;
static uint32_t s_last_ctrl_write;
static uint32_t s_ctrl = 0xa00000b2U;
static uint32_t s_next_reply;
static uint8_t s_ir;
static unsigned s_ir_bits = 4U;
static unsigned s_ir_offset;
static unsigned s_bypass_taps;
static unsigned s_dr_offset;
static unsigned s_generic_dr;
static bool s_v1;
static bool s_ap_fault_next;
static bool s_report_ap_fault;
static unsigned s_reads, s_writes;
static bool s_banked;
static unsigned s_prime_scans;
static unsigned s_prime_wait_mask;
static uint32_t s_hz = 1000000U;
static uint32_t s_tar, s_wrap_mask, s_expected;
static unsigned s_tar_reads, s_batches, s_words;
static unsigned s_wait_op;
static bool s_drop_write, s_bad_echo;

const probex_board_info_t *probex_board_info(void)
{
    static const probex_board_info_t board = {
        .arm_mem_burst_all_rates = true,
        .arm_jtag_split_io_min_hz = 40000000U,
    };
    return &board;
}

probex_status_t arm_dap_prepare_legacy_tar_high(bool jtag, uint8_t ap)
{
    assert(jtag && ap == 2U);
    return PROBER_STATUS_OK;
}

bool probex_usb_protocol_reset_pending(void) { return false; }
bool probex_board_arm_jtag_rate_supported(uint32_t hz) { return hz == 1000000U; }
bool debug_transport_drive_allowed(uint32_t generation) { return s_configured && generation == 1U; }

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){.configured = s_configured, .generation = 1U, .clock_hz = s_hz};
}

void debug_transport_release(void)
{
    s_configured = false;
}

probex_status_t debug_transport_configure_arm_jtag(uint32_t hz, bool reset_tap)
{
    assert(!s_configured && hz == 1000000U);
    s_configured = true;
    s_reset_requests += reset_tap;
    return PROBER_STATUS_OK;
}

static unsigned tdi_at(const uint8_t *tx, unsigned cycle)
{
    return (tx[cycle / 4U] >> (2U * (cycle % 4U))) & 1U;
}

static unsigned s_selector_writes;

static uint64_t simulate_dr(uint64_t request, bool capture)
{
    if (s_prime_wait_mask) {
        assert(s_ir == 0x0aU && request == 7U);
        assert(s_prime_scans < 8U);
        if (s_prime_wait_mask & (1U << s_prime_scans++)) {
            return 1U; /* WAIT discards this outgoing RDBUFF. */
        }
    }
    if (s_force_bad_reply)
        return 0U;
    const unsigned ack = s_v1 && !s_report_ap_fault ? 4U : 2U;
    s_report_ap_fault = false;
    const uint64_t response = ((uint64_t)(capture ? s_next_reply : 0U) << 3U) | ack;
    const unsigned operation = request & 7U;
    if (s_ir == 0x0aU) {
        if (operation == 4U)
            s_banked = (request >> 3U) & 0x10U;
        if (operation == 1U && s_v1)
            s_next_reply = 0x2ba03477U;
        if (operation == 3U)
            s_next_reply = s_ctrl;
        if (operation == 2U) {
            ++s_ctrl_writes;
            s_last_ctrl_write = (uint32_t)(request >> 3U);
            s_ctrl &= ~(s_last_ctrl_write & 0xb2U);
        }
    } else if (s_ir == 0x0bU) {
        if (s_wait_op && operation == s_wait_op && (s_banked || s_batches)) {
            s_wait_op = 0U;
            s_ctrl |= 2U;
            return 1U; /* Discard the incoming scan, keep the posted result. */
        }
        if (s_banked) {
            if (operation == 2U) {
                assert((request >> 3U) == 15U);
                ++s_selector_writes;
            } else {
                assert(operation & 1U);
                s_next_reply = 0x12340000U + (operation >> 1U);
            }
        } else if (operation == 2U || operation == 3U) {
            if (operation == 2U) {
                s_tar = request >> 3U;
            } else {
                assert(request == 3U);
                s_next_reply = s_tar | (s_bad_echo && !s_tar ? 4U : 0U);
                ++s_tar_reads;
            }
        } else {
            if (operation == 6U) {
                assert((request >> 3U) == 0xa5a55a5aU);
                ++s_writes;
            } else {
                assert(operation == 1U || operation == 0U || operation == 7U);
            }
            if (operation != 0U)
                s_next_reply = operation == 7U ? ++s_reads : 0xc2000052U;
        }
        s_report_ap_fault = s_ap_fault_next;
        s_ap_fault_next = false;
    } else {
        assert(s_ir == 0x08U);
    }
    return response;
}

bool debug_transport_jtag_execute(const uint8_t *tx, uint8_t *rx, size_t count)
{
    assert(s_configured);
    ++s_wire_calls;
    memset(rx, 0, (count + 7U) / 8U);
    uint64_t samples = 0U;
    if (count == 81U) {
        ++s_standard_selects;
    } else if (count == s_ir_bits + 7U) {
        s_ir = 0U;
        for (unsigned bit = 0U; bit < s_ir_bits; ++bit) {
            const unsigned tdi = tdi_at(tx, 5U + bit);
            if (bit < s_ir_offset || bit >= s_ir_offset + 4U)
                assert(tdi == 1U); /* BYPASS on every other TAP. */
            else
                s_ir |= tdi << (bit - s_ir_offset);
        }
    } else if (count == 32U + s_bypass_taps + 6U) {
        assert(s_ir == 0x0eU);
        samples = (UINT64_C(0x0ba00477) << (4U + s_dr_offset)) | ((UINT64_C(1) << s_dr_offset) - 1U) << 4U;
    } else {
        assert(count == 35U + s_bypass_taps + 6U && s_bypass_taps > 0U);
        uint64_t request = 0U;
        for (unsigned bit = 0U; bit < 35U; ++bit)
            request |= (uint64_t)tdi_at(tx, 4U + s_dr_offset + bit) << bit;
        samples = simulate_dr(request, true) << (4U + s_dr_offset);
        ++s_generic_dr;
    }
    for (unsigned i = 0U; i < (count + 7U) / 8U && i < 8U; ++i)
        rx[i] = (uint8_t)(samples >> (8U * i));
    return true;
}

bool probex_arm_jtag_scan(uint64_t request, bool bypass, bool capture, uint64_t *response)
{
    assert(s_configured && !bypass && !s_bypass_taps);
    ++s_wire_calls;
    *response = simulate_dr(request, capture);
    return true;
}

unsigned probex_wire_arm_jtag_mem_batch(bool bypass, unsigned words, const uint8_t *write, uint8_t *read,
                                        unsigned extra_idle, uint8_t *ack)
{
    assert(!bypass && s_ir == 0x0bU && (write == NULL) != (read == NULL));
    assert(s_tar == s_expected && words && words <= 256U - ((s_tar / 4U) & 255U));
    if (s_hz >= 40000000U && !extra_idle)
        assert(s_next_reply == 0U);
    ++s_batches;
    for (unsigned i = 0U; i < words; ++i) {
        if (write) {
            assert(probex_load_le32(write + 4U * i) == s_expected);
        } else {
            if (i)
                probex_store_le32(read + 4U * (i - 1U), s_next_reply);
            s_next_reply = s_tar;
        }
        s_expected += 4U;
        ++s_words;
        if (!s_drop_write || i + 1U < words)
            s_tar = (s_tar & ~s_wrap_mask) | ((s_tar + 4U) & s_wrap_mask);
    }
    *ack = 2U;
    return words;
}

static void test_windows(void)
{
    const uint32_t first = 0x080f03fcU;
    uint8_t data[12];
    for (unsigned w = 0U; w < 2U; ++w) {
        s_wrap_mask = w ? 4095U : 1023U;
        for (s_hz = 30000000U; s_hz <= 50000000U; s_hz += 10000000U) {
            const bool split = s_hz >= 40000000U;
            for (unsigned write = 0U; write < 2U; ++write) {
                for (unsigned wait = 0U; wait < (split ? 3U : 1U); ++wait) {
                    s_expected = first;
                    s_wait_op = wait ? wait + 1U : 0U;
                    s_batches = s_words = s_tar_reads = 0U;
                    for (unsigned i = 0U; i < 3U; ++i)
                        probex_store_le32(data + 4U * i, write ? first + 4U * i : 0U);
                    assert(arm_jtag_memory(2U, first, 3U, write ? data : NULL, write ? NULL : data)
                           == PROBER_STATUS_OK);
                    assert(!s_wait_op && !(s_ctrl & 2U) && s_words == 3U && s_batches == 2U);
                    assert(s_tar_reads == (split ? (write ? 4U : 2U) : 0U));
                    for (unsigned i = 0U; i < 3U; ++i)
                        assert(probex_load_le32(data + 4U * i) == first + 4U * i);
                }
            }
        }
    }
    /* An invalid echo must stop before DRW. A missing write must be
     * caught at a window boundary as well as inside the final window. */
    for (unsigned i = 0U; i < 3U; ++i) {
        s_hz = 50000000U;
        s_bad_echo = i == 0U;
        s_drop_write = !s_bad_echo;
        s_batches = s_words = 0U;
        s_expected = i == 2U ? first + 4U : first;
        probex_store_le32(data, s_expected);
        assert(arm_jtag_memory(2U, s_expected, i == 1U ? 2U : 1U, data, NULL) == PROBER_STATUS_IO_FAULT);
        assert(!s_configured && s_words == (i ? 1U : 0U));
        s_bad_echo = s_drop_write = false;
        s_hz = 1000000U;
        uint32_t id;
        assert(arm_jtag_attach(s_hz, 0U, true, &id) == PROBER_STATUS_OK);
    }
}

int main(void)
{
    uint32_t value;
    assert(arm_jtag_attach(1000000U, 0U, true, &value) == PROBER_STATUS_OK);
    assert(arm_jtag_active() && arm_jtag_dap_in_idle() && value == 0x0ba00477U);
    assert(s_reset_requests == 0U && s_standard_selects == 0U && s_ctrl_writes == 0U);

    value = 0x1eU;
    assert(arm_jtag_exchange(0U, &value) == ARM_JTAG_REPLY_OK);
    assert(s_ctrl_writes == 1U && s_last_ctrl_write == 0xb2U && s_ctrl == 0xa0000000U);

    arm_jtag_note_raw(1U, 1U);
    assert(arm_jtag_raw_state() == JTAG_TAP_SELECT_DR_SCAN);
    const unsigned before = s_wire_calls;
    assert(arm_jtag_exchange(6U, &value) == ARM_JTAG_REPLY_PROTOCOL_ERROR);
    assert(arm_jtag_batch_word(3U, &value, NULL) == PROBER_STATUS_INVALID_STATE);
    assert(s_wire_calls == before);

    arm_jtag_note_raw(3U, 3U); /* Select-IR, Test-Logic-Reset, then Run-Test/Idle. */
    assert(arm_jtag_dap_in_idle());
    value = 0U;
    assert(arm_jtag_batch_word(3U, &value, NULL) == PROBER_STATUS_OK);
    assert(value == 0xc2000052U && s_wire_calls == before + 7U);
    assert(s_reset_requests == 0U && s_standard_selects == 0U);

    arm_jtag_note_raw(0U, 1U);
    s_force_bad_reply = true;
    assert(arm_jtag_batch_word(3U, &value, NULL) == PROBER_STATUS_IO_FAULT);
    assert(arm_jtag_selected() && !arm_jtag_active());

    s_force_bad_reply = false;
    assert(arm_jtag_attach(1000000U, 0U, false, &value) == PROBER_STATUS_OK);
    assert(s_reset_requests == 1U && s_standard_selects == 1U && s_last_ctrl_write == 0x500000b3U);

    /* Even the first timed sample must issue just one DR scan. */
    assert(arm_jtag_sample_begin(2U, 0x080f0000U) == PROBER_STATUS_OK);
    uint8_t data[4];
    const unsigned start = s_wire_calls;
    for (unsigned i = 0; i < 130U; ++i) {
        assert(arm_jtag_sample_post(i ? data : NULL) == PROBER_STATUS_OK);
        assert(s_wire_calls == start + i + 1U);
        if (i)
            assert(probex_load_le32(data) == i);
    }
    assert(arm_jtag_sample_flush(data) == PROBER_STATUS_OK && probex_load_le32(data) == 130U);
    assert(arm_jtag_sample_end(2U) == PROBER_STATUS_OK);
    assert(arm_jtag_timer_begin(2U, 0x080f0000U, true) == PROBER_STATUS_OK);
    const unsigned timed_start = s_wire_calls;
    for (unsigned i = 0; i < 4U * 171U; ++i) {
        assert(arm_jtag_timer_read(i % 4U, &value));
        assert(s_wire_calls == timed_start + i + 1U);
        if (i)
            assert(value == 0x12340000U + ((i - 1U) % 4U));
    }
    assert(arm_jtag_sample_flush(data) == PROBER_STATUS_OK && probex_load_le32(data) == 0x12340003U);
    assert(arm_jtag_sample_end(2U) == PROBER_STATUS_OK && !s_banked);
    assert(arm_jtag_core_begin(1U, 0xe000edf0U) == PROBER_STATUS_UNAVAILABLE);
    assert(arm_jtag_core_begin(2U, 0xe000edf0U) == PROBER_STATUS_OK && s_banked);
    const uint8_t selector = 15U;
    assert(arm_jtag_core_read(8U, &value, &selector) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(arm_jtag_core_read(0U, &value, &selector) == PROBER_STATUS_OK && value == 0x12340000U);
    assert(arm_jtag_core_read(0U, &value, NULL) == PROBER_STATUS_OK && value == 0x12340000U);
    assert(arm_jtag_core_read(8U, &value, NULL) == PROBER_STATUS_OK && value == 0x12340002U);
    assert(s_selector_writes == 1U);
    /* WAIT discards BD0. Clear STICKYORUN and retry only the read. */
    s_wait_op = 1U;
    s_ctrl |= 1U; /* ORUNDETECT */
    assert(arm_jtag_core_read(0U, &value, &selector) == PROBER_STATUS_OK && value == 0x12340000U);
    assert(!s_wait_op && s_selector_writes == 2U && (s_ctrl & 3U) == 1U);
    assert((s_last_ctrl_write & 0xb3U) == 3U);
    assert(arm_jtag_core_read(8U, &value, NULL) == PROBER_STATUS_OK && value == 0x12340002U);
    assert(arm_jtag_core_end(2U) == PROBER_STATUS_OK && !s_banked);
#ifdef PROBEX_ARM_MEM_PIPELINE
    const unsigned reads = s_reads;
    assert(arm_jtag_mem_scan(0x20000008U, true, &value) == PROBER_STATUS_OK);
    assert(s_tar == 0x20000008U && value == reads + 1U);
    value = 0xa5a55a5aU;
    assert(arm_jtag_mem_scan(0x20000000U, false, &value) == PROBER_STATUS_OK);
    assert(s_tar == 0x20000000U && value == 0U && s_writes == 1U);
    s_ctrl |= 0x20U;
    assert(arm_jtag_mem_scan(0x20000004U, true, &value) == PROBER_STATUS_IO_FAULT);
    assert(s_reads == reads + 2U && !(s_ctrl & 0x20U));
#endif

    /* STICKYERR takes precedence over a simultaneous overrun. */
    assert(arm_jtag_core_begin(2U, 0xe000edf0U) == PROBER_STATUS_OK);
    s_wait_op = 1U;
    s_ctrl |= 0x20U;
    assert(arm_jtag_core_read(0U, &value, &selector) == PROBER_STATUS_IO_FAULT);
    assert(!s_configured && s_selector_writes == 3U && (s_ctrl & 0x22U) == 0x22U);
    assert(arm_jtag_attach(s_hz, 0U, false, &value) == PROBER_STATUS_OK);
    test_windows();

    const uint8_t invalid[] = {32U, 4U, 29U};
    const unsigned before_invalid = s_wire_calls;
    assert(arm_jtag_attach_chain(1000000U, invalid, 3U, 1U, true, &value) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(s_wire_calls == before_invalid && arm_jtag_active());

    const uint8_t chain[] = {32U, 4U, 28U};
    s_ir_bits = 64U;
    s_ir_offset = 32U;
    s_bypass_taps = 2U;
    s_dr_offset = 1U;
    assert(arm_jtag_attach_chain(1000000U, chain, 3U, 1U, true, &value) == PROBER_STATUS_OK);
    assert(s_reset_requests == 2U && s_standard_selects == 2U && value == 0x0ba00477U);
    assert(arm_jtag_batch_clock_unit() == 529U);
    assert(arm_jtag_timer_begin(2U, 0x080f0000U, false) == PROBER_STATUS_UNAVAILABLE);
    assert(arm_jtag_batch_word(3U, &value, NULL) == PROBER_STATUS_OK && value == 0xc2000052U);
    assert(s_generic_dr == 4U);

    s_v1 = true;
    assert(arm_jtag_attach_chain(1000000U, chain, 3U, 1U, true, &value) == PROBER_STATUS_OK);
    assert(arm_jtag_uses_protocol_v1() && value == 0x0ba00477U);
    assert(arm_jtag_batch_word(2U, &value, NULL) == PROBER_STATUS_OK && value == 0x2ba03477U);
    bool target_fault = false;
    s_ap_fault_next = true;
    assert(arm_jtag_batch_word(3U, &value, &target_fault) == PROBER_STATUS_IO_FAULT && target_fault);
    assert(arm_jtag_batch_word(3U, &value, NULL) == PROBER_STATUS_OK && value == 0xc2000052U);
    /* WAIT before acceptance, then WAIT on the response to the accepted
     * RDBUFF. No control write may be issued during protocol detection. */
    const unsigned writes = s_ctrl_writes;
    for (unsigned v = 0U; v < 2U; ++v) {
        s_v1 = v != 0U;
        s_prime_scans = 0U;
        s_prime_wait_mask = 0x0dU;
        assert(arm_jtag_attach_chain(1000000U, chain, 3U, 1U, true, &value) == PROBER_STATUS_OK);
        assert(s_prime_scans == 5U && arm_jtag_uses_protocol_v1() == s_v1);
    }
    s_prime_scans = 0U;
    s_prime_wait_mask = 0xfeU;
    assert(arm_jtag_attach_chain(1000000U, chain, 3U, 1U, true, &value) == PROBER_STATUS_IO_FAULT);
    assert(s_prime_scans == 8U && s_ctrl_writes == writes && !s_configured);
    return 0;
}
