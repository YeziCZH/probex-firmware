/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "port.h"
#include "hpm_clock_drv.h"
#include "hpm_mchtmr_drv.h"
#include "tusb.h"
#include "uf2.h"
#include "uf2_handoff.h"

_Static_assert(BOARD_FLASH_BASE_ADDRESS == UF2_BOOT_FLASH_BASE, "TinyUF2 flash base must agree");
_Static_assert(BOARD_UF2_FAMILY_ID == UF2_BOOT_FAMILY, "TinyUF2 family ID must agree");
_Static_assert(BOARD_FLASH_APP_START == UF2_BOOT_FLASH_BASE + UF2_BOOT_APP_OFFSET,
               "TinyUF2 application address and board image offset must agree");

static uint64_t s_reboot_at;

void uf2_boot_schedule_reboot(void)
{
    if (s_reboot_at == 0U) {
        s_reboot_at = mchtmr_get_count(HPM_MCHTMR) + clock_get_frequency(clock_mchtmr0);
    }
}

int main(void)
{
    const bool software_request = probex_uf2_take(PROBEX_UF2_REQUEST);
    (void)probex_uf2_take(PROBEX_UF2_READY);
    uf2_board_init();
    uf2_boot_init_usb();

    if (!software_request && !uf2_boot_ota_requested() && uf2_board_app_valid()) {
        probex_uf2_write(PROBEX_UF2_READY);
        uf2_board_app_jump();
        for (;;) {}
    }

    uf2_board_dfu_init();
    uf2_board_flash_init();
    uf2_init();
    const tusb_rhport_init_t usb = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_AUTO,
    };
    tusb_init(BOARD_TUD_RHPORT, &usb);
    for (;;) {
        tud_task();
        if (s_reboot_at != 0U && mchtmr_get_count(HPM_MCHTMR) >= s_reboot_at) {
            tud_disconnect();
            uf2_board_dfu_complete();
            for (;;) {}
        }
    }
}

/* The HPM TinyUF2 MSC driver reports progress through this hook. */
void indicator_set(uint32_t state)
{
    (void)state;
}

uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t report_id, hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)itf;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0U;
}

void tud_hid_set_report_cb(uint8_t itf, uint8_t report_id, hid_report_type_t report_type,
                           const uint8_t *buffer, uint16_t bufsize)
{
    (void)itf;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)bufsize;
}
