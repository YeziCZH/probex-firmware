// SPDX-License-Identifier: BSD-3-Clause
#include <stdlib.h>
#include <assert.h>
#include "riscv_debug_internal.h"

static uint32_t address, data, addresses[64], writes, reads;
static bool increment, unsupported, fail_close, fault;
static riscv_dtm_dmi_result_t pending;

debug_transport_status_t debug_transport_get_status(void) { return (debug_transport_status_t){.generation = 7}; }
bool probex_usb_protocol_reset_pending(void) { return false; }
uint32_t rd_sbaccess_support_bit(uint8_t w) { return w; }
bool rd_memory_range_fits_sba(uint64_t a, size_t n) { return a + n <= (1ULL << 32); }
void rd_store_le_value(uint8_t *d, uint8_t w, uint64_t v)
{
    assert(w == 4);
    probex_store_le32(d, v);
}
probex_status_t rd_note_pipeline_status(probex_status_t s) { return s; }
probex_status_t rd_map_sba_error(uint32_t s) { return s ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK; }
probex_status_t rd_wait_sba_ready(uint32_t *s)
{
    (void)s;
    abort();
}
uint32_t rd_sba_config_value(uint8_t w, bool a, bool i, bool d)
{
    (void)w;
    (void)a;
    (void)i;
    (void)d;
    abort();
}
probex_status_t rd_configure_sba(uint8_t w, bool a, bool i, bool d)
{
    assert(w == 4 && i == d && a != i);
    if (unsupported && i)
        return PROBER_STATUS_UNAVAILABLE;
    increment = i;
    return PROBER_STATUS_OK;
}
probex_status_t rd_disable_ready_sba(uint8_t w, uint32_t g)
{
    assert(w == 4 && g == 7 && increment);
    increment = false;
    return fail_close ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_OK;
}
probex_status_t rd_disable_sba_streaming(uint8_t w)
{
    assert(w == 4);
    increment = false;
    return PROBER_STATUS_OK;
}
probex_status_t riscv_dtm_dmi_read(uint32_t a, uint32_t *v, uint8_t *resp)
{
    assert(a == DMI_DM_SBDATA0 && !increment && !fail_close && !fault);
    *resp = 0;
    *v = data;
    return PROBER_STATUS_OK;
}
probex_status_t riscv_dtm_dmi_write(uint32_t a, uint32_t v, uint8_t *resp)
{
    *resp = 0;
    assert(a == DMI_DM_SBADDRESS1 && !v);
    return PROBER_STATUS_OK;
}
probex_status_t riscv_dtm_dmi_pipeline_sample_batch(riscv_dtm_dmi_pipeline_t *p, const debug_dmi_sample_region_t *r,
                                                    uint8_t n, uint16_t w, uint8_t size, uint8_t *b, uint32_t stride,
                                                    uint16_t count, uint32_t period, bool *late)
{
    (void)p;
    (void)r;
    (void)n;
    (void)w;
    (void)size;
    (void)b;
    (void)stride;
    (void)count;
    (void)period;
    (void)late;
    assert(!increment);
    return PROBER_STATUS_UNAVAILABLE;
}
probex_status_t rd_pipeline_begin(riscv_dtm_dmi_pipeline_t *p)
{
    p->active = true;
    pending = (riscv_dtm_dmi_result_t){0};
    return PROBER_STATUS_OK;
}
static void bus_read(void)
{
    assert(reads < 64);
    addresses[reads++] = address;
    data = address ^ reads;
    if (increment)
        address += 4;
}
probex_status_t rd_pipeline_write(riscv_dtm_dmi_pipeline_t *p, uint32_t a, uint32_t v, riscv_dtm_dmi_result_t *r)
{
    assert(p->active && a == DMI_DM_SBADDRESS0);
    ++writes;
    address = v;
    if (!increment)
        bus_read();
    *r = pending;
    pending = (riscv_dtm_dmi_result_t){.valid = true, .operation = RISCV_DTM_DMI_OPERATION_WRITE, .address = a};
    return PROBER_STATUS_OK;
}
probex_status_t rd_pipeline_read(riscv_dtm_dmi_pipeline_t *p, uint32_t a, riscv_dtm_dmi_result_t *r)
{
    assert(p->active && (a == DMI_DM_SBDATA0 || a == DMI_DM_SBCS));
    if (r)
        *r = pending;
    pending = (riscv_dtm_dmi_result_t){.valid = true,
                                       .operation = RISCV_DTM_DMI_OPERATION_READ,
                                       .address = a,
                                       .data = a == DMI_DM_SBDATA0 ? data : (fault ? 1U : 0U)};
    if (increment && a == DMI_DM_SBDATA0)
        bus_read();
    return PROBER_STATUS_OK;
}
probex_status_t rd_pipeline_finish(riscv_dtm_dmi_pipeline_t *p, riscv_dtm_dmi_result_t *r)
{
    *r = pending;
    p->active = false;
    return PROBER_STATUS_OK;
}
void riscv_dtm_dmi_pipeline_abort(riscv_dtm_dmi_pipeline_t *p) { p->active = false; }

void probex_watchdog_progress(void) {}
static bool stop(void) { return true; }
static void check(const riscv_debug_sample_region_t *regions, unsigned n, unsigned runs, bool paced)
{
    uint8_t buf[3 * 72];
    uint16_t count = 3;
    reads = writes = 0;
    data = 0xdeadbeef;
    probex_status_t s = riscv_debug_sample_regions_sba(regions, n, 4, buf, 72, &count, paced, NULL, NULL, stop, false);
    assert(!increment && count == (paced ? 1 : 3));
    assert(writes == runs * count);
    if (fault || fail_close) {
        assert(s == PROBER_STATUS_IO_FAULT);
        return;
    }
    assert(s == PROBER_STATUS_OK);
    unsigned k = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned pos = i * 72 + 8;
        for (unsigned j = 0; j < n; j++)
            for (unsigned b = 0; b < regions[j].length; b += 4) {
                assert(addresses[k] == regions[j].address + b);
                assert(probex_load_le32(buf + pos) == (addresses[k] ^ (k + 1)));
                ++k;
                pos += 4;
            }
    }
    assert(k == reads);
}

#define R(a, n) {.address = (a), .length = 4 * (n), .access_size = 4}
int main(void)
{
    g_rd_debug.info.capabilities = RISCV_DEBUG_CAP_MEMORY_SBA;
    g_rd_debug.info.sbaccess_mask = 4;
    g_rd_debug.info.sbasize = 64;
    riscv_debug_sample_region_t mix[] = {R(128, 4), R(256, 1)};
    check(mix, 2, 2, false);
    check(mix, 2, 2, true);
    check((riscv_debug_sample_region_t[]){R(128, 2), R(136, 2), R(256, 1)}, 3, 2, false);
    check((riscv_debug_sample_region_t[]){R(256, 1), R(128, 4), R(128, 1)}, 3, 3, false);
    check((riscv_debug_sample_region_t[]){R(128, 1), R(256, 1)}, 2, 2, false);
    check((riscv_debug_sample_region_t[]){R(0xfffffff8, 2)}, 1, 2, false);
    for (unsigned i = 2; i <= 16; i++)
        check((riscv_debug_sample_region_t[]){R(128, i)}, 1, 1, false);
    unsupported = true;
    check(mix, 2, 5, false);
    unsupported = false;
    fault = true;
    check(mix, 2, 2, false);
    fault = false;
    fail_close = true;
    check(mix, 2, 2, false);
}
