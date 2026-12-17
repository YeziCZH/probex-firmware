/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <string.h>

#include "riscv_dtm_internal.h"
#include "board_hal.h"

static debug_transport_status_t transport = {
    .type = DEBUG_TRANSPORT_JTAG_GPIO, .generation = 1U, .clock_hz = 1000000U, .configured = true,
};
static bool dual_tap = true;
static bool compatibility_shifts;
static uint8_t instruction;
static unsigned hard_resets;
static unsigned chain_probes;
static uint8_t dtmcs_idle_cycles;
static const uint32_t dtm_idcode = 0x1000563dU;
static const uint32_t dmi_data = 0x89abcdefU;

static probex_board_info_t board;

const probex_board_info_t *probex_board_info(void)
{
    return &board;
}

debug_transport_status_t debug_transport_get_status(void)
{
    return transport;
}

void debug_transport_set_compatibility_shifts(bool enabled)
{
    compatibility_shifts = enabled;
}

bool debug_transport_tap_reset(void)
{
    instruction = RISCV_JTAG_IR_IDCODE;
    return true;
}

bool debug_transport_tap_scan_ir(const uint8_t *tdi, uint8_t *tdo, size_t bits)
{
    assert(bits == (dual_tap ? 10U : 5U));
    if (dual_tap) {
        assert((tdi[0] >> 5U) == 7U && tdi[1] == 3U);
    }
    instruction = tdi[0] & 0x1fU;
    memset(tdo, 0, (bits + 7U) / 8U);
    return true;
}

static void scan_dtmcs(const uint8_t *tdi, uint8_t *tdo)
{
    const uint32_t write = probex_load_le32(tdi);
    if (write != 0U) {
        assert(write == (RISCV_DTMCS_DMIHARDRESET | RISCV_DTMCS_DMIRESET));
        ++hard_resets;
    }
    probex_store_le32(tdo, 0x00000071U | ((uint32_t)dtmcs_idle_cycles << 12U));
}

bool debug_transport_tap_scan_dr(const uint8_t *tdi, uint8_t *tdo, size_t bits)
{
    if (instruction == RISCV_JTAG_IR_DTMCS) {
        assert(!dual_tap && bits == 32U);
        scan_dtmcs(tdi, tdo);
        return true;
    }
    assert(instruction == RISCV_JTAG_IR_IDCODE);
    assert(bits == 32U || bits == 96U);
    probex_store_le32(tdo, dtm_idcode);
    if (bits == 96U) {
        ++chain_probes;
        for (size_t i = 0U; i < 12U; ++i) {
            assert(tdi[i] == 0xffU);
        }
        probex_store_le32(tdo + 4U, dual_tap ? 0x790007a3U : UINT32_MAX);
        probex_store_le32(tdo + 8U, UINT32_MAX);
    }
    return true;
}

static void scan_dmi(const uint8_t *tdi, uint8_t *tdo, uint32_t idle)
{
    assert(instruction == RISCV_JTAG_IR_DMI && idle == 3U);
    const uint64_t expected = (UINT64_C(0x11) << 34U) | ((uint64_t)dmi_data << 2U) | 2U;
    for (size_t i = 0U; i < 6U; ++i) {
        assert(tdi[i] == (uint8_t)(expected >> (8U * i)));
    }
    const uint64_t response = UINT64_C(0x12345678) << 2U;
    for (size_t i = 0U; i < 5U; ++i) {
        tdo[i] = (uint8_t)(response >> (8U * i));
    }
}

bool debug_transport_tap_scan_dr_idle(const uint8_t *tdi, uint8_t *tdo, size_t bits, uint32_t idle)
{
    if (instruction == RISCV_JTAG_IR_DTMCS) {
        assert(bits == 33U && tdi[4] == 0U && idle == 0U);
        scan_dtmcs(tdi, tdo);
        tdo[4] = 0U;
    } else {
        assert(bits == (dual_tap ? 42U : 41U));
        scan_dmi(tdi, tdo, idle);
        if (dual_tap) {
            tdo[5] = 0U;
        }
    }
    return true;
}

bool debug_transport_tap_scan_dr_41_idle_data(const uint8_t tdi[6], uint8_t tdo[5], uint32_t idle)
{
    assert(!dual_tap && !compatibility_shifts);
    scan_dmi(tdi, tdo, idle);
    return true;
}

static void check_dmi(void)
{
    uint8_t response;
    uint32_t data;
    assert(dtm_scan_dmi(2U, 0x11U, dmi_data, &response, &data, 3U) == PROBER_STATUS_OK);
    assert(response == 0U && data == 0x12345678U);
}

int main(void)
{
    uint32_t idcode;
    assert(dtm_discover_dtm() == PROBER_STATUS_OK && !dtm_fixed_dmi_scanner_eligible());
    assert(riscv_dtm_gd32vf103_chain());
    assert(chain_probes == 1U);
    check_dmi();
    assert(riscv_dtm_verify_target_presence(&idcode) == PROBER_STATUS_OK && idcode == dtm_idcode);
    assert(chain_probes == 2U);
    check_dmi();
    riscv_dtm_hard_reset();
    assert(hard_resets == 1U);
    assert(dtm_discover_dtm() == PROBER_STATUS_OK && !dtm_fixed_dmi_scanner_eligible());

    /* A single TAP with zero minimum idle needs no variable-idle support. */
    dual_tap = false;
    dtmcs_idle_cycles = 0U;
    ++transport.generation;
    assert(dtm_discover_dtm() == PROBER_STATUS_OK && dtm_fixed_dmi_scanner_eligible());
    assert(!riscv_dtm_gd32vf103_chain());
    check_dmi();

    /* A fixed scanner may handle DTMCS.idle if the board advertises it. */
    dtmcs_idle_cycles = 1U;
    ++transport.generation;
    assert(dtm_discover_dtm() == PROBER_STATUS_OK && !dtm_fixed_dmi_scanner_eligible());
    check_dmi();
    board.dmi_41_variable_idle = true;
    assert(dtm_fixed_dmi_scanner_eligible());
    check_dmi();

    /* The onboard HPM5100 reports DTMCS 0x7071. Qualify each wire separately. */
    dtmcs_idle_cycles = 7U;
    ++transport.generation;
    assert(dtm_discover_dtm() == PROBER_STATUS_OK && dtm_fixed_dmi_scanner_eligible());
    transport.type = DEBUG_TRANSPORT_CJTAG_GPIO;
    assert(!dtm_fixed_dmi_scanner_eligible());
    board.cjtag_dmi_41_variable_idle = true;
    assert(dtm_fixed_dmi_scanner_eligible());
    g_dtm.trailing_bypass = true;
    assert(!dtm_fixed_dmi_scanner_eligible());
    return 0;
}
