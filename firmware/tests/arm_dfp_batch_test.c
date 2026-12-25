/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/* Exercise the real batch handlers with a mocked wire and USB session. */
#include <assert.h>
#include "probex_pal.h"

static uint64_t s_cycles;
static uint64_t batch_test_cycles_now(void) { return s_cycles; }

#define probex_pal_cycles_now batch_test_cycles_now
#include "../src/protocol/tunnel_arm.c"
#undef probex_pal_cycles_now

static bool s_bus_open;
static bool s_usb_reset;
static bool s_voltage_ok;
static bool s_owner_available;
static bool s_jtag_attached;
static bool s_jtag_v1;
static jtag_tap_state_t s_jtag_state;
static bool s_reset_during_dap;
static bool s_voltage_drop_during_dap;
static uint64_t s_sequence_cycles;
static unsigned s_starts;
static unsigned s_stops;
static unsigned s_wire_calls;
static uint8_t s_dap_ack;
static bool s_dap_ok;
static uint8_t s_jtag_cycles[16];
static size_t s_jtag_bits;
static bool s_reset_available;
static bool s_reset_asserted;
static unsigned s_reset_writes;
static uint8_t s_pin_level;
static uint8_t s_pin_held_mask;
static unsigned s_pin_calls;
static uint32_t s_pin_waits;
static tunnel_reply_t s_reply;

typedef struct mem_step {
    uint8_t request;
    uint32_t value;
} mem_step_t;

typedef struct swd_phase {
    uint64_t data;
    unsigned bits;
    bool drive;
} swd_phase_t;

static const mem_step_t *s_mem_steps;
static unsigned s_mem_steps_count;
static unsigned s_mem_step;
static unsigned s_mem_failure;
static uint8_t s_mem_failure_ack;
static bool s_mem_failure_valid;
static const swd_phase_t *s_swd_phases;
static unsigned s_swd_phase;
static unsigned s_swd_phases_count;

static void reset_wire(void)
{
    assert(!s_bus_open);
    s_usb_reset = false;
    s_voltage_ok = true;
    s_owner_available = true;
    s_jtag_attached = false;
    s_jtag_v1 = false;
    s_jtag_state = JTAG_TAP_RUN_TEST_IDLE;
    s_reset_during_dap = false;
    s_voltage_drop_during_dap = false;
    s_cycles = 0U;
    s_sequence_cycles = 0U;
    s_starts = 0U;
    s_stops = 0U;
    s_wire_calls = 0U;
    s_dap_ack = 1U;
    s_dap_ok = true;
    s_mem_steps = NULL;
    s_mem_steps_count = 0U;
    s_mem_step = 0U;
    s_mem_failure = UINT32_MAX;
    s_mem_failure_ack = 2U;
    s_mem_failure_valid = true;
    s_swd_phases = NULL;
    s_swd_phase = 0U;
    s_swd_phases_count = 0U;
    s_reset_available = false;
    s_reset_asserted = false;
    s_reset_writes = 0U;
    s_pin_level = 0U;
    s_pin_held_mask = 0U;
    s_pin_calls = 0U;
    s_pin_waits = 0U;
}

bool probex_usb_protocol_reset_pending(void) { return s_usb_reset; }
bool probex_board_voltage_matched_for_debug(void) { return s_voltage_ok; }
bool probex_board_debug_gpio_available(void) { return true; }
uint32_t probex_pal_cycles_hz(void) { return 100000000U; }
void probex_pal_delay_us(uint32_t us) { s_pin_waits += us; }
void arm_jtag_forget(void) {}
bool arm_jtag_active(void) { return s_jtag_attached; }
bool arm_jtag_uses_protocol_v1(void) { return s_jtag_v1; }
jtag_tap_state_t arm_jtag_raw_state(void) { return s_jtag_state; }
unsigned arm_jtag_batch_clock_unit(void) { return ARM_DAP_BATCH_TRANSFER_CLOCKS; }
void arm_jtag_note_raw(uint64_t tms, unsigned bits) { s_jtag_state = jtag_tap_follow_tms(s_jtag_state, tms, bits); }
bool probex_swd_rate_supported(uint32_t hz) { return hz == 1000000U || hz == 100000U; }
bool probex_board_arm_jtag_rate_supported(uint32_t hz) { return probex_swd_rate_supported(hz); }
bool probex_board_swd_prepare_clock(uint32_t hz) { return probex_swd_rate_supported(hz); }

static bool s_full_window;

const probex_board_info_t *probex_board_info(void)
{
    static probex_board_info_t board = {.swd_max_clock_hz = 1000000U, .arm_jtag_max_clock_hz = 1000000U};
    board.arm_core_banked_reads = true;
    board.target_reset_supported = s_reset_available;
    board.arm_mem_burst_all_rates = board.swd_burst_irq_safe = s_full_window;
    return &board;
}

bool probex_board_target_reset(uint8_t operation, bool *asserted)
{
    assert(s_reset_available);
    if (operation) {
        s_reset_asserted = operation == 1U;
        ++s_reset_writes;
    }
    *asserted = s_reset_asserted;
    return true;
}

bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    assert(s_bus_open || (jtag && s_jtag_attached));
    assert((select & (jtag ? 0xf8U : 0xfcU)) == 0U);
    ++s_pin_calls;
    select &= (uint8_t)~s_pin_held_mask;
    s_pin_level = (s_pin_level & ~select) | (output & select);
    *sample = s_pin_level;
    return true;
}

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){.configured = s_jtag_attached, .clock_hz = 1000000U};
}

void debug_transport_release(void)
{
    assert(s_jtag_attached);
    s_jtag_attached = false;
    ++s_stops;
}

probex_status_t probex_pin_require(unsigned owners)
{
    assert(owners == PROBEX_PIN_SWD || owners == PROBEX_PIN_JTAG);
    return s_owner_available ? PROBER_STATUS_OK : PROBER_STATUS_RESOURCE_CONFLICT;
}

bool probex_swd_start_sequence(uint32_t hz)
{
    assert(probex_swd_rate_supported(hz) && !s_bus_open);
    s_bus_open = true;
    ++s_starts;
    return true;
}

void probex_swd_stop(void)
{
    assert(s_bus_open);
    s_bus_open = false;
    ++s_stops;
}

bool probex_wire_arm_jtag_start(uint32_t hz) { return probex_swd_start_sequence(hz); }
void probex_board_debug_pins_release(void) { probex_swd_stop(); }
uint32_t probex_board_jtag_half_period_cycles(uint32_t hz) { return 50000000U / hz; }

static bool test_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bits)
{
    ++s_wire_calls;
    s_jtag_bits = bits;
    memcpy(s_jtag_cycles, cycles, (bits + 3U) / 4U);
    tdo[0] = 0xacU;
    return true;
}

bool probex_board_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bits, uint32_t half, uint32_t hz)
{
    assert(s_bus_open && !s_jtag_attached && half == probex_board_jtag_half_period_cycles(hz));
    return test_jtag_execute(cycles, tdo, bits);
}

bool debug_transport_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bits)
{
    assert(s_jtag_attached && !s_bus_open);
    return test_jtag_execute(cycles, tdo, bits);
}

bool probex_swd_sequence(unsigned bits, bool drive, uint64_t tx, uint64_t *rx)
{
    assert(s_bus_open);
    ++s_wire_calls;
    s_cycles += s_sequence_cycles;
    if (s_swd_phases) {
        assert(s_swd_phase < s_swd_phases_count);
        const swd_phase_t *phase = &s_swd_phases[s_swd_phase++];
        assert(rx == NULL && bits == phase->bits && drive == phase->drive);
        assert((tx & (UINT64_MAX >> (64U - bits))) == (phase->data & (UINT64_MAX >> (64U - bits))));
        return true;
    }
    if (drive) {
        assert(bits == 33U && tx == UINT64_C(0x1a8e192c6) && rx == NULL);
    } else {
        assert(bits == 64U && tx == 0U && rx != NULL);
        *rx = UINT64_C(0x123456abcdef9087);
    }
    return true;
}

static bool test_mem_exchange(uint8_t request, uint32_t *data)
{
    assert(s_mem_step < s_mem_steps_count);
    const unsigned index = s_mem_step++;
    const mem_step_t *step = &s_mem_steps[index];
    assert(request == step->request);
    if (request & 2U)
        *data = step->value;
    else
        assert(*data == step->value);
    return index != s_mem_failure;
}

probex_status_t arm_jtag_batch_word(uint8_t request, uint32_t *data, bool *target_fault)
{
    assert(s_jtag_attached && s_jtag_state == JTAG_TAP_RUN_TEST_IDLE && s_mem_steps != NULL);
    ++s_wire_calls;
    *target_fault = false;
    return test_mem_exchange(request, data) ? PROBER_STATUS_OK : PROBER_STATUS_IO_FAULT;
}

bool probex_swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack)
{
    assert(s_bus_open);
    ++s_wire_calls;
    if (s_mem_steps) {
        const bool accepted = test_mem_exchange(request, data);
        *ack = accepted ? 1U : s_mem_failure_ack;
        return accepted || s_mem_failure_valid;
    }
    assert(request == 2U && *data == 0U);
    *ack = s_dap_ack;
    *data = UINT32_C(0x2ba01477);
    if (s_reset_during_dap)
        s_usb_reset = true;
    if (s_voltage_drop_during_dap)
        s_voltage_ok = false;
    return s_dap_ok;
}

static const uint8_t k_mixed[] = {
    0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 3U, 0U, /* 1 MHz, SWD, three operations. */
    1U, 9U, 33U, 0xc6U, 0x92U, 0xe1U, 0xa8U, 1U, 0U, 0U, 0U,
    2U, 1U, 64U,
    4U, 8U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
};

static void set_mem_steps(const mem_step_t *steps, unsigned count)
{
    s_mem_steps = steps;
    s_mem_steps_count = count;
}

static probex_status_t run(const uint8_t *body, uint16_t length, uint16_t max_reply)
{
    const probex_session_t session = {.hello_complete = true, .host_max_rx_body = max_reply};
    const tunnel_frame_t request = {.body = body, .body_length = length, .opcode = ARM_OP_EXECUTE_DAP_BATCH};
    const probex_status_t status = handle_execute_dap_batch(&session, &request, &s_reply);
    assert(s_reply.opcode == ARM_OP_EXECUTE_DAP_BATCH && s_reply.status == status);
    return status;
}

static void check_prefix(uint16_t completed, uint16_t first_failure, uint8_t ack)
{
    assert(!s_bus_open && s_starts == 1U && s_stops == 1U);
    assert(s_reply.body_length == 8U + completed * 12U);
    assert(probex_load_le16(s_reply.body) == completed);
    assert(probex_load_le16(s_reply.body + 2U) == first_failure);
    assert(probex_load_le32(s_reply.body + 4U) == ack);
}

static void check_rejected(probex_status_t status, probex_status_t expected)
{
    assert(status == expected && s_reply.body_length == 0U);
    assert(!s_bus_open && s_starts == 0U && s_stops == 0U && s_wire_calls == 0U);
}

#ifdef PROBEX_ARM_MEM_PIPELINE
probex_status_t arm_jtag_mem_scan(uint32_t address, bool read, uint32_t *value)
{
    (void)address;
    (void)read;
    (void)value;
    assert(false);
    return PROBER_STATUS_IO_FAULT;
}

static void check_swd_pipeline(void)
{
    static const uint8_t batch[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 2U, 0U,
        5U, 12U, 0U, 32U, 1U, 0U, 0U, 0U, 0U, 0x20U, 0U, 0U, 0U, 0U,
        5U, 12U, 0U, 32U, 1U, 0U, 0U, 0U, 0U, 0x20U, 0U, 0U, 0U, 0U,
    };
    mem_step_t steps[] = {
        {8U, 0U}, {6U, 0U}, {3U, 0U}, {14U, 0x52U},
        {1U, 0x42U}, {3U, 0U}, {14U, 0x42U}, {6U, 0U},
        {5U, 0x20000000U}, {15U, 0U}, {14U, 123U}, {6U, 0U},
        {15U, 0U}, {14U, 456U}, {6U, 0U},
        {1U, 0x52U}, {14U, 0U}, {6U, 0U},
    };
    for (unsigned fault = 0; fault < 2; ++fault) {
        reset_wire();
        steps[14].value = fault ? 0x20U : 0U;
        set_mem_steps(steps, 18U);
        assert(run(batch, sizeof(batch), 256U) == (fault ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK));
        check_prefix(fault ? 1U : 2U, fault ? 1U : UINT16_MAX, 0U);
        assert(s_mem_step == 18U && probex_load_le64(s_reply.body + 12U) == 123U);
        if (!fault)
            assert(probex_load_le64(s_reply.body + 24U) == 456U);
    }
}
#endif

static void check_new_wire_operations(void)
{
#ifdef PROBEX_ARM_MEM_PIPELINE
    check_swd_pipeline();
#endif
    static const uint8_t k_raw_jtag[] = {
        0x40U, 0x42U, 0x0fU, 0U, 4U, 0U, 2U, 0U,
        1U, 9U, 3U, 5U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        3U, 10U, 5U, 0U, 0x16U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
    };
    reset_wire();
    assert(run(k_raw_jtag, sizeof(k_raw_jtag), 256U) == PROBER_STATUS_OK);
    check_prefix(2U, UINT16_MAX, 0U);
    assert(s_wire_calls == 2U && s_jtag_bits == 5U);
    assert(s_jtag_cycles[0] == 0x14U && s_jtag_cycles[1] == 1U);
    assert(probex_load_le64(s_reply.body + 12U) == 0U && probex_load_le64(s_reply.body + 24U) == 0x0cU);

    static const uint8_t k_swd_mem[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        5U, 12U, 7U, 8U, 1U, 0U, 3U, 0U, 0U, 0x40U, 0U, 0U, 0U, 0U,
    };
    static const mem_step_t k_read8[] = {
        {8U, 0x07000000U}, {6U, 0U}, {3U, 0xaaaaaaaaU}, {14U, 0xc2000052U},
        {1U, 0xc2000040U}, {3U, 0xbbbbbbbbU}, {14U, 0xc2000040U},
        {5U, 0x40000003U}, {15U, 0xccccccccU}, {14U, 0x6edcbafaU},
        {1U, 0xc2000052U}, {14U, 0U}, {6U, 0xa0000000U},
    };
    reset_wire();
    set_mem_steps(k_read8, 13U);
    assert(run(k_swd_mem, sizeof(k_swd_mem), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 13U && probex_load_le32(s_reply.body + 8U) == 0U);
    assert(probex_load_le64(s_reply.body + 12U) == 0x6eU);

    reset_wire();
    set_mem_steps(k_read8, 13U);
    s_mem_failure = 8U;
    assert(run(k_swd_mem, sizeof(k_swd_mem), 256U) == PROBER_STATUS_BUSY);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 9U);

    uint8_t write16[sizeof(k_swd_mem)];
    memcpy(write16, k_swd_mem, sizeof(write16));
    write16[11] = 16U;
    reset_wire();
    check_rejected(run(write16, sizeof(write16), 256U), PROBER_STATUS_INVALID_ARGUMENT);
    write16[12] = 0U;
    write16[14] = 2U;
    probex_store_le32(write16 + 18U, 0x1234U);
    static const mem_step_t k_write16[] = {
        {8U, 0x07000000U}, {6U, 0U}, {3U, 0xaaaaaaaaU}, {14U, 0xc2000052U},
        {1U, 0xc2000041U}, {3U, 0xbbbbbbbbU}, {14U, 0xc2000041U},
        {5U, 0x40000002U}, {13U, 0x12340000U}, {14U, 0x6edcbafaU},
        {1U, 0xc2000052U}, {14U, 0U}, {6U, 0xa0000000U},
    };
    set_mem_steps(k_write16, 13U);
    assert(run(write16, sizeof(write16), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 13U && probex_load_le64(s_reply.body + 12U) == 0U);

    uint8_t jtag_mem[] = {
        0x40U, 0x42U, 0x0fU, 0U, 4U, 0U, 2U, 0U,
        1U, 9U, 6U, 0x1fU, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
        5U, 12U, 7U, 16U, 1U, 0U, 2U, 0U, 0U, 0x40U, 0U, 0U, 0U, 0U,
    };
    static const mem_step_t k_jtag_read16[] = {
        {8U, 0x07000000U}, {3U, 0xc2000052U}, {6U, 0xa0000000U},
        {1U, 0xc2000041U}, {3U, 0xc2000041U}, {6U, 0xa0000000U},
        {5U, 0x40000002U}, {15U, 0x6edcbafaU}, {6U, 0xa0000000U},
        {1U, 0xc2000052U}, {6U, 0xa0000000U},
    };
    reset_wire();
    check_rejected(run(jtag_mem, sizeof(jtag_mem), 256U), PROBER_STATUS_NOT_CONFIGURED);
    s_jtag_attached = true;
    jtag_mem[10] = 1U; /* A single TMS high leaves Idle for Select-DR. */
    check_rejected(run(jtag_mem, sizeof(jtag_mem), 256U), PROBER_STATUS_INVALID_STATE);
    jtag_mem[10] = 6U;
    set_mem_steps(k_jtag_read16, 11U);
    assert(run(jtag_mem, sizeof(jtag_mem), 256U) == PROBER_STATUS_OK);
    assert(s_jtag_attached && s_jtag_state == JTAG_TAP_RUN_TEST_IDLE && s_starts == 0U && s_stops == 0U);
    assert(s_wire_calls == 12U && s_mem_step == 11U);
    assert(probex_load_le16(s_reply.body) == 2U && probex_load_le64(s_reply.body + 24U) == 0x6edcU);
}

static void check_logical_access_and_fault_recovery(void)
{
    uint8_t registers[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 2U, 0U,
        6U, 8U, 3U, 5U, 0xfcU, 0U, 0U, 0U, 0U, 0U,
        6U, 8U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
    };
    static const mem_step_t k_swd_registers[] = {
        {8U, 0x050000f0U}, {6U, 0U}, {15U, 0x12345678U}, {14U, 0x02880000U}, {6U, 0U}, {2U, 0x2ba01477U},
    };
    reset_wire();
    set_mem_steps(k_swd_registers, 6U);
    assert(run(registers, sizeof(registers), 256U) == PROBER_STATUS_OK);
    check_prefix(2U, UINT16_MAX, 0U);
    assert(s_mem_step == 6U && probex_load_le32(s_reply.body + 8U) == 1U);
    assert(probex_load_le64(s_reply.body + 12U) == 0x02880000U);

    static const mem_step_t k_swd_fault[] = {
        {8U, 0x050000f0U}, {6U, 1U}, {31U, 0U}, {16U, 0x1eU}, {2U, 0x2ba01477U},
    };
    registers[8] |= 0x80U;
    reset_wire();
    set_mem_steps(k_swd_fault, 5U);
    s_mem_failure = 2U;
    s_mem_failure_ack = 4U;
    assert(run(registers, sizeof(registers), 256U) == PROBER_STATUS_OK);
    check_prefix(2U, UINT16_MAX, 0U);
    assert(s_mem_step == 5U && probex_load_le32(s_reply.body + 8U) == 0x0804U);
    assert(probex_load_le64(s_reply.body + 12U) == 0U && probex_load_le64(s_reply.body + 24U) == 0x2ba01477U);

    reset_wire();
    set_mem_steps(k_swd_fault, 5U);
    s_mem_failure = 2U;
    s_mem_failure_ack = 4U;
    s_mem_failure_valid = false;
    assert(run(registers, sizeof(registers), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(0U, 0U, 4U);
    assert(s_mem_step == 3U);

    reset_wire();
    set_mem_steps(k_swd_fault, 5U);
    s_mem_failure = 0U;
    s_mem_failure_ack = 4U;
    assert(run(registers, sizeof(registers), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(0U, 0U, 4U);
    assert(s_mem_step == 1U); /* Cannot recover before the timing mode is known. */

    static const mem_step_t k_jtag_registers[] = {
        {8U, 0x050000f0U}, {15U, 0x02880000U}, {6U, 0x50000021U},
        {4U, 0x50000021U}, {6U, 0U}, {2U, 0x2ba01477U},
    };
    reset_wire();
    registers[4] = 4U;
    s_jtag_attached = true;
    set_mem_steps(k_jtag_registers, 6U);
    assert(run(registers, sizeof(registers), 256U) == PROBER_STATUS_OK);
    assert(s_jtag_attached && s_mem_step == 6U);
    assert(probex_load_le32(s_reply.body + 8U) == 0x0804U && probex_load_le64(s_reply.body + 24U) == 0x2ba01477U);

    static const uint8_t k_mem_fault[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        0x85U, 12U, 7U, 8U, 1U, 0U, 3U, 0U, 0U, 0x40U, 0U, 0U, 0U, 0U,
    };
    static const mem_step_t k_mem_restore[] = {
        {8U, 0x07000000U}, {6U, 0U}, {3U, 0U}, {14U, 0xc2000052U},
        {1U, 0xc2000040U}, {3U, 0U}, {14U, 0xc2000040U},
        {5U, 0x40000003U}, {15U, 0U}, {0U, 0x1eU},
        {1U, 0xc2000052U}, {14U, 0U}, {6U, 0U},
    };
    reset_wire();
    set_mem_steps(k_mem_restore, 13U);
    s_mem_failure = 8U;
    s_mem_failure_ack = 4U;
    assert(run(k_mem_fault, sizeof(k_mem_fault), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 13U && probex_load_le32(s_reply.body + 8U) == 0x0804U);

    reset_wire();
    set_mem_steps(k_mem_restore, 13U);
    s_mem_failure = 8U;
    assert(run(k_mem_fault, sizeof(k_mem_fault), 256U) == PROBER_STATUS_BUSY);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 9U);

    reset_wire();
    registers[4] = 3U;
    registers[8] = 0x84U;
    check_rejected(run(registers, sizeof(registers), 256U), PROBER_STATUS_INVALID_ARGUMENT);
}

static void check_swd_target_select(void)
{
    const uint32_t targetsel = 0x11002927U;
    uint8_t request[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        7U, 8U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U,
    };
    probex_store_le32(request + 10U, targetsel);
    const swd_phase_t phases[] = {
        {UINT64_MAX, 56U, true}, {0xe3bcU, 16U, true},
        {UINT64_MAX, 56U, true}, {0x33bbbbbaU, 31U, true},
        {0xffU, 8U, true}, {UINT64_C(0x86852d956209f392), 64U, true},
        {UINT64_C(0x19bc0ea2e3ddafe9), 64U, true}, {0x1a0U, 12U, true},
        {UINT64_MAX, 56U, true}, {0U, 2U, true}, {0x99U, 8U, true},
        {0U, 5U, false}, {targetsel | ((uint64_t)__builtin_parity(targetsel) << 32U), 35U, true},
    };
    mem_step_t registers[] = {
        {2U, 0x2ba02477U}, {8U, 2U}, {6U, 0x21002927U},
        {8U, 3U}, {6U, 0x10000001U}, {8U, 0U},
    };

    reset_wire();
    s_swd_phases = phases;
    s_swd_phases_count = 13U;
    set_mem_steps(registers, 6U);
    assert(run(request, sizeof(request), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_swd_phase == 13U && s_mem_step == 6U);
    assert(probex_load_le64(s_reply.body + 12U) == UINT64_C(0x110029272ba02477));

    reset_wire();
    request[14] = 0U;
    s_swd_phases = phases + 8U;
    s_swd_phases_count = 5U;
    registers[4].value = 0x20000001U;
    set_mem_steps(registers, 6U);
    assert(run(request, sizeof(request), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(0U, 0U, 0U);
    assert(s_swd_phase == 5U && s_mem_step == 6U);

    reset_wire();
    request[10] &= (uint8_t)~1U;
    check_rejected(run(request, sizeof(request), 256U), PROBER_STATUS_INVALID_ARGUMENT);
}

static void check_apv2_and_native_doubleword(void)
{
    uint8_t apv2[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        8U, 16U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
    };
    probex_store_le64(apv2 + 14U, UINT64_C(0x0000123498765dfc));
    static const mem_step_t k_apv2_swd[] = {
        {8U, 0U}, {2U, 0x2ba03477U}, {8U, 1U}, {2U, 48U}, {8U, 5U}, {4U, 0x1234U},
        {8U, 0x98765df0U}, {6U, 0U}, {15U, 0xaaaaaaaaU}, {14U, 0x24770011U}, {6U, 0U},
    };
    reset_wire();
    set_mem_steps(k_apv2_swd, 11U);
    assert(run(apv2, sizeof(apv2), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 11U && probex_load_le64(s_reply.body + 12U) == 0x24770011U);

    reset_wire();
    static const mem_step_t k_apv2_out_of_range[] = {
        {8U, 0U}, {2U, 0x2ba03477U}, {8U, 1U}, {2U, 32U}, {8U, 0U},
    };
    set_mem_steps(k_apv2_out_of_range, 5U);
    assert(run(apv2, sizeof(apv2), 256U) == PROBER_STATUS_UNAVAILABLE);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 5U);

    static const mem_step_t k_apv2_jtag[] = {
        {8U, 0U}, {2U, 0x2ba03477U}, {8U, 1U}, {2U, 48U}, {8U, 5U}, {4U, 0x1234U},
        {8U, 0x98765df0U}, {15U, 0x24770011U}, {6U, 0U},
    };
    reset_wire();
    apv2[4] = 4U;
    s_jtag_attached = true;
    s_jtag_v1 = true;
    set_mem_steps(k_apv2_jtag, 9U);
    assert(run(apv2, sizeof(apv2), 256U) == PROBER_STATUS_OK);
    assert(s_jtag_attached && s_mem_step == 9U && probex_load_le64(s_reply.body + 12U) == 0x24770011U);

    uint8_t memory[38] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        9U, 28U, 5U, 64U, 1U, 0U,
    };
    probex_store_le64(memory + 14U, 7U);
    probex_store_le64(memory + 22U, UINT64_C(0x0000000120000000));
    mem_step_t native64[] = {
        {8U, 0U}, {2U, 0x2ba02477U}, {8U, 0x070000f0U}, {6U, 0U},
        {15U, 0U}, {14U, 0x24770011U}, {7U, 0U}, {14U, 6U}, {6U, 0U},
        {8U, 0x07000000U}, {3U, 0U}, {14U, 0xc2000052U},
        {1U, 0xc2000043U}, {3U, 0U}, {14U, 0xc2000043U},
        {9U, 1U}, {5U, 0x20000000U},
        {15U, 0U}, {15U, 0x89abcdefU}, {14U, 0x01234567U},
        {9U, 0U}, {1U, 0xc2000052U}, {14U, 0U}, {6U, 0U},
    };
    reset_wire();
    set_mem_steps(native64, 24U);
    assert(run(memory, sizeof(memory), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 24U && probex_load_le64(s_reply.body + 12U) == UINT64_C(0x0123456789abcdef));

    reset_wire();
    memory[12] = 0U;
    probex_store_le64(memory + 30U, UINT64_C(0x0123456789abcdef));
    native64[17] = (mem_step_t){13U, 0x89abcdefU};
    native64[18] = (mem_step_t){13U, 0x01234567U};
    set_mem_steps(native64, 24U);
    assert(run(memory, sizeof(memory), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 24U && probex_load_le64(s_reply.body + 12U) == 0U);

    reset_wire();
    native64[7].value = 2U; /* No native wide data capability. */
    set_mem_steps(native64, 9U);
    assert(run(memory, sizeof(memory), 256U) == PROBER_STATUS_UNAVAILABLE);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 9U);

    reset_wire();
    native64[7].value = 6U;
    set_mem_steps(native64, 24U);
    s_mem_failure = 18U; /* The second DRW did not complete. TAR high was set. */
    assert(run(memory, sizeof(memory), 256U) == PROBER_STATUS_BUSY);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 19U && arm_dap_tar_high_needs_clear(7U));

    static const uint8_t k_legacy_write[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U,
        5U, 12U, 7U, 32U, 0U, 0U, 0U, 0U, 0U, 0x40U, 0x78U, 0x56U, 0x34U, 0x12U,
    };
    static const mem_step_t k_legacy_recovery[] = {
        /* Recover the prior high TAR before staging ordinary legacy MEM. */
        {8U, 0U}, {2U, 0x2ba02477U}, {8U, 0x07000000U}, {6U, 0U},
        {3U, 0U}, {14U, 0xc2000043U}, {6U, 0U},
        {8U, 0x070000f0U}, {7U, 0U}, {14U, 6U}, {8U, 0x07000000U},
        {9U, 0U}, {14U, 0U}, {11U, 0U}, {14U, 0U}, {6U, 0U},
        /* This DRW may be written only after zero TAR high has completed. */
        {8U, 0x07000000U}, {6U, 0U}, {3U, 0U}, {14U, 0xc2000043U},
        {1U, 0xc2000042U}, {3U, 0U}, {14U, 0xc2000042U},
        {5U, 0x40000000U}, {13U, 0x12345678U}, {14U, 0U},
        {1U, 0xc2000043U}, {14U, 0U}, {6U, 0U},
    };
    reset_wire();
    set_mem_steps(k_legacy_recovery, 29U);
    s_mem_failure = 11U;
    s_mem_failure_ack = 4U;
    assert(run(k_legacy_write, sizeof(k_legacy_write), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 12U);

    reset_wire();
    mem_step_t failed_readback[29];
    memcpy(failed_readback, k_legacy_recovery, sizeof(failed_readback));
    failed_readback[14].value = 1U;
    set_mem_steps(failed_readback, 29U);
    assert(run(k_legacy_write, sizeof(k_legacy_write), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(0U, 0U, 0U);
    assert(s_mem_step == 15U);

    reset_wire();
    set_mem_steps(k_legacy_recovery, 29U);
    assert(run(k_legacy_write, sizeof(k_legacy_write), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 29U);

    reset_wire();
    memory[10] = 6U;
    memory[12] = 1U;
    probex_store_le64(memory + 14U, UINT64_C(0x0000123498765000));
    probex_store_le64(memory + 30U, 0U);
    native64[7].value = 6U;
    native64[9].value = 0x98765d00U;
    native64[17] = (mem_step_t){15U, 0U};
    native64[18] = (mem_step_t){15U, 0x89abcdefU};
    mem_step_t mem_ap_v2[28];
    memcpy(mem_ap_v2, k_apv2_swd, 7U * sizeof(mem_step_t));
    memcpy(mem_ap_v2 + 7U, native64 + 3U, 21U * sizeof(mem_step_t));
    set_mem_steps(mem_ap_v2, 28U);
    assert(run(memory, sizeof(memory), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_mem_step == 28U && probex_load_le64(s_reply.body + 12U) == UINT64_C(0x0123456789abcdef));
}

static probex_status_t run_pins(const uint8_t *body, uint16_t size)
{
    const probex_session_t session = {.hello_complete = true, .host_max_rx_body = 256U};
    const tunnel_frame_t request = {.body = body, .body_length = size, .opcode = ARM_OP_SWJ_PINS};
    return handle_arm_swj_pins(&session, &request, &s_reply);
}

static void check_swj_pins(void)
{
    reset_wire();
    assert(run_pins(NULL, 0U) == PROBER_STATUS_OK);
    assert(probex_load_le32(s_reply.body) == 0x0f070303U && probex_load_le32(s_reply.body + 4U) == 20000U);

    uint8_t pins[] = {4U, 0U, 8U, 0U, 0U, 0U, 0U, 0U};
    check_rejected(run_pins(pins, sizeof(pins)), PROBER_STATUS_UNAVAILABLE);
    assert(s_pin_calls == 0U);
    pins[0] = 3U;
    pins[1] = 3U;
    pins[2] = 3U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_swj_transport == 3U && s_bus_open && s_starts == 1U && s_reply.body[0] == 3U);
    pins[2] = 0U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_starts == 1U && s_reply.body[0] == 3U);
    tunnel_arm_release_swj_pins();
    assert(!s_bus_open && s_stops == 1U && !(s_pin_level & 1U));

    reset_wire();
    s_jtag_attached = true;
    pins[0] = 4U;
    pins[1] = 2U;
    pins[2] = 2U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_jtag_state == JTAG_TAP_RUN_TEST_IDLE && s_jtag_attached);
    pins[1] = 1U;
    pins[2] = 1U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_jtag_state == JTAG_TAP_SELECT_DR_SCAN && s_jtag_attached);
    tunnel_arm_release_swj_pins();
    assert(s_jtag_state == JTAG_TAP_SELECT_DR_SCAN && s_jtag_attached && !(s_pin_level & 1U));

    reset_wire();
    s_jtag_attached = true;
    s_reset_available = true;
    assert(run_pins(NULL, 0U) == PROBER_STATUS_OK);
    assert(probex_load_le32(s_reply.body) == 0x8f878383U);
    pins[1] = 0U;
    pins[2] = 0x80U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_reset_asserted && s_reset_writes == 1U && !s_jtag_attached && s_stops == 1U);

    reset_wire();
    s_jtag_attached = true;
    s_pin_held_mask = 1U;
    pins[1] = 1U;
    pins[2] = 1U;
    pins[4] = 75U;
    assert(run_pins(pins, sizeof(pins)) == PROBER_STATUS_OK);
    assert(s_pin_waits == 75U && s_reply.body[0] == 0U && !s_jtag_attached);
}

/* A short unaligned host buffer head, a full TAR window, then the tail. */
void *probex_memcpy(void *dst, const void *src, size_t bytes)
{
    return memcpy(dst, src, bytes);
}

static unsigned window_index;
static uint8_t *window_data;
static const unsigned lengths[] = {2U, 256U, 2U};
static const unsigned offsets[] = {0U, 2U, 258U};

bool arm_jtag_selected(void)
{
    return s_jtag_attached;
}

probex_status_t arm_jtag_memory(uint8_t ap, uint32_t address, unsigned words,
                                const uint8_t *write, uint8_t *read)
{
    (void)ap;
    (void)address;
    (void)words;
    (void)write;
    (void)read;
    assert(false);
    return PROBER_STATUS_UNAVAILABLE;
}

bool probex_swd_start(uint32_t hz)
{
    return probex_swd_start_sequence(hz);
}

bool probex_swd_mem_ap_burst(unsigned words, const uint8_t *write, uint8_t *read)
{
    assert(s_bus_open && window_index < 3U && words == lengths[window_index]);
    assert(write == window_data + offsets[window_index] * 4U && read == NULL);
    ++window_index;
    return true;
}

bool probex_swd_rtt_read_burst(uint32_t address, unsigned words, uint8_t *read)
{
    assert(s_bus_open && window_index < 3U && words == lengths[window_index]);
    assert(read == window_data + offsets[window_index] * 4U);
    assert(address == 0x3f8U + offsets[window_index] * 4U);
    memset(read, (int)++window_index, words * 4U);
    return true;
}

static void check_full_window(void)
{
    const mem_step_t steps[] = {
        {8U, 0U}, {3U, 0U}, {14U, 0x40U}, {1U, 0x52U},
        {5U, 0x3f8U}, {5U, 0x400U}, {5U, 0x800U}, {14U, 0U}, {6U, 0U},
    };
    const mem_step_t reads[] = {{8U, 0U}, {3U, 0U}, {14U, 0x40U}, {1U, 0x52U}, {6U, 0U}};
    _Alignas(4) uint8_t buffer[1042] = {0};
    s_full_window = true;
    window_data = buffer + 1U;
    for (unsigned write = 0; write < 2U; ++write) {
        reset_wire();
        window_index = 0U;
        set_mem_steps(write ? steps : reads, write ? 9U : 5U);
        assert(arm_dap_memory(100000U, 0U, 0x3f8U, 260U, write ? window_data : NULL,
                              write ? NULL : window_data, false) == PROBER_STATUS_OK);
        assert(!s_bus_open && window_index == 3U && s_mem_step == s_mem_steps_count);
        assert(buffer[0] == 0U && buffer[1041] == 0U);
        for (unsigned i = 0; i < 1040U; ++i) {
            assert(window_data[i] == (i < 8U ? 1U : i < 1032U ? 2U : 3U));
        }
    }
    window_data = NULL;
    s_full_window = false;
}

static bool sequences;

bool probex_swd_mem_sequence_ready(void)
{
    return sequences && s_bus_open;
}

bool probex_swd_mem_sequence(uint8_t first, uint8_t last, uint32_t *a, uint32_t *b)
{
    assert(probex_swd_mem_sequence_ready());
    uint32_t discarded;
    if ((first & 3U) == 3U && last == 6U)
        return test_mem_exchange(first, &discarded) && test_mem_exchange(14U, a) && test_mem_exchange(last, b);
    return test_mem_exchange(first, a) && test_mem_exchange(last, b);
}

static unsigned transactions;

bool probex_swd_transaction(probex_swd_transaction_t op, uint32_t prefix, unsigned words,
                            const uint8_t *src, probex_swd_result_t *result)
{
    static uint32_t data[PROBEX_SWD_TRANSACTION_WORDS];
    assert(probex_swd_mem_sequence_ready() && words && words <= PROBEX_SWD_TRANSACTION_WORDS);
    ++transactions;
    uint32_t discard;
    result->data = src ? NULL : data;
    result->status = 0U;
    if (op == PROBEX_SWD_SELECT_CSW) {
        assert(words == 1U && !src);
        return test_mem_exchange(8U, &prefix) && test_mem_exchange(3U, &discard) &&
               test_mem_exchange(14U, data);
    }
    assert(op == PROBEX_SWD_MEMORY || (op == PROBEX_SWD_REG_POLL && !src && words == 1U));
    if (!test_mem_exchange(5U, &prefix)) return false;
    for (unsigned i = 0; i < words; ++i) {
        if (src) {
            uint32_t value = probex_load_le32(src + i * 4U);
            if (!test_mem_exchange(13U, &value)) return false;
        } else if (!test_mem_exchange(op == PROBEX_SWD_REG_POLL ? 3U : 15U, i ? data + i - 1U : &discard)) {
            return false;
        }
    }
    return test_mem_exchange(14U, src ? &discard : data + words - 1U) &&
           test_mem_exchange(6U, &result->status);
}

static void check_transaction_limit(void)
{
    mem_step_t steps[22] = {{8U, 0U}, {3U, 0U}, {14U, 0x52U}, {5U, 0x3c0U}};
    uint8_t buf[66];
    sequences = true;
    for (unsigned sticky = 0; sticky < 2; ++sticky) {
        reset_wire();
        transactions = 0;
        memset(buf, 0xab, sizeof buf);
        for (unsigned i = 0; i < 16U; ++i)
            steps[4U + i] = (mem_step_t){15U, i};
        steps[20] = (mem_step_t){14U, 16U};
        steps[21] = (mem_step_t){6U, sticky ? 0x20U : 0U};
        set_mem_steps(steps, 22U);
        assert(arm_dap_memory(1000000U, 0U, 0x3c0U, 16U, NULL, buf + 1U, false) ==
               (sticky ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK));
        assert(transactions == 2U && s_mem_step == 22U && !s_bus_open);
        for (unsigned i = 0; i < 16U; ++i)
            assert(probex_load_le32(buf + 1U + i * 4U) == (sticky ? 0xababababU : i + 1U));
        assert(buf[0] == 0xab && buf[65] == 0xab);
    }
    /* An unaligned host buffer is fine, but TAR must be rewritten when
     * even a two-word transfer straddles a 1 KiB address window. */
    const mem_step_t crossing[] = {
        {8U, 0U}, {3U, 0U}, {14U, 0x52U}, {5U, 0x3fcU}, {13U, 1U},
        {5U, 0x400U}, {13U, 2U}, {14U, 0U}, {6U, 0U},
    };
    reset_wire();
    transactions = 0U;
    set_mem_steps(crossing, 9U);
    probex_store_le32(buf + 1U, 1U);
    probex_store_le32(buf + 5U, 2U);
    assert(arm_dap_memory(1000000U, 0U, 0x3fcU, 2U, buf + 1U, NULL, false) == PROBER_STATUS_OK);
    assert(transactions == 1U && s_mem_step == 9U && !s_bus_open);
    sequences = false;
}

static void check_transactions(void)
{
    mem_step_t steps[] = {
        {8U, 0x02000000U}, {3U, 0U}, {14U, 0x40U}, {1U, 0x52U},
        {5U, 0x100U}, {13U, 15U}, {14U, 0x1234U}, {6U, 0U},
    };
    sequences = true;
    for (unsigned write = 0; write < 2; ++write) {
        steps[5].request = write ? 13U : 15U;
        for (unsigned fault = 0; fault <= 8U; ++fault) {
            reset_wire();
            transactions = 0U;
            set_mem_steps(steps, 8U);
            s_mem_failure = fault;
            uint8_t data[4] = {15U};
            assert(arm_dap_memory(1000000U, 2U, 0x100U, 1U, write ? data : NULL,
                                  write ? NULL : data, false) ==
                   (fault == 8U ? PROBER_STATUS_OK : PROBER_STATUS_IO_FAULT));
            assert(!s_bus_open && transactions == 1U + (fault >= 4U));
            assert(s_mem_step == (fault < 8U ? fault + 1U : 8U));
            assert(probex_load_le32(data) == (write || fault < 8U ? 15U : 0x1234U));
        }
    }
    sequences = false;
}

static bool window_fail;

bool probex_swd_write_window(uint32_t address, unsigned words, const uint8_t *src)
{
    assert(s_bus_open && window_index < 3U && words == lengths[window_index]);
    assert(src == window_data + offsets[window_index] * 4U);
    assert(address == 0x3f8U + offsets[window_index] * 4U);
    ++window_index;
    return !window_fail || window_index != 2U;
}

static void check_write_window(void)
{
    const mem_step_t steps[] = {
        {8U, 0U}, {3U, 0U}, {14U, 0x52U}, {14U, 0U}, {6U, 0U},
    };
    uint8_t buffer[1041] = {0};
    s_full_window = sequences = true;
    window_data = buffer + 1U;
    for (unsigned failed = 0U; failed <= 1U; ++failed) {
        reset_wire();
        window_fail = failed != 0U;
        window_index = 0U;
        set_mem_steps(steps, failed ? 3U : 5U);
        assert(arm_dap_memory(1000000U, 0U, 0x3f8U, 260U, window_data, NULL, false) ==
               (failed ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK));
        assert(!s_bus_open && window_index == (failed ? 2U : 3U) && s_mem_step == s_mem_steps_count);
    }
    window_data = NULL;
    window_fail = sequences = s_full_window = false;
}

static void check_bidirectional_batch(void)
{
    const mem_step_t steps[] = {
        {8U, 0U}, {3U, 0U}, {14U, 0x52U},
        {5U, 0x100U}, {13U, 15U}, {14U, 0U}, {6U, 0U},
        {5U, 0x104U}, {15U, 0U}, {14U, 42U}, {6U, 0U},
        {5U, 0x100U}, {13U, 42U}, {14U, 0U}, {6U, 0x20U},
    };
    reset_wire();
    sequences = true;
    set_mem_steps(steps, sizeof(steps) / sizeof(steps[0]));
    uint8_t data[4] = {15U};
    assert(arm_dap_memory(1000000U, 0U, 0x100U, 1U, data, NULL, true) == PROBER_STATUS_OK);
    assert(!arm_dap_read_batch_matches(1000000U, 0U));
    assert(arm_dap_memory(1000000U, 0U, 0x104U, 1U, NULL, data, true) == PROBER_STATUS_OK);
    assert(arm_dap_read_batch_matches(1000000U, 0U) && probex_load_le32(data) == 42U);
    assert(arm_dap_memory(1000000U, 0U, 0x100U, 1U, data, NULL, true) == PROBER_STATUS_IO_FAULT);
    assert(s_starts == 1U && !s_bus_open && s_mem_step == s_mem_steps_count);
    sequences = false;
}

static void check_register_window(bool fused)
{
    const mem_step_t steps[] = {
        {8U, 0x02000000U}, {3U, 0U}, {14U, 0x52U},
        {5U, 0xe000edf0U}, {8U, 0x02000010U},
        {5U, 15U}, {3U, 0U}, {14U, 0x20000U}, {6U, 0U},
        {3U, 0U}, {14U, 0x30000U}, {6U, 0U},
        {11U, 0U}, {14U, 0x1234U}, {6U, 0U},
        {11U, 0U}, {14U, 0x5678U}, {6U, 0x20U},
        {5U, 15U}, {3U, 0U}, {14U, 0x30000U}, {6U, 0x20U},
        {8U, 0x02000000U},
    };
    reset_wire();
    sequences = fused;
    set_mem_steps(steps, sizeof(steps) / sizeof(steps[0]));
    assert(arm_dap_prepare_read_batch(1000000U, 2U) == PROBER_STATUS_OK);
    uint32_t value = 15U;
    const uint8_t selector = 15U;
    assert(arm_dap_window_read(0U, &value, &selector) == PROBER_STATUS_INVALID_STATE);
    assert(arm_dap_window_begin(1000000U, 1U, 0xe000edf0U) == PROBER_STATUS_UNAVAILABLE);
    assert(arm_dap_window_begin(1000000U, 2U, 0xe000edf0U) == PROBER_STATUS_OK);
    assert(!arm_dap_read_batch_matches(1000000U, 2U));
    assert(arm_dap_window_read(16U, &value, NULL) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(arm_dap_window_read(8U, &value, &selector) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(arm_dap_window_read(0U, &value, &selector) == PROBER_STATUS_OK && value == 0x20000U);
    assert(arm_dap_window_read(0U, &value, NULL) == PROBER_STATUS_OK && value == 0x30000U);
    assert(arm_dap_window_read(8U, &value, NULL) == PROBER_STATUS_OK && value == 0x1234U);
    assert(arm_dap_window_read(8U, &value, NULL) == PROBER_STATUS_IO_FAULT && value == 0x1234U);
    assert(arm_dap_window_read(0U, &value, &selector) == PROBER_STATUS_IO_FAULT && value == 0x1234U);
    assert(arm_dap_window_end() == PROBER_STATUS_OK);
    assert(arm_dap_window_end() == PROBER_STATUS_INVALID_STATE);
    assert(arm_dap_read_batch_matches(1000000U, 2U));
    arm_dap_close_batch();
    assert(!s_bus_open && s_mem_step == s_mem_steps_count);
    sequences = false;
}

#ifdef PROBEX_ENABLE_ARM_NATIVE_DEBUG
bool tunnel_riscv_debug_any_stream_active(void) { return false; }
bool arm_jtag_dap_in_idle(void) { return s_jtag_state == JTAG_TAP_RUN_TEST_IDLE; }
probex_status_t arm_jtag_core_begin(uint8_t ap, uint32_t address)
{
    (void)ap;
    (void)address;
    return PROBER_STATUS_UNAVAILABLE;
}
probex_status_t arm_jtag_core_end(uint8_t ap)
{
    (void)ap;
    return PROBER_STATUS_UNAVAILABLE;
}
probex_status_t arm_jtag_core_read(unsigned offset, uint32_t *value, const uint8_t *selector)
{
    (void)offset;
    (void)value;
    (void)selector;
    return PROBER_STATUS_UNAVAILABLE;
}

static void check_apv2_extensions(const probex_session_t *session)
{
    /* Non-secure debug on an M55 with integer MVE. Never issue the secure
     * register write, but complete the remaining two reads in order. */
    static const mem_step_t steps[] = {
        {8, 0}, {2, 0x2ba03477}, {8, 1}, {2, 32},
        {8, 0xdf0}, {15, 0x24770011}, {7, 0}, {6, 0},
        {8, 0xd00}, {3, 0x42}, {6, 0},
        {5, ARM_CORE_DHCSR}, {15, 0x30000}, {6, 0},
        {5, ARM_CORE_CPUID}, {15, 0x410fd220}, {6, 0},
        {5, ARM_CORE_PFR1}, {15, 0x10}, {6, 0},
        {5, ARM_CORE_MVFR0}, {15, 0}, {6, 0},
        {5, ARM_CORE_MVFR1}, {15, 0x100}, {6, 0},
        {5, ARM_CORE_DCRDR}, {15, 0xfeed}, {6, 0},
        {5, ARM_CORE_DCRSR}, {13, 0x23}, {6, 0},
        {5, ARM_CORE_DHCSR}, {15, 0x30000}, {6, 0},
        {5, ARM_CORE_DCRDR}, {15, 1}, {6, 0},
        {5, ARM_CORE_DCRSR}, {13, 0x24}, {6, 0},
        {5, ARM_CORE_DHCSR}, {15, 0x30000}, {6, 0},
        {5, ARM_CORE_DCRDR}, {15, 0xff}, {6, 0},
        {5, ARM_CORE_DCRDR}, {13, 0xfeed}, {6, 0},
    };
    const uint8_t body[32] = {0x40, 0x42, 0x0f, 0, 0, 0x83, 1, 0x22, 42, 0, 0, 0,
                              0, 0x23, 0, 0, 0, 0, 0, 0x24};
    const tunnel_frame_t request = {.body = body, .body_length = sizeof(body)};
    reset_wire();
    s_jtag_attached = s_jtag_v1 = true;
    set_mem_steps(steps, sizeof(steps) / sizeof(*steps));
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_OK);
    assert(s_reply.body[0] == 3 && s_reply.body[1] == PROBER_STATUS_UNAVAILABLE);
    assert(!s_reply.body[6] && probex_load_le32(s_reply.body + 7) == 1);
    assert(!s_reply.body[11] && probex_load_le32(s_reply.body + 12) == 0xff);
    assert(s_mem_step == s_mem_steps_count && !s_starts && !s_stops);
    reset_wire();
}

static void check_apv2_jtag_point(const probex_session_t *session)
{
    static const mem_step_t install[] = {
        {8, 0}, {2, 0x2ba03477}, {8, 1}, {2, 48}, {8, 5}, {4, 1},
        {8, 0xdf0}, {15, 0x24770011}, {7, 0}, {6, 0},
        {8, 0xd00}, {3, 0x42}, {6, 0},
        {5, ARM_CORE_CPUID}, {15, 0x410fd210}, {6, 0},
        {5, ARM_CORE_DHCSR}, {15, 0x30000}, {6, 0},
        {5, 0xe000ed30}, {15, 0}, {6, 0},
        {5, 0xe0002000}, {15, 0x10000011}, {6, 0},
        {5, 0xe0002008}, {15, 0}, {6, 0},
        {5, 0xe0002008}, {13, 0x2001}, {6, 0},
        {5, 0xe0002008}, {15, 0x2001}, {6, 0},
    };
    uint8_t body[28] = {11, 7, 0, 0, 0x40, 0x42, 0x0f, 0, 1, 0, 0, 0, 0, 0x20};
    probex_store_le64(body + 16, UINT64_C(0x100000000));
    body[24] = 1;
    body[26] = 2;
    tunnel_frame_t request = {.body = body, .body_length = sizeof(body)};
    reset_wire();
    s_jtag_attached = s_jtag_v1 = true;
    set_mem_steps(install, sizeof(install) / sizeof(*install));
    assert(tunnel_arm_native_handle(session, &request, &s_reply) == PROBER_STATUS_OK);
    assert(s_reply.body[0] == 7 && !s_reply.body[1] && !s_reply.body[2]);
    assert(probex_load_le32(s_reply.body + 28) == 1);
    assert(s_mem_step == s_mem_steps_count && !s_starts && !s_stops);
    body[1] = 9;
    body[13] = 0;
    request.body_length = 24;
    body[20] = 0;
    assert(tunnel_arm_native_handle(session, &request, &s_reply) == PROBER_STATUS_UNAVAILABLE);
    body[20] = 1;
    assert(tunnel_arm_native_handle(session, &request, &s_reply) == PROBER_STATUS_OK);
    assert(s_reply.body[0] == 7 && s_reply.body_length == 32);
    reset_wire();
}

static void check_core_apv2(const probex_session_t *session)
{
    /* One selection and CSW save/restore around a mixed read/write batch. */
    static const mem_step_t steps[] = {
        {8U, 0U}, {2U, 0x2ba03477U}, {8U, 1U}, {2U, 48U}, {8U, 5U}, {4U, 0x1234U},
        {8U, 0x98765df0U}, {6U, 0U}, {15U, 0U}, {14U, 0x24770011U},
        {7U, 0U}, {14U, 0U}, {6U, 0U}, {8U, 0x98765d00U}, {3U, 0U}, {14U, 0xc2000052U},
        {6U, 0U}, {1U, 0xc2000042U}, {3U, 0U}, {14U, 0xc2000042U}, {6U, 0U},
        {5U, ARM_CORE_DHCSR}, {15U, 0U}, {14U, 0x30000U}, {6U, 0U},
        {5U, ARM_CORE_DCRDR}, {15U, 0U}, {14U, 0xbeefU}, {6U, 0U},
        {5U, ARM_CORE_DCRSR}, {13U, 1U}, {14U, 0U}, {6U, 0U},
        {5U, ARM_CORE_DHCSR}, {15U, 0U}, {14U, 0x30000U}, {6U, 0U},
        {5U, ARM_CORE_DCRDR}, {15U, 0U}, {14U, 0xabcdU}, {6U, 0U},
        {5U, ARM_CORE_DCRDR}, {13U, 42U}, {14U, 0U}, {6U, 0U},
        {5U, ARM_CORE_DCRSR}, {13U, 0x10002U}, {14U, 0U}, {6U, 0U},
        {5U, ARM_CORE_DHCSR}, {15U, 0U}, {14U, 0x30000U}, {6U, 0U},
        {5U, ARM_CORE_DCRDR}, {13U, 0xbeefU}, {14U, 0U}, {6U, 0U},
        {1U, 0xc2000052U}, {14U, 0U}, {6U, 0U},
    };
    uint8_t body[26] = {0x40, 0x42, 0x0f, 0, 0, 0x82, 0, 1, 0, 0, 0, 0, 1, 2, 42};
    probex_store_le64(body + 18U, UINT64_C(0x123498765000));
    tunnel_frame_t request = {.body = body, .body_length = sizeof(body)};
    reset_wire();
    body[4] = 1U;
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_INVALID_ARGUMENT);
    body[4] = 0U;
    body[18] = 1U;
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_INVALID_ARGUMENT);
    body[18] = 0U;
    --request.body_length;
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_LENGTH_MISMATCH);
    ++request.body_length;
    assert(!s_starts);
    set_mem_steps(steps, sizeof(steps) / sizeof(*steps));
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_OK);
    assert(s_reply.body_length == 11U && s_reply.body[0] == 2U && !s_reply.body[1] && !s_reply.body[6]);
    assert(probex_load_le32(s_reply.body + 2U) == 0xabcdU);
    assert(s_mem_step == s_mem_steps_count && !s_bus_open && s_stops == 1U);
    reset_wire();
    set_mem_steps(steps, sizeof(steps) / sizeof(*steps));
    s_mem_failure = s_mem_steps_count - 1U;
    s_mem_failure_valid = false;
    assert(handle_arm_core_register_batch(session, &request, &s_reply) == PROBER_STATUS_IO_FAULT);
    assert(s_mem_step == s_mem_steps_count && !s_bus_open);
    reset_wire();
}
#endif

static void test_core_selectors(void)
{
    for (unsigned i = 0x18U; i <= 0x1fU; ++i)
        assert(arm_core_valid_selector(i));
    assert(!arm_core_valid_selector(0x20U) && !arm_core_valid_selector(0x25U));
    const arm_core_extensions_t nonsecure = {.mainline = true, .security = true};
    assert(arm_core_selector_status(0x22U, 0, 0, &nonsecure) == PROBER_STATUS_UNAVAILABLE);
    assert(arm_core_selector_status(0x23U, 0, 0, &nonsecure) == PROBER_STATUS_OK);
    const arm_core_extensions_t full = {true, true, true};
    const uint8_t selectors[] = {0x21U, 0x22U, 0x23U, 0x24U, 0x40U, 0x5fU};
    for (unsigned i = 0; i < sizeof(selectors); ++i) {
        const uint8_t sel = selectors[i];
        assert(arm_core_valid_selector(sel));
        assert(arm_core_selector_status(sel, 0U, 0x100U, &full) == PROBER_STATUS_OK);
        assert(arm_core_selector_status(sel, 0x20U, 0U, &full) ==
               (sel == 0x24U ? PROBER_STATUS_UNAVAILABLE : PROBER_STATUS_OK));
        assert(arm_core_selector_status(sel, 0U, 0U, &full) ==
               (sel == 0x22U || sel == 0x23U ? PROBER_STATUS_OK : PROBER_STATUS_UNAVAILABLE));
    }
}

int main(void)
{
    test_core_selectors();
    check_transaction_limit();
    check_transactions();
    check_register_window(true);
    check_register_window(false);
    check_bidirectional_batch();
    check_full_window();
    check_write_window();
    reset_wire();
    const probex_session_t session = {.hello_complete = true, .host_max_rx_body = 256U};
    const tunnel_frame_t caps_request = {.opcode = ARM_OP_GET_DFP_CAPS};
    assert(handle_get_dfp_caps(&session, &caps_request, &s_reply) == PROBER_STATUS_OK);
    assert(s_reply.body_length == 12U && s_reply.body[0] == 1U && s_reply.body[1] == 16U);
#ifdef PROBEX_ENABLE_ARM_NATIVE_DEBUG
    assert(probex_load_le16(s_reply.body + 2U) == 0U && probex_load_le16(s_reply.body + 4U) == 0x7bdbU);
    assert(probex_load_le16(s_reply.body + 6U) == 0xfef5U && probex_load_le32(s_reply.body + 8U) == 20000U);
    check_core_apv2(&session);
    check_apv2_jtag_point(&session);
    check_apv2_extensions(&session);
#else
    assert(probex_load_le16(s_reply.body + 2U) == 0U && probex_load_le16(s_reply.body + 4U) == 0x5bdbU);
    assert(probex_load_le16(s_reply.body + 6U) == 0xdef5U && probex_load_le32(s_reply.body + 8U) == 20000U);
#endif

    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_OK);
    check_prefix(3U, UINT16_MAX, 0U);
    assert(s_wire_calls == 3U);
    assert(probex_load_le32(s_reply.body + 8U) == 0U && probex_load_le64(s_reply.body + 12U) == 0U);
    assert(probex_load_le32(s_reply.body + 20U) == 0U && probex_load_le64(s_reply.body + 24U) == UINT64_C(0x123456abcdef9087));
    assert(probex_load_le32(s_reply.body + 32U) == 1U && probex_load_le64(s_reply.body + 36U) == UINT32_C(0x2ba01477));

    reset_wire();
    static const uint8_t k_capture[] = {
        0x40U, 0x42U, 0x0fU, 0U, 3U, 0U, 1U, 0U, 2U, 1U, 64U,
    };
    assert(run(k_capture, sizeof(k_capture), 256U) == PROBER_STATUS_OK);
    check_prefix(1U, UINT16_MAX, 0U);
    assert(s_wire_calls == 1U);
    assert(probex_load_le64(s_reply.body + 12U) == UINT64_C(0x123456abcdef9087));

    reset_wire();
    check_rejected(run(k_mixed, sizeof(k_mixed) - 1U, 256U), PROBER_STATUS_LENGTH_MISMATCH);
    check_rejected(run(k_mixed, sizeof(k_mixed), 43U), PROBER_STATUS_OVERFLOW);
    uint8_t malformed[sizeof(k_mixed)];
    memcpy(malformed, k_mixed, sizeof(malformed));
    malformed[sizeof(malformed) - 1U] = 1U; /* DAP read value must be zero. */
    check_rejected(run(malformed, sizeof(malformed), 256U), PROBER_STATUS_INVALID_ARGUMENT);
    malformed[4] = 4U;
    check_rejected(run(malformed, sizeof(malformed), 256U), PROBER_STATUS_UNAVAILABLE);
    s_owner_available = false;
    check_rejected(run(k_mixed, sizeof(k_mixed), 256U), PROBER_STATUS_RESOURCE_CONFLICT);
    s_owner_available = true;
    s_voltage_ok = false;
    check_rejected(run(k_mixed, sizeof(k_mixed), 256U), PROBER_STATUS_SAFETY_INTERLOCK);

    reset_wire();
    uint8_t too_slow[8U + 40U] = {0U};
    probex_store_le32(too_slow, 100000U);
    too_slow[4] = 3U;
    probex_store_le16(too_slow + 6U, 4U);
    for (unsigned i = 8U; i < sizeof(too_slow); i += 10U) {
        too_slow[i] = 4U;
        too_slow[i + 1U] = 8U;
    }
    check_rejected(run(too_slow, sizeof(too_slow), 256U), PROBER_STATUS_TIMEOUT);

    s_sequence_cycles = 980000U;
    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_TIMEOUT);
    check_prefix(2U, 2U, 0U);
    assert(s_wire_calls == 2U);

    reset_wire();
    uint8_t with_tail[sizeof(k_mixed) + 3U];
    memcpy(with_tail, k_mixed, sizeof(k_mixed));
    probex_store_le16(with_tail + 6U, 4U);
    with_tail[sizeof(k_mixed)] = 2U;
    with_tail[sizeof(k_mixed) + 1U] = 1U;
    with_tail[sizeof(k_mixed) + 2U] = 64U;
    s_dap_ack = 2U;
    assert(run(with_tail, sizeof(with_tail), 256U) == PROBER_STATUS_BUSY);
    check_prefix(2U, 2U, 2U);
    assert(s_wire_calls == 3U);

    reset_wire();
    s_dap_ack = 4U;
    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(2U, 2U, 4U);

    reset_wire();
    s_dap_ok = false;
    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_IO_FAULT);
    check_prefix(2U, 2U, 1U); /* Positive ACK with invalid parity. */

    reset_wire();
    s_reset_during_dap = true;
    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_CANCELLED);
    check_prefix(2U, 2U, 0U);

    reset_wire();
    s_voltage_drop_during_dap = true;
    assert(run(k_mixed, sizeof(k_mixed), 256U) == PROBER_STATUS_SAFETY_INTERLOCK);
    check_prefix(2U, 2U, 0U);
    check_new_wire_operations();
    check_logical_access_and_fault_recovery();
    check_swd_target_select();
    check_apv2_and_native_doubleword();
    check_swj_pins();
    return 0;
}
