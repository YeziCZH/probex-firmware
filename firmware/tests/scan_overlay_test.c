/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "probex_memory.h"
#include "probex_stream.h"
#include "scan_overlay.h"

uint8_t __scan_overlay_start[4];
const uint8_t first_image[4] = {1, 2, 3, 4};
const uint8_t second_image[4] = {5, 6, 7, 8};
const uint8_t third_image[4] = {9, 10, 11, 12};

#define IMAGE(section, storage, length) \
    __asm__(".global __load_start_" #section "\n" \
            ".global __load_stop_" #section "\n" \
            ".set __load_start_" #section ", " #storage "\n" \
            ".set __load_stop_" #section ", " #storage " + " #length)
IMAGE(scan_arm_swd_6, first_image, 4);
IMAGE(scan_arm_swd_9, third_image, 4);
IMAGE(scan_arm_jtag_9, second_image, 4);
IMAGE(scan_arm_swd, first_image, 0);
IMAGE(scan_arm_jtag, first_image, 0);
IMAGE(scan_riscv, first_image, 0);
IMAGE(scan_cjtag, first_image, 0);
IMAGE(scan_wch_sdi, first_image, 0);
IMAGE(scan_wch_rvswd, first_image, 0);
IMAGE(scan_hslink, first_image, 0);
IMAGE(scan_hslink_swd, first_image, 0);
#undef IMAGE

static bool hardware_active;
static bool stream_active;
static unsigned copies;

bool probex_hpm_sampling_irq_active(void)
{
    return hardware_active;
}

bool probex_stream_is_active(void)
{
    return stream_active;
}

void *probex_memcpy(void *dst, const void *src, size_t size)
{
#ifdef PROBEX_ENGINE_OVERLAY
    if (dst == __engine_overlay_start) {
        assert(!debug_engine_enter(DEBUG_ENGINE_ARM));
        assert(!debug_engine_enter(DEBUG_ENGINE_RISCV));
    }
#endif
    ++copies;
    return memcpy(dst, src, size);
}

int main(void)
{
    assert(scan_overlay_select_rate(SCAN_OVERLAY_SWD, 6U));
    assert(copies == 1U && memcmp(__scan_overlay_start, first_image, 4U) == 0);

    hardware_active = true;
    assert(scan_overlay_select_rate(SCAN_OVERLAY_SWD, 6U));
    assert(!scan_overlay_select_rate(SCAN_OVERLAY_SWD, 9U));
    assert(!scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, 9U));
    hardware_active = false;
    stream_active = true;
    assert(!scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, 9U));
    assert(copies == 1U && memcmp(__scan_overlay_start, first_image, 4U) == 0);

    stream_active = false;
    assert(scan_overlay_select_rate(SCAN_OVERLAY_SWD, 9U));
    assert(copies == 2U && memcmp(__scan_overlay_start, third_image, 4U) == 0);
    assert(scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, 9U));
    assert(copies == 3U && memcmp(__scan_overlay_start, second_image, 4U) == 0);
    assert(!scan_overlay_select_rate(SCAN_OVERLAY_ARM_JTAG, 99U));
    assert(scan_overlay_select(SCAN_OVERLAY_SWD));
    assert(copies == 3U);
}
