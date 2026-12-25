/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "probex_pal.h"
static uint32_t now;
#define probex_pal_cycles32_now() now
#include "tunnel_arm_native.c"
#undef probex_pal_cycles32_now

static uint32_t cpuid, demcr, comp, mask, function;
static bool v8, pair;
static uint32_t lower, lower_function, fail_write, fail_restore;
static uint32_t dhcsr, dfsr, extra[13][2];
static unsigned slots = 2U;
static unsigned function_reads[15];

uint32_t probex_pal_cycles_hz(void) { return 100000000U; }
bool probex_usb_protocol_reset_pending(void) { return false; }
bool probex_board_voltage_matched_for_debug(void) { return true; }

probex_status_t arm_dap_memory(uint32_t hz, uint8_t ap, uint32_t address, unsigned words,
                               const uint8_t *write_data, uint8_t *read_data, bool keep_open)
{
    (void)hz;
    (void)ap;
    assert(words == 1U && keep_open);
    uint32_t fixed = 0U;
    uint32_t *reg = &fixed;
    if (!write_data && address >= DWT_COMP0 && address < DWT_COMP0 + 16U * slots &&
        (address - DWT_COMP0) % 16U == 8U)
        ++function_reads[(address - DWT_COMP0) / 16U];
    switch (address) {
    case DHCSR: reg = &dhcsr; break;
    case DFSR: reg = &dfsr; break;
    case CPUID: fixed = cpuid; break;
    case FP_CTRL: break;
    case DEMCR: reg = &demcr; break;
    case DWT_CTRL: fixed = slots << 28U; break;
    case DWT_COMP0: reg = &lower; break;
    case DWT_COMP0 + 4U: assert(!v8); break;
    case DWT_COMP0 + 8U: if (pair) { reg = &lower_function; break; } fixed = v8 ? 2U << 27U : 5U; break;
    case DWT_COMP0 + 16U: reg = &comp; break;
    case DWT_COMP0 + 20U: assert(!v8); reg = &mask; break;
    case DWT_COMP0 + 24U: reg = &function; break;
    default:
        assert(address >= DWT_COMP0 + 32U && address < DWT_COMP0 + 16U * slots);
        assert((address & 15U) == 0U || (address & 15U) == 8U);
        reg = &extra[(address - DWT_COMP0) / 16U - 2U][(address & 8U) != 0U];
        break;
    }
    if (write_data) {
        assert(reg != &fixed);
        if (address == fail_write) {
            fail_write = fail_restore;
            fail_restore = 0U;
            return PROBER_STATUS_IO_FAULT;
        }
        *reg = probex_load_le32(write_data);
        if (address == DHCSR) {
            dhcsr = C_DEBUGEN | ((*reg & C_HALT) ? S_HALT : 0U);
            dfsr = (dhcsr & S_HALT) ? 1U : 0U;
        }
    } else {
        const uint32_t ro = reg == &lower_function ? 10U << 27U :
            reg == &function && v8 ? ((pair ? 26U : 10U) << 27U) | (1U << 24U) : 0U;
        const uint32_t extra_id = address >= DWT_COMP0 + 32U && address < DWT_COMP0 + 16U * slots &&
                                  (address & 15U) == 8U ? 30U << 27U : 0U;
        probex_store_le32(read_data, *reg | ro | extra_id);
    }
    return PROBER_STATUS_OK;
}

probex_status_t arm_dap_apv2_word(const arm_dap_apv2_window_t *window, uint32_t address,
                                   uint32_t *value, bool write)
{
    (void)window;
    now += 4U * 46U * (probex_pal_cycles_hz() / 1000000U);
    uint8_t data[4];
    if (write)
        probex_store_le32(data, *value);
    probex_status_t status = arm_dap_memory(1000000U, 0, address, 1, write ? data : NULL, write ? NULL : data, true);
    if (!write && status == PROBER_STATUS_OK)
        *value = probex_load_le32(data);
    return status;
}

static void exercise(uint32_t id, bool modern)
{
    cpuid = id;
    v8 = modern;
    memset(s_cores, 0, sizeof(s_cores));
    arm_native_access_t access = {.deadline = 100U};
    assert(select_core(&access) == PROBER_STATUS_OK);
    access.core->dhcsr = S_HALT;
    uint32_t detail;
    demcr = TRCENA;
    assert(inventory(&access, &detail) == PROBER_STATUS_OK && detail == (2U << 16U));
    comp = 123U;
    mask = 3U;
    function = v8 ? 0x810U : 0U;
    for (unsigned kind = 2U; kind <= 4U; ++kind) {
        for (unsigned n = 0U; n <= 2U; ++n) {
            assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0x2000U, kind, 1U << n, &detail)
                   == PROBER_STATUS_OK);
            assert(detail == (256U | kind) && comp == 0x2000U);
            assert(mask == (v8 ? 3U : n));
            assert(function == (v8 ? (n << 10U) | (0x18U - kind) : kind + 3U));
            assert(handle_point(&access, ARM_NATIVE_REMOVE, 2U, 1U, 0U, 0U, &detail) == PROBER_STATUS_OK);
            assert(comp == 123U && mask == 3U && function == (v8 ? 0x810U : 0U));
        }
    }
    function = 5U;
    assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0U, 2U, 4U, &detail)
           == PROBER_STATUS_RESOURCE_CONFLICT);
    assert(function == 5U && comp == 123U);
    if (v8) {
        function = 0U;
        demcr = 1U;
        assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0U, 2U, 8U, &detail) == PROBER_STATUS_RESOURCE_CONFLICT);
        assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0U, 2U, 4U, &detail) == PROBER_STATUS_OK);
        assert(demcr == (TRCENA | 1U));
        assert(handle_point(&access, ARM_NATIVE_REMOVE, 2U, 1U, 0U, 0U, &detail) == PROBER_STATUS_OK);
        assert(demcr == 1U && function == 0U && comp == 123U);
        pair = true;
        lower = 42U;
        fail_write = DWT_COMP0 + 16U;
        assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0x1000U, 3U, 32U, &detail) == PROBER_STATUS_IO_FAULT);
        assert(lower == 42U && lower_function == 0U && comp == 123U && function == 0U && demcr == 1U);
        assert(handle_point(&access, ARM_NATIVE_INSTALL, 1U, 0x1000U, 3U, 32U, &detail) == PROBER_STATUS_OK);
        assert(lower == 0x1000U && lower_function == 0x15U && function == 7U && comp == 0x101fU);
        ++comp;
        assert(handle_point(&access, ARM_NATIVE_REMOVE, 2U, 1U, 0U, 0U, &detail) == PROBER_STATUS_RESOURCE_CONFLICT);
        assert(lower_function == 0x15U && function == 7U);
        --comp;
        assert(handle_point(&access, ARM_NATIVE_REMOVE, 3U, 1U, 0U, 0U, &detail) == PROBER_STATUS_OK);
        assert(lower == 42U && lower_function == 0U && comp == 123U && function == 0U && demcr == 1U);
        pair = false;
    }
}

static void check_links_and_recovery(void)
{
    arm_native_access_t access = {.deadline = 100U};
    cpuid = 0x410fd210U;
    v8 = pair = true;
    demcr = TRCENA;
    tunnel_arm_native_forget();
    assert(select_core(&access) == PROBER_STATUS_OK);
    access.core->dhcsr = S_HALT;
    uint32_t detail = 0U;
    const unsigned links[] = {3U, 7U, 11U};
    for (unsigned i = 0; i < 3U; ++i) {
        function = links[i];
        memset(function_reads, 0, sizeof(function_reads));
        assert(handle_point(&access, ARM_NATIVE_INSTALL, 1, 0x1000, 4, 4, &detail)
               == PROBER_STATUS_RESOURCE_CONFLICT);
        assert(lower == 42U && lower_function == 0U && function == links[i]);
        assert(function_reads[0] == 1U && function_reads[1] == 1U);
    }
    assert(detail == (2U << 16U)); /* Only Linked Data Value has a defined MATCHED bit. */
    slots = 3U;
    function = 0U;
    extra[0][1] = 7U;
    assert(handle_point(&access, ARM_NATIVE_INSTALL, 1, 0x1000, 4, 32, &detail)
           == PROBER_STATUS_RESOURCE_CONFLICT);
    assert(lower == 42U && function == 0U && extra[0][1] == 7U);
    extra[0][1] = 0U;
    slots = 2U;
    demcr = 1U;
    access.core->dhcsr = C_DEBUGEN;
    fail_write = DWT_COMP0 + 16U;
    assert(handle_point(&access, ARM_NATIVE_INSTALL, 1, 0x1000, 4, 32, &detail) == PROBER_STATUS_IO_FAULT);
    assert(dhcsr == C_DEBUGEN && access.core->dhcsr == C_DEBUGEN && demcr == 1U);
    fail_write = DWT_COMP0 + 16U;
    fail_restore = DWT_COMP0;
    assert(handle_point(&access, ARM_NATIVE_INSTALL, 2, 0x1000, 4, 32, &detail) == PROBER_STATUS_IO_FAULT);
    assert(access.cleanup == PROBER_STATUS_IO_FAULT && access.core->point_dirty);
    assert((dhcsr & S_HALT) && (demcr & TRCENA));
    access.cleanup = PROBER_STATUS_OK;
    assert(handle_point(&access, ARM_NATIVE_REMOVE, 3, 2, 0, 0, &detail) == PROBER_STATUS_OK);
    assert(!access.core->point_dirty && lower == 42U && demcr == 1U);
}

static void check_apv2_routes(void)
{
    arm_native_access_t access;
    uint32_t detail = 0U;
    now = UINT32_MAX - 10U;
    slots = 15U;
    demcr = 1U;
    tunnel_arm_native_forget();
    for (unsigned i = 1; i <= 4; ++i) {
        const uint8_t action = i <= 2 ? ARM_NATIVE_INSTALL : ARM_NATIVE_REMOVE;
        access = (arm_native_access_t){.route = ARM_CORE_APV2_TAG, .deadline = now + 2000000U};
        assert(select_core(&access) == PROBER_STATUS_OK);
        access.core->dhcsr = S_HALT;
        assert(handle_point(&access, action, i, i <= 2 ? i * 0x1000U : i - 2U, 4, 32, &detail)
               == PROBER_STATUS_OK);
        assert(in_budget(&access));
        assert(demcr == (i == 4 ? 1U : TRCENA | 1U));
        if (i == 1) {
            arm_native_access_t other = {.deadline = access.deadline};
            assert(select_core(&other) == PROBER_STATUS_OK && other.core != access.core);
            assert(handle_point(&other, ARM_NATIVE_REMOVE, 7, 1, 0, 0, &detail) == PROBER_STATUS_UNAVAILABLE);
            other.route = ARM_CORE_APV2_TAG | UINT64_C(0x100000000);
            assert(select_core(&other) == PROBER_STATUS_OK && other.core != access.core);
            assert(handle_point(&other, ARM_NATIVE_REMOVE, 8, 1, 0, 0, &detail) == PROBER_STATUS_UNAVAILABLE);
        }
        if (i == 2)
            assert(extra[0][0] == 0x2000U && extra[1][0] == 0x201fU);
    }
    assert(lower == 42U && lower_function == 0U && function == 0U);
}

int main(void)
{
    exercise(0x410cc200U, false);
    exercise(0x410fc240U, false);
    exercise(0x410fd210U, true);
    exercise(0x630f1320U, true);
    check_links_and_recovery();
    check_apv2_routes();
    return 0;
}
