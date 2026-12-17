/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "board_hal.h"
#include "board_common.h"

#ifdef PROBEX_TINYUF2_HANDOFF
#include "hpm_interrupt.h"
#include "hpm_ppor_drv.h"
#include "uf2_handoff.h"

static bool s_uf2_ready;
#endif

void probex_board_mark_boot_success(void)
{
#ifdef PROBEX_TINYUF2_HANDOFF
    s_uf2_ready = probex_uf2_take(PROBEX_UF2_READY);
#endif
}

probex_status_t probex_board_bootloader_status(probex_bootloader_t destination)
{
    switch (destination) {
    case PROBEX_BOOTLOADER_ROM_ISP:
        return PROBER_STATUS_OK;
    case PROBEX_BOOTLOADER_UF2:
#ifdef PROBEX_TINYUF2_HANDOFF
        return s_uf2_ready ? PROBER_STATUS_OK : PROBER_STATUS_UNAVAILABLE;
#else
        return PROBER_STATUS_UNAVAILABLE;
#endif
    default:
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
}

probex_status_t probex_board_enter_bootloader(probex_bootloader_t destination)
{
    const probex_status_t status = probex_board_bootloader_status(destination);
    if (status != PROBER_STATUS_OK) {
        return status;
    }
    if (destination == PROBEX_BOOTLOADER_ROM_ISP) {
        probex_board_reset_to_rom_isp();
    }
#ifdef PROBEX_TINYUF2_HANDOFF
    (void)disable_global_irq(CSR_MSTATUS_MIE_MASK);
    probex_uf2_write(PROBEX_UF2_REQUEST);
    ppor_sw_reset(HPM_PPOR, 1000U);
    for (;;) {
        __asm__ volatile("wfi");
    }
#endif
    return PROBER_STATUS_INVALID_ARGUMENT;
}
