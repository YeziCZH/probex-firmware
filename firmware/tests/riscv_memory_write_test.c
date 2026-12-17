/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>

#include "riscv_debug_internal.h"
#include "tunnel_riscv_internal.h"

_Static_assert((TUNNEL_RISCV_CAPS_DIRECT_DM & TUNNEL_RISCV_CAP_PROGBUF_MEMORY) != 0U &&
               (TUNNEL_RISCV_CAPS_DIRECT_DM_WORD1 & (1UL << 13)) != 0U,
               "WCH direct DM must advertise ProgBuf memory and 32-bit access (bit 45)");

#define PATTERN 0x44332211U
#define BASE 0x2000U

tunnel_workspace_t g_tunnel_workspace;
riscv_debug_context_t g_rd_debug;
bool g_rd_rtt_metadata_configuration, g_rd_rtt_metadata_ready;
bool g_rd_rtt_chain_active, g_rd_rtt_chain_status_valid, g_rd_rtt_chain_needs_cleanup;
uint32_t g_trv_bound_generation = 1U;

static tunnel_reply_t reply;
static debug_transport_type_t transport = DEBUG_TRANSPORT_JTAG_GPIO;
static unsigned written, attempts, setups, addresses, usb_polls, cdc_polls, kicks, bursts;
static unsigned busy_reads, scalar_sba_calls;
static unsigned fail_at, reset_at, fail_read_at, bad_sbcs_at;
static uint32_t sbcs, cursor, fault, base, bad_sbcs;
static bool autoincrement, dtm_valid, lose_cleanup, reject_fast_setup, fail_address_ack;

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){.type = transport, .configured = true, .generation = 1U};
}

static bool emergency;
bool debug_transport_drive_allowed(uint32_t generation)
{
    return !emergency && generation == 1U;
}

uint32_t probex_pal_cycles_hz(void)
{
    return 600000000U;
}

bool probex_usb_protocol_reset_pending(void)
{
    return written >= reset_at;
}

void probex_usb_poll_during_transfer(void)
{
    ++usb_polls;
}

void cdc_uart_bridge_poll(void (*poll)(bool))
{
    assert(poll == NULL);
    ++cdc_polls;
}

void probex_watchdog_progress(void)
{
    ++kicks;
}

probex_status_t trv_reply_status(tunnel_reply_t *out, uint8_t opcode, probex_status_t status)
{
    out->opcode = opcode;
    out->status = status;
    out->body_length = 0U;
    return status;
}

probex_status_t rd_refresh_dm_info(void)
{
    return PROBER_STATUS_OK;
}

bool riscv_dtm_context_matches(uint32_t generation)
{
    return dtm_valid && generation == g_rd_debug.info.transport_generation;
}

void rd_set_last_memory_path(bool write, riscv_debug_memory_path_t path)
{
    assert(write && (path == RISCV_DEBUG_MEMORY_PATH_SBA_BASIC || path == RISCV_DEBUG_MEMORY_PATH_FALLBACK));
}

void rd_invalidate_context(void)
{
    memset(&g_rd_debug, 0, sizeof(g_rd_debug));
}

probex_status_t rd_quiesce_sba(uint32_t config, uint32_t *value)
{
    *value = sbcs = config;
    return PROBER_STATUS_OK;
}

/* Model DMI acceptance separately from bus completion. Once a fault sticks,
 * further data writes are ignored until the debugger clears SBCS. */
probex_status_t rd_dmi_read(uint32_t reg, uint32_t *value)
{
    assert(dtm_valid && reg == DMI_DM_SBCS);
    if (written == fail_read_at) {
        fail_read_at = UINT32_MAX;
        return PROBER_STATUS_IO_FAULT;
    }
    if (written == bad_sbcs_at) {
        *value = bad_sbcs;
        return PROBER_STATUS_OK;
    }
    *value = sbcs | (SBCS_SBVERSION_1 << 29) | (32U << 5) | SBCS_SBACCESS32;
    if (busy_reads != 0U) {
        --busy_reads;
        *value |= SBCS_SBBUSY;
    }
    return PROBER_STATUS_OK;
}

probex_status_t rd_dmi_write(uint32_t reg, uint32_t value)
{
    assert(dtm_valid);
    if (reg == DMI_DM_SBCS) {
        const uint32_t errors = SBCS_SBBUSYERROR | SBCS_SBERROR_MASK;
        if (lose_cleanup && written != 0U) {
            /* Same transport generation, but the failed scan lost DTM discovery. */
            dtm_valid = false;
            return PROBER_STATUS_IO_FAULT;
        }
        ++setups;
        sbcs = (value & ~errors) | (sbcs & errors & ~value);
        if (!autoincrement) {
            sbcs &= ~SBCS_SBAUTOINCREMENT;
        }
    } else if (reg == DMI_DM_SBADDRESS0) {
        ++addresses;
        cursor = value;
        if (fail_address_ack) {
            fail_address_ack = false;
            return PROBER_STATUS_IO_FAULT;
        }
    } else {
        assert(reg == DMI_DM_SBDATA0 && value == PATTERN);
        ++attempts;
        if ((sbcs & SBCS_SBERROR_MASK) == 0U) {
            assert(cursor == base + 4U * written);
            if (written == fail_at && fault == 0U) {
                busy_reads = RISCV_SBA_POLL_LIMIT;
            } else if (written == fail_at) {
                sbcs |= fault << 12;
            } else {
                ++written;
                if ((sbcs & SBCS_SBAUTOINCREMENT) != 0U) {
                    cursor += 4U;
                }
            }
        }
    }
    return PROBER_STATUS_OK;
}

probex_status_t riscv_dtm_sba_control(uint32_t reg, bool write, uint32_t value, uint32_t *read)
{
    if (write) {
        if (reject_fast_setup && reg == DMI_DM_SBCS && (value & SBCS_SBAUTOINCREMENT) != 0U) {
            return PROBER_STATUS_IO_FAULT;
        }
        const probex_status_t status = rd_dmi_write(reg, value);
        if (status != PROBER_STATUS_OK) {
            return status;
        }
    }
    return read != NULL ? rd_dmi_read(reg, read) : PROBER_STATUS_OK;
}

probex_status_t riscv_dtm_dmi_stream_write32_progress(uint32_t reg, const uint8_t *data, size_t count,
                                                      size_t *accepted, uint32_t *tail)
{
    assert((sbcs & SBCS_SBAUTOINCREMENT) != 0U);
    ++bursts;
    for (size_t i = 0U; i < count; ++i) {
        rd_dmi_write(reg, probex_load_le32(data + 4U * i));
    }
    *accepted = count;
    *tail = sbcs;
    return PROBER_STATUS_OK;
}

/* Ordinary targets verify the neutral SBCS through a write/read pipeline. */
probex_status_t riscv_dtm_dmi_pipeline_begin(riscv_dtm_dmi_pipeline_t *pipeline)
{
    (void)pipeline;
    return PROBER_STATUS_OK;
}

probex_status_t riscv_dtm_dmi_pipeline_write(riscv_dtm_dmi_pipeline_t *pipeline, uint32_t reg, uint32_t value,
                                             riscv_dtm_dmi_result_t *result)
{
    (void)pipeline;
    (void)result;
    return rd_dmi_write(reg, value);
}

probex_status_t riscv_dtm_dmi_pipeline_read(riscv_dtm_dmi_pipeline_t *pipeline, uint32_t reg,
                                            riscv_dtm_dmi_result_t *result)
{
    (void)pipeline;
    (void)result;
    assert(reg == DMI_DM_SBCS);
    return PROBER_STATUS_OK;
}

probex_status_t riscv_dtm_dmi_pipeline_finish(riscv_dtm_dmi_pipeline_t *pipeline, riscv_dtm_dmi_result_t *result)
{
    (void)pipeline;
    *result = (riscv_dtm_dmi_result_t){
        .valid = true, .operation = RISCV_DTM_DMI_OPERATION_READ, .address = DMI_DM_SBCS,
    };
    return rd_dmi_read(DMI_DM_SBCS, &result->data);
}

void riscv_dtm_dmi_pipeline_abort(riscv_dtm_dmi_pipeline_t *pipeline)
{
    (void)pipeline;
    assert(!dtm_valid);
}

void probex_board_jtag_stage_sba_write(const uint8_t *data, size_t length)
{
    assert(data != NULL && length != 0U);
}

void probex_board_jtag_release_sba_write(void)
{
}

probex_status_t riscv_debug_write_memory(uint64_t address, uint8_t width, const uint8_t *data, size_t length)
{
    assert(address == base + 4U * written && width == 4U && length == width);
    assert(probex_load_le32(data) == PATTERN);
    if (transport == DEBUG_TRANSPORT_JTAG_GPIO && (g_rd_debug.info.capabilities & RISCV_DEBUG_CAP_MEMORY_SBA) != 0U) {
        return rd_sba_write_memory(address, width, data, length);
    }
    ++attempts;
    ++written;
    return PROBER_STATUS_OK;
}

probex_status_t riscv_debug_write_memory_sba(uint64_t address, uint8_t width, const uint8_t *data, size_t length)
{
    ++scalar_sba_calls;
    if ((g_rd_debug.info.capabilities & RISCV_DEBUG_CAP_MEMORY_SBA) == 0U) {
        return PROBER_STATUS_UNAVAILABLE;
    }
    return riscv_debug_write_memory(address, width, data, length);
}

static void reset_target(void)
{
    written = attempts = setups = addresses = usb_polls = cdc_polls = kicks = bursts = 0U;
    busy_reads = scalar_sba_calls = 0U;
    fail_at = reset_at = fail_read_at = bad_sbcs_at = UINT32_MAX;
    base = BASE;
    autoincrement = dtm_valid = true;
    lose_cleanup = reject_fast_setup = fail_address_ack = false;
    sbcs = 2U << SBCS_SBACCESS_SHIFT;
    g_rd_debug.info.initialized = true;
    g_rd_debug.info.selected_hart = 1U;
    g_rd_debug.info.last_sberror = 0U;
    g_rd_debug.info.transport_generation = 1U;
    g_rd_debug.info.capabilities = RISCV_DEBUG_CAP_MEMORY_SBA;
    g_rd_debug.info.sbasize = 32U;
    g_rd_debug.info.sbaccess_mask = SBCS_SBACCESS32;
}

static void fill_at(uint32_t address, uint8_t flags, uint32_t count, probex_status_t expected, unsigned completed)
{
    uint8_t body[RISCV_DEBUG_FILL_HEADER_SIZE + 4U] = {flags, 4U};
    base = address;
    probex_store_le32(body + 3U, count);
    probex_store_le64(body + 7U, address);
    probex_store_le32(body + RISCV_DEBUG_FILL_HEADER_SIZE, PATTERN);
    const tunnel_frame_t request = {.body = body, .body_length = sizeof(body)};
    assert(trv_handle_fill_memory(&request, &reply) == expected);
    assert(reply.status == expected && reply.body_length == 4U);
    assert(probex_load_le32(reply.body) == completed);
    assert(usb_polls == kicks && cdc_polls == kicks);
    if (g_rd_debug.info.initialized) {
        assert((sbcs & (SBCS_SBERROR_MASK | SBCS_SBBUSYERROR | SBCS_AUTONOMOUS_MASK)) == 0U);
    }
}

static void fill(uint8_t flags, uint32_t count, probex_status_t expected, unsigned completed)
{
    fill_at(BASE, flags, count, expected, completed);
    assert(written == completed);
}

static void check_exact_after_fault(void)
{
    uint8_t data[4];
    riscv_debug_memory_result_t result;
    assert(g_rd_debug.info.last_sberror == fault);
    fail_at = UINT32_MAX;
    probex_store_le32(data, PATTERN);
    const uint32_t address = base + 4U * written;
    assert(riscv_debug_memory_exact_sba(address, 4U, NULL, data, sizeof(data), &result) == PROBER_STATUS_OK);
    assert(result.completed_items == 1U);
}

static void test_fill_transient_ack(void)
{
    /* A recovered DMI BUSY reports IO_FAULT with the same DTM still selected. */
    const uint8_t physical = RISCV_DEBUG_MEMORY_FLAG_PHYSICAL;
    fault = 0U;
    reset_target();
    fail_read_at = 0U;
    fill(physical, 32U, PROBER_STATUS_IO_FAULT, 0U);
    assert(g_rd_debug.info.selected_hart == 1U && setups == 0U);
    check_exact_after_fault();

    reset_target();
    fail_address_ack = true;
    fill(physical, 32U, PROBER_STATUS_IO_FAULT, 0U);
    assert(g_rd_debug.info.selected_hart == 1U && attempts == 0U);
    check_exact_after_fault();

    reset_target();
    fail_read_at = 3U;
    fill_at(BASE, physical, 32U, PROBER_STATUS_IO_FAULT, 2U);
    assert(g_rd_debug.info.selected_hart == 1U && written == 3U && attempts == 3U);
    check_exact_after_fault();

    reset_target();
    fail_read_at = bad_sbcs_at = 3U;
    bad_sbcs = (SBCS_SBVERSION_1 << 29) | (32U << 5) | SBCS_SBBUSY;
    fill_at(BASE, physical, 32U, PROBER_STATUS_IO_FAULT, 2U);
    assert(!g_rd_debug.info.initialized && setups == 1U && attempts == 3U);
}

static void test_fill_invalid_completion(void)
{
    const uint32_t caps = (SBCS_SBVERSION_1 << 29) | (32U << 5) | SBCS_SBACCESS32;
    const uint32_t mode = SBCS_SBAUTOINCREMENT | (2U << SBCS_SBACCESS_SHIFT);
    const uint32_t invalid[] = {
        0U,                                     /* inactive DM */
        caps | (2U << SBCS_SBACCESS_SHIFT),     /* lost increment */
        caps | SBCS_SBAUTOINCREMENT,            /* wrong width */
        (caps & ~SBCS_SBVERSION_MASK) | mode,   /* wrong version */
        (caps & ~SBCS_SBASIZE_MASK) | mode,     /* lost address width */
    };
    for (size_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        reset_target();
        bad_sbcs_at = 3U;
        bad_sbcs = invalid[i];
        fill_at(BASE, 0U, 32U, PROBER_STATUS_IO_FAULT, 2U);
        assert(!g_rd_debug.info.initialized && attempts == 3U && written == 3U);
    }
}

static void test_fill_address_limit(void)
{
    const uint8_t physical = RISCV_DEBUG_MEMORY_FLAG_PHYSICAL;
    reset_target();
    fill_at(0xffffff80U, physical, 32U, PROBER_STATUS_OK, 32U);
    assert(written == 32U && attempts == 32U);
    reset_target();
    fill_at(0xffffff84U, physical, 32U, PROBER_STATUS_UNAVAILABLE, 0U);
    assert(attempts == 0U && scalar_sba_calls == 0U);
    reset_target();
    fill_at(0xffffff04U, physical, 65U, PROBER_STATUS_UNAVAILABLE, 32U);
    assert(written == 32U && attempts == 32U && scalar_sba_calls == 0U);

    /* AUTO can still use scalar SBA for the first address of a rejected batch. */
    reset_target();
    fault = 7U;
    fail_at = 0U;
    fill_at(0xffffff84U, 0U, 32U, PROBER_STATUS_IO_FAULT, 0U);
    assert(written == 0U && attempts == 1U);
    check_exact_after_fault();
}

static void test_fill_recovery(void)
{
    const uint8_t physical = RISCV_DEBUG_MEMORY_FLAG_PHYSICAL;
    reset_target();
    lose_cleanup = true;
    fill(physical, 64U, PROBER_STATUS_IO_FAULT, 32U);
    assert(!dtm_valid && !g_rd_debug.info.initialized && attempts == 32U && kicks == 0U);

    reset_target();
    reject_fast_setup = true;
    fill(physical, 32U, PROBER_STATUS_OK, 32U);
    assert(addresses == 1U && attempts == 32U);

    reset_target();
    busy_reads = RISCV_SBA_POLL_LIMIT + 1U;
    sbcs |= SBCS_SBREADONDATA;
    fill(physical, 32U, PROBER_STATUS_TIMEOUT, 0U);
    assert(!g_rd_debug.info.initialized && busy_reads == 1U && setups == 0U && attempts == 0U);

    reset_target();
    fault = 0U;
    fail_at = 3U;
    fill(physical, 32U, PROBER_STATUS_TIMEOUT, 3U);
    assert(!g_rd_debug.info.initialized && busy_reads == 0U && setups == 1U && attempts == 4U);

    /* SBERROR=1 also maps to TIMEOUT, but SBCS already showed an idle bus. */
    reset_target();
    fault = 1U;
    fail_at = 3U;
    fill(physical, 32U, PROBER_STATUS_TIMEOUT, 3U);
    check_exact_after_fault();
}

static void test_fill(void)
{
    const uint8_t physical = RISCV_DEBUG_MEMORY_FLAG_PHYSICAL;
    const uint8_t faults[] = {2U, 4U, 7U};
    for (size_t f = 0U; f < sizeof(faults); ++f) {
        fault = faults[f];
        for (unsigned i = 0U; i < 64U; ++i) {
            reset_target();
            fail_at = i;
            fill(physical, 64U, fault == 2U ? PROBER_STATUS_INVALID_ARGUMENT : PROBER_STATUS_IO_FAULT, i);
            assert(attempts == i + 1U && bursts == 0U);
            check_exact_after_fault();
        }
    }
    fault = 4U;
    for (unsigned i = 0U; i <= 32U; i += 32U) {
        reset_target();
        fail_at = i;
        fill(0U, i + 1U, PROBER_STATUS_IO_FAULT, i);
        assert(attempts == i + 1U);
        check_exact_after_fault();
    }
    reset_target();
    autoincrement = false;
    assert(rd_configure_sba(4U, false, true, false) == PROBER_STATUS_UNAVAILABLE);
    reset_target();
    autoincrement = false;
    fill(physical, 32U, PROBER_STATUS_OK, 32U);
    assert(setups == 1U && attempts == 32U && addresses == 32U);
    reset_target();
    autoincrement = false;
    fail_at = 37U;
    fill(physical, 64U, PROBER_STATUS_IO_FAULT, 37U);
    assert(attempts == 38U && addresses == 38U);
    check_exact_after_fault();

    reset_target();
    fill(physical, 65536U, PROBER_STATUS_OK, 65536U);
    assert(addresses == 2048U && kicks == 2047U);
    reset_target();
    fill(physical, 33U, PROBER_STATUS_OK, 33U);
    assert(addresses == 2U && kicks == 1U);
    reset_target();
    fill(physical, 2U, PROBER_STATUS_OK, 2U);
    assert(addresses == 2U && setups == 1U);
    reset_target();
    fill(physical, 3U, PROBER_STATUS_OK, 3U);
    assert(addresses == 1U && setups == 2U);
    reset_target();
    reset_at = 0U;
    fill(physical, 8U, PROBER_STATUS_CANCELLED, 0U);
    assert(setups == 0U);

    reset_target();
    g_rd_debug.info.capabilities = 0U;
    fill(physical, 1U, PROBER_STATUS_UNAVAILABLE, 0U);
    fill(physical, 64U, PROBER_STATUS_UNAVAILABLE, 0U);
    assert(scalar_sba_calls == 0U);
    fill(0U, 64U, PROBER_STATUS_OK, 64U);
    assert(setups == 0U && kicks == 1U);

    transport = DEBUG_TRANSPORT_WCH_SDI;
    reset_target();
    fill(physical, 65536U, PROBER_STATUS_OK, 65536U);
    assert(setups == 0U && kicks == 2047U);
    reset_target();
    reset_at = 37U;
    fill(physical, 64U, PROBER_STATUS_CANCELLED, 37U);
    assert(kicks == 1U);
    transport = DEBUG_TRANSPORT_JTAG_GPIO;
}

static void test_stream(void)
{
    reset_target();
    g_rd_debug.info.capabilities = 0U;
    g_rd_debug.info.sbasize = 0U;
    uint8_t body[RISCV_DEBUG_WRITE_STREAM_HEADER + 4U] = {4U, RISCV_DEBUG_WRITE_STREAM_START};
    probex_store_le64(body + 15U, 4U);
    probex_store_le64(body + 23U, BASE);
    probex_store_le32(body + RISCV_DEBUG_WRITE_STREAM_HEADER, PATTERN);
    tunnel_frame_t frame = {.flags = PROBER_FRAME_REQUEST, .tag = 1U, .body = body, .body_length = sizeof(body)};
    assert(trv_handle_memory_write_stream(&frame, &reply) == PROBER_STATUS_OK);
    frame.flags = PROBER_FRAME_STREAM;
    probex_store_le64(body + 23U, BASE + 4U);
    assert(trv_handle_memory_write_stream(&frame, &reply) == PROBER_STATUS_INVALID_STATE);
    assert(written == 1U && !g_trv_write_stream.active);
    frame.flags = PROBER_FRAME_REQUEST;
    assert(trv_handle_memory_write_stream(&frame, &reply) == PROBER_STATUS_OK);
    assert(written == 2U && setups == 0U);

    reset_target();
    /* Drain a rejected window and report a zero-byte prefix, even when
     * the first word in isolation is still addressable. */
    probex_store_le64(body + 15U, 8U);
    probex_store_le64(body + 23U, 0xfffffffcU);
    assert(trv_handle_memory_write_stream(&frame, &reply) == PROBER_STATUS_OK);
    assert(reply.deferred && attempts == 0U);
    frame.flags = PROBER_FRAME_STREAM;
    body[1] = 0U;
    probex_store_le16(body + 3U, 1U);
    probex_store_le64(body + 7U, 4U);
    assert(trv_handle_memory_write_stream(&frame, &reply) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(reply.body_length == 8U && probex_load_le64(reply.body) == 0U && attempts == 0U);

    uint8_t data[16] = {0};
    probex_store_le32(data, PATTERN);
    probex_store_le32(data + 4U, PATTERN);
    bool open = false;
    size_t done;
    for (uint8_t width = 1U; width <= 8U; width *= 2U) {
        const uint64_t last = (1ULL << 32) - width;
        assert(riscv_debug_write_memory_stream_chunk(last, width, data, width, &done, 3U * width, &open) ==
               PROBER_STATUS_INVALID_ARGUMENT);
        assert(!open && done == 0U && attempts == 0U);
        assert(riscv_debug_write_memory_stream_chunk(last - width, width, data, 2U * width, &done, 4U * width,
                                                     &open) == PROBER_STATUS_INVALID_ARGUMENT);
        assert(!open && done == 0U && attempts == 0U);
    }
    transport = DEBUG_TRANSPORT_CJTAG_GPIO;
    assert(riscv_debug_write_memory_stream_chunk(0xfffffff8U, 4U, data, 8U, &done, 16U, &open) ==
           PROBER_STATUS_INVALID_ARGUMENT);
    assert(!open && done == 0U && attempts == 0U);
    transport = DEBUG_TRANSPORT_JTAG_GPIO;
#ifdef PROBEX_JTAG_SBA_WRITE_CONTINUATION
    assert(riscv_debug_write_memory_stream_chunk(BASE, 4U, data, 8U, &done, 16U, &open) == PROBER_STATUS_OK);
    assert(open && done == 8U && written == 2U);
    assert(riscv_debug_write_memory_stream_chunk(BASE + 8U, 4U, data, 8U, &done, 8U, &open) == PROBER_STATUS_OK);
    assert(!open && done == 8U && written == 4U && bursts == 2U);

    reset_target();
    assert(riscv_debug_write_memory_stream_chunk(BASE, 4U, data, 8U, &done, 16U, &open) == PROBER_STATUS_OK);
    assert(open && (sbcs & SBCS_SBAUTOINCREMENT));
    assert(riscv_debug_close_sba_stream(2U) == PROBER_STATUS_CANCELLED);
    emergency = true;
    assert(riscv_debug_close_sba_stream(1U) == PROBER_STATUS_CANCELLED);
    emergency = false;
    reset_at = written;
    assert(riscv_debug_close_sba_stream(1U) == PROBER_STATUS_CANCELLED);
    reset_at = UINT32_MAX;
    assert(sbcs & SBCS_SBAUTOINCREMENT);
    g_trv_write_stream.sba_continuing = open;
    assert(tunnel_riscv_debug_pause_memory_write() == PROBER_STATUS_OK);
    assert(!g_trv_write_stream.sba_continuing && !(sbcs & SBCS_SBAUTOINCREMENT));
    assert(written == 2U);
    open = false;

    reset_target();
    fail_at = 1U;
    fault = 4U;
    assert(riscv_debug_write_memory_stream_chunk(BASE, 4U, data, 8U, &done, 16U, &open) == PROBER_STATUS_IO_FAULT);
    assert(!open && done == 0U && attempts == 2U && written == 1U);
#endif
}

int main(void)
{
    test_fill_transient_ack();
    test_fill_invalid_completion();
    test_fill_address_limit();
    test_fill_recovery();
    test_fill();
    test_stream();
    return 0;
}
