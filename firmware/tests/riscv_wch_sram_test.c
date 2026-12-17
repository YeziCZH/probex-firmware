/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include "riscv_debug_internal.h"

riscv_debug_context_t g_rd_debug;

static void check_map(uint32_t chip, uint32_t end)
{
    g_rd_debug.wch_sram_kib = wch_sram_kib(chip);
    assert(direct_dmi_sram_remaining(0x20000000U) == end - 0x20000000U);
    assert(direct_dmi_sram_range(0x20003ff8U, 4U));
    assert(direct_dmi_sram_range(0x20008000U, 2048U));
    assert(direct_dmi_sram_remaining(end - 3U) == 3U);
    assert(direct_dmi_sram_range(end - 8U, 2U));
    assert(!direct_dmi_sram_range(end - 8U, 3U));
    assert(!direct_dmi_sram_range(end, 1U));
    assert(!direct_dmi_sram_range(0x1fffffffU, 1U));
    assert(!direct_dmi_sram_range(0x40000000U, 1U));
    assert(!direct_dmi_sram_range(0x120000000ULL, 1U));
    assert(!direct_dmi_sram_range(0x20000000U, SIZE_MAX));
}

int main(void)
{
    check_map(0x31500010U, 0x20010000U);
    check_map(0x46700010U, 0x20032000U);
    g_rd_debug.wch_sram_kib = wch_sram_kib(0x31500011U);
    assert(!direct_dmi_sram_range(0x20000000U, 1U));
    assert(!wch_sram_kib(0U));
    return 0;
}
