// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>
#include "riscv_debug_internal.h"
#include "tunnel_reset.c"

riscv_debug_context_t g_rd_debug;
bool g_rd_context_restore_failed;
static uint32_t control;
static bool fallback, fail_cleanup;
static unsigned scans, width;

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){ .configured = true, .generation = 1U };
}

bool debug_transport_drive_allowed(uint32_t generation) { return generation == 1U; }
bool tunnel_riscv_debug_any_stream_active(void) { return false; }
uint32_t probex_pal_cycles_hz(void) { return 1000000U; }
bool debug_transport_tap_reset(void) { return true; }
void debug_transport_release(void) {}
void riscv_dtm_invalidate(void) {}
void riscv_debug_invalidate(void) {}
void rd_invalidate_context(void) {}
probex_status_t rd_refresh_dm_info(void) { return PROBER_STATUS_OK; }
probex_status_t rd_wait_abstract_idle(uint32_t *cs) { assert(!cs); return PROBER_STATUS_OK; }
void rd_fill_hart_status(uint32_t status, riscv_hart_status_t *hart) { (void)status; (void)hart; }

probex_status_t rd_validate_selected_hart(uint32_t status, bool halted)
{
    assert((status & DMSTATUS_AUTHENTICATED) && !halted);
    return PROBER_STATUS_OK;
}

probex_status_t rd_dmi_read(uint32_t address, uint32_t *value)
{
    *value = address == DMI_DM_DMCONTROL ? control : DMSTATUS_AUTHENTICATED;
    return PROBER_STATUS_OK;
}

probex_status_t rd_dmi_write(uint32_t address, uint32_t value)
{
    assert(address == DMI_DM_DMCONTROL);
    if (fail_cleanup && !value)
        return PROBER_STATUS_IO_FAULT;
    control = fallback ? value & ~DMCONTROL_HARTRESET : value;
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_read_memory(uint64_t addr, uint8_t size, uint8_t *data, size_t len)
{
    assert(addr == 0U && size == 4U && len == 4U);
    memset(data, 0, len);
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_write_memory(uint64_t addr, uint8_t size, const uint8_t *data, size_t len)
{
    assert(addr == 0U && size == 4U && len == 4U && data[0] == 1U);
    return PROBER_STATUS_OK;
}

bool jtag_tap_scan_ir(const uint8_t *in, uint8_t *out, size_t bits)
{
    assert(!out && bits == width);
    assert(in[0] == (scans % 2U ? 0x52U : 0x31U));
    if (bits > 8U)
        assert(in[1] == 0U);
    ++scans;
    return true;
}

bool jtag_tap_scan_dr(const uint8_t *in, uint8_t *out, size_t bits)
{
    assert(bits == 32U);
    if (out)
        memset(out, 0, 4U);
    else
        assert(probex_load_le32(in) == 0x1234U);
    return true;
}

static probex_status_t start(uint8_t *body, uint16_t length)
{
    tunnel_reply_t reply;
    tunnel_frame_t request = { .body = body, .body_length = length };
    probex_store_le32(body + 1, s_token + 1U);
    return tunnel_reset_handle(&request, &reply);
}

int main(void)
{
    g_rd_debug.info.transport_generation = 1U;
    uint8_t body[29] = { [5] = 4, [13] = 2, [15] = 20, [17] = 0x31, 0x52, 8, 32, 0x34, 0x12, 0, 0, 1 };
    body[5] = 1;
    body[6] = 1;
    assert(start(body, 17) == PROBER_STATUS_INVALID_ARGUMENT);
    body[6] = 0;
    body[5] = 4;
    for (unsigned i = 23; i <= 24; ++i) {
        body[i] = 1;
        assert(start(body, sizeof(body)) == PROBER_STATUS_INVALID_ARGUMENT);
        body[i] = 0;
    }
    assert(!tunnel_reset_owned() && s_token == 0U && scans == 0U);
    for (width = 8; width <= 16; ++width) {
        body[19] = width;
        scans = 0;
        assert(start(body, sizeof(body)) == PROBER_STATUS_OK);
        tunnel_reset_poll();
        assert(scans == 4U && s_reset.phase == RESET_PHASE_HOLD);
        s_reset.cancel_requested = 1U;
        tunnel_reset_poll();
        assert(scans == 8U && s_reset.status == PROBER_STATUS_CANCELLED && !tunnel_reset_owned());
    }
    // Hart reset may fall back to NDM. Both writes must honor the request.
    for (unsigned mode = 0; mode < 3; ++mode) {
        fallback = mode == 2;
        body[5] = mode == 0 ? 0 : 2;
        for (unsigned halt = 0; halt <= 1; ++halt) {
            body[6] = halt;
            assert(start(body, 17) == PROBER_STATUS_OK);
            tunnel_reset_poll();
            const uint32_t bit = mode == 1 ? DMCONTROL_HARTRESET : DMCONTROL_NDMRESET;
            assert(control == (bit | (halt ? DMCONTROL_HALTREQ : 0U)));
            assert(s_ndm.method == mode);
            tunnel_reset_poll();
            assert(control == (halt ? DMCONTROL_HALTREQ : 0U));
            // A late poll forces cleanup even when the target never reports reset.
            s_reset.started_us -= s_reset.timeout_us;
            fail_cleanup = halt;
            tunnel_reset_poll();
            assert(s_reset.status == PROBER_STATUS_TIMEOUT);
            if (halt) {
                assert(s_reset.phase == RESET_PHASE_RECOVERY);
                fail_cleanup = false;
                assert(reset_transaction_retry_cleanup(&s_reset));
                tunnel_reset_poll();
            }
            assert(control == 0U && !tunnel_reset_owned());
        }
    }
    return 0;
}
