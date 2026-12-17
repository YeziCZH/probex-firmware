/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "riscv_dtm_internal.h"
#include "wch_rvswd.h"

uint32_t g_dtm_activity_epoch;
static uint8_t buf[9 * 8];
static unsigned pairs, checks, polls, fail_at;
static bool enabled;
static uint32_t first_status, next_status;

bool probex_wch_rvswd_can_batch(void)
{
    return enabled;
}

probex_status_t wch_rvswd_data1_triple(uint32_t data[2], bool write, uint32_t *cs)
{
    ++pairs;
    if (pairs == fail_at)
        return PROBER_STATUS_IO_FAULT;
    if (!write) {
        data[0] = 2U * pairs - 1U;
        data[1] = 2U * pairs;
    }
    if (cs) {
        checks |= 1U << (pairs - 1U);
        *cs = first_status;
    }
    return PROBER_STATUS_OK;
}

probex_status_t wch_rvswd_exchange(uint8_t reg, uint32_t data, uint32_t *value)
{
    assert(reg == WCH_RVSWD_DMI_ABSTRACTCS && !data);
    ++polls;
    *value = next_status;
    return PROBER_STATUS_OK;
}

static probex_status_t run(bool write, uint32_t *cs)
{
    memset(buf, 0, sizeof(buf));
    pairs = checks = polls = g_dtm_activity_epoch = 0;
    return riscv_dtm_rvswd_data1_stream(write ? NULL : buf, write ? buf : NULL,
                                        9U, true, 0x1000U, 0x700U, 3U, cs);
}

int main(void)
{
    uint32_t cs;
    assert(run(true, NULL) == PROBER_STATUS_INVALID_ARGUMENT);
    assert(run(true, &cs) == PROBER_STATUS_OK && checks == 0x1ffU);
    assert(run(false, &cs) == PROBER_STATUS_OK && checks == 0x1ffU);
    enabled = true;
    assert(run(false, &cs) == PROBER_STATUS_OK && checks == 0x188U);
    for (unsigned i = 0U; i < 18U; ++i)
        assert(probex_load_le32(buf + i * 4U) == i + 1U);
    assert(run(true, &cs) == PROBER_STATUS_OK && checks == 0x188U && g_dtm_activity_epoch == 21U);
    fail_at = 2U;
    assert(run(true, &cs) == PROBER_STATUS_IO_FAULT && pairs == 2U && !checks);
    fail_at = 7U;
    assert(run(false, &cs) == PROBER_STATUS_IO_FAULT && pairs == 7U && checks == 8U);
    assert(buf[28] == 8U && buf[32] == 0U && buf[40] == 0U);
    fail_at = 0U;
    first_status = 0x200U;
    assert(run(true, &cs) == PROBER_STATUS_OK && cs == first_status && pairs == 4U);
    assert(run(false, &cs) == PROBER_STATUS_OK && cs == first_status && pairs == 4U && !buf[0]);
    first_status = 0x1000U;
    assert(run(true, &cs) == PROBER_STATUS_OK && polls == 3U && !cs);
    next_status = first_status;
    assert(run(true, &cs) == PROBER_STATUS_TIMEOUT && polls == 2U && pairs == 4U);
    assert(run(false, &cs) == PROBER_STATUS_TIMEOUT && !buf[0]);
    return 0;
}
