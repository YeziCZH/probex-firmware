/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "scan_overlay.h"

#if PROBEX_SCAN_OVERLAY_ENABLED
#include <stdint.h>

#include "hpm_board_hw.h"
#include "probex_memory.h"
#include "probex_stream.h"

extern uint8_t __scan_overlay_start[];

#define SCAN_IMAGES(X) \
    X(SCAN_OVERLAY_SWD, 0, scan_arm_swd) \
    X(SCAN_OVERLAY_ARM_JTAG, 0, scan_arm_jtag) \
    X(SCAN_OVERLAY_RISCV, 0, scan_riscv) \
    X(SCAN_OVERLAY_CJTAG, 0, scan_cjtag) \
    X(SCAN_OVERLAY_WCH_SDI, 0, scan_wch_sdi) \
    X(SCAN_OVERLAY_WCH_RVSWD, 0, scan_wch_rvswd) \
    X(SCAN_OVERLAY_HSLINK, 0, scan_hslink) \
    X(SCAN_OVERLAY_HSLINK_SWD, 0, scan_hslink_swd)

#define SCAN_IMAGE(profile, half, section) \
    extern const uint8_t __load_start_##section[], __load_stop_##section[];
SCAN_IMAGES(SCAN_IMAGE)
#if PROBEX_USE_SCAN_OVERLAY
#include "evk_scan_images.inc"
#endif
#undef SCAN_IMAGE

static const struct {
    scan_overlay_t profile;
    unsigned half;
    const uint8_t *start;
    const uint8_t *stop;
} images[] = {
#define SCAN_IMAGE(profile, half, section) {profile, half, __load_start_##section, __load_stop_##section},
    SCAN_IMAGES(SCAN_IMAGE)
#if PROBEX_USE_SCAN_OVERLAY
#include "evk_scan_images.inc"
#endif
#undef SCAN_IMAGE
};

static void load_image(uint8_t *dst, const uint8_t *src, uintptr_t size)
{
    probex_memcpy(dst, src, size);
#ifdef __riscv
    __asm__ volatile("fence rw, rw\n\tfence.i" ::: "memory");
#endif
}

#ifdef PROBEX_ENGINE_OVERLAY
extern uint8_t __engine_overlay_start[];
extern const uint8_t __load_start_engine_arm[], __load_stop_engine_arm[];
extern const uint8_t __load_start_engine_riscv[], __load_stop_engine_riscv[];

static bool engine_in_use;

bool debug_engine_enter(debug_engine_t engine)
{
    /* Only foreground dispatch can load code. Stream and IRQ paths keep
     * running from the image pinned before their registration. */
    static debug_engine_t loaded = DEBUG_ENGINE_COUNT;
    if (engine_in_use || (unsigned)engine >= DEBUG_ENGINE_COUNT)
        return false;
    if (loaded == engine) {
        engine_in_use = true;
        return true;
    }

    if (probex_hpm_sampling_irq_active() || probex_stream_is_active())
        return false;
    const uint8_t *start = engine == DEBUG_ENGINE_ARM ? __load_start_engine_arm : __load_start_engine_riscv;
    const uint8_t *stop = engine == DEBUG_ENGINE_ARM ? __load_stop_engine_arm : __load_stop_engine_riscv;
    if ((uintptr_t)stop <= (uintptr_t)start)
        return false;
    engine_in_use = true;
    load_image(__engine_overlay_start, start, (uintptr_t)stop - (uintptr_t)start);
    loaded = engine;
    return true;
}

void debug_engine_leave(void)
{
    engine_in_use = false;
}
#endif

bool scan_overlay_select_rate(scan_overlay_t profile, unsigned half)
{
    static scan_overlay_t loaded_profile = SCAN_OVERLAY_COUNT;
    static unsigned loaded_half;

#if !PROBEX_USE_SCAN_OVERLAY
    half = 0U;
#elif defined(PROBEX_AKALINK_LITE)
    /* OScan1 at 5 and 6 MHz uses the resident deadline loop. */
    if (profile == SCAN_OVERLAY_CJTAG && half >= 30U)
        half = 0U;
#endif
    if (loaded_profile == profile && loaded_half == half) {
        return true;
    }

    for (unsigned i = 0U; i < sizeof(images) / sizeof(images[0]); ++i) {
        if (images[i].profile != profile || images[i].half != half) {
            continue;
        }

        const uint8_t *const start = images[i].start;
        const uintptr_t size = (uintptr_t)images[i].stop - (uintptr_t)start;
        if (size == 0U) {
            return half == 0U;
        }

        /* Only the foreground starts sampling or loads an image. The
         * hardware flag also covers startup before stream registration. */
        if (probex_hpm_sampling_irq_active() || probex_stream_is_active()) {
            return false;
        }

        load_image(__scan_overlay_start, start, size);
        loaded_profile = profile;
        loaded_half = half;
        return true;
    }

    return false;
}
#endif
