/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * AG32 FPGA ProbeX Board Profile & Dual-Backend Router.
 *
 * Runtime automatic backend selection:
 *   1. FPGA Command Streamer (`ag32_dbg_fpga`, MAGIC = 0x50584147 @ 0x6000_0000):
 *      30 MHz hardware SWD (1..4096w burst + Auto-WAIT), 30 MHz JTAG, 15 MHz RVSWD,
 *      and 120 MHz zero-jitter hardware-paced sampling.
 *   2. 0-LUT 240 MHz ITIM GPIO Bit-Bang Fallback (`ag32_dbg_gpio`):
 *      Automatically engaged whenever the FPGA bitstream is absent or hot-switched
 *      to a non-ProbeX slot (e.g. onboard debugger co-residency or bare MCU flash).
 */
#include "board_hal.h"
#include "board_pins.h"
#include "ag32_dbg_fpga.h"
#include "ag32_dbg_gpio.h"
#include "probex_build_info.h"
#include "probex_pal.h"
#include "probex_usb.h"
#include "wch_rvswd.h"
#include "wch_sdi.h"

#include <string.h>

#define AG32_SCAN_MHZ_BITMAP (0x1FFFU | (1U << 15) | (1U << 20))
#define AG32_SUB_MHZ_BITMAP  ((1U << 5) | (1U << 11)) /* 100 kHz, 500 kHz */

typedef enum {
    AG32_LINK_OFF = 0,
    AG32_LINK_SWD,
    AG32_LINK_JTAG,
    AG32_LINK_ARM_JTAG,
    AG32_LINK_RVSWD,
    AG32_LINK_SDI,
} ag32_link_mode_t;

typedef struct {
    ag32_dbg_fpga_t  fpga;
    ag32_dbg_gpio_t  gpio;
    ag32_link_mode_t link;
    uint32_t         rate_hz;
    bool             use_fpga;
    bool             nrst_asserted;
    uint32_t         wch_sdi_hz;
} ag32_board_state_t;

static ag32_board_state_t s_board;

#if !defined(PROBEX_AG32_HOST_TEST) && defined(AG32_EMBED_BITSTREAM_INC)
__attribute__((weak)) uint32_t FCB_GetPLLFreq(uint32_t clkin_freq);

static __attribute__((section(".flash"), aligned(4))) const uint8_t k_ag32_fpga_bitstream[] = {
#include AG32_EMBED_BITSTREAM_INC
};
#endif

static const probex_board_info_t s_board_info = {
    .cpu_clock_hz                 = AG32_BOARD_CPU_HZ,
    .jtag_max_clock_hz            = AG32_BOARD_FPGA_JTAG_MAX,
    .arm_jtag_max_clock_hz        = AG32_BOARD_FPGA_JTAG_MAX,
    .swd_max_clock_hz             = AG32_BOARD_FPGA_SWD_MAX,
    .cjtag_max_clock_hz           = 0U,
    .swd_clock_bitmap_word0       = AG32_SCAN_MHZ_BITMAP,
    .swd_clock_bitmap_word3       = AG32_SUB_MHZ_BITMAP,
    .arm_jtag_clock_bitmap_word0  = AG32_SCAN_MHZ_BITMAP,
    .arm_jtag_clock_bitmap_word3  = AG32_SUB_MHZ_BITMAP,
    .cjtag_supported              = false,
    .wch_transports_supported     = true,
    .target_reset_supported       = true,
    .arm_core_banked_reads        = true,
    .arm_mem_burst_all_rates      = true,
    .swd_burst_irq_safe           = true,
};

/* Refresh backend capability dynamically (handles FPGA hot-switches cleanly). */
static bool refresh_fpga_backend(void)
{
    s_board.use_fpga = ag32_dbg_fpga_probe(&s_board.fpga);
    return s_board.use_fpga;
}

ag32_dbg_fpga_t *ag32_board_fpga_ctx(void)
{
    return s_board.use_fpga ? &s_board.fpga : NULL;
}

static inline uint8_t build_swd_req_byte(uint8_t request)
{
    /* ProbeX `request` packs bits [3:0] = {A[3:2], RnW, APnDP}. */
    const uint8_t apndp = (request >> 0) & 1U;
    const uint8_t rnw   = (request >> 1) & 1U;
    const uint8_t a2    = (request >> 2) & 1U;
    const uint8_t a3    = (request >> 3) & 1U;
    const uint8_t par   = (uint8_t)(apndp ^ rnw ^ a2 ^ a3);
    return (uint8_t)(0x81U | (apndp << 1) | (rnw << 2) | (a2 << 3) | (a3 << 4) | (par << 5));
}

/* =========================================================================
 * 1. Board Lifecycle & Info (`board_hal.h`)
 * ========================================================================= */

const probex_board_info_t *probex_board_info(void)
{
    return &s_board_info;
}

void probex_board_init(void)
{
    memset(&s_board, 0, sizeof(s_board));
#ifndef PROBEX_AG32_HOST_TEST
    /* Release unused self-JTAG pins while preserving AG32 SWD (SWCLK/SWDIO). */
    SYS_DisableJTDI();
    SYS_DisableJTDO();
    SYS_DisableNJTRST();

    PERIPHERAL_ENABLE(DMAC, 0);
    DMAC_Init();
    SYS_EnableAPBClock(APB_MASK_FCB0);

#ifdef AG32_EMBED_BITSTREAM_INC
    /* Always configure embedded FPGA bitstream on cold boot (single-file flash UX). */
    SYS_SwitchHSIClock();
    FCB_ClearErrors();
    (void)FCB_AutoDecompress((uint32_t)(uintptr_t)k_ag32_fpga_bitstream);
#endif

    if (FCB_IsActive()) {
#ifdef AG32_EMBED_BITSTREAM_INC
        if (FCB_GetPLLFreq != NULL) {
            SYS_SetPLLFreq(FCB_GetPLLFreq(SYS_GetHSEFreq()));
        }
#endif
    } else {
        FCB_Activate();
    }

    /* Bring up 8 MHz HSE + PLL and switch SYSCLK before enabling USB0 / UART0. */
    SYS->CLK_CNTL = (SYS->CLK_CNTL & ~SYS_CLK_HSE_BYP) | SYS_CLK_HSE_ON | SYS_CLK_PLL_ON;
    for (uint32_t i = 0U; i < 200000U && !SYS_IsHseReady(); ++i) {
    }
    for (uint32_t i = 0U; i < 20000U && !SYS_IsPllReady(); ++i) {
    }
    SYS_SwitchPLLClock(SYS_HSE_BYPASS_OFF);

    /* Enable PLIC + machine external/global interrupts (required for USB0_isr). */
    INT_Init();
    INT_EnableIntGlobal();
    INT_EnableIntExternal();

    /* Enable CDC-UART0 pins mapped in the prebuilt FPGA bitstream. */
    GPIO_AF_ENABLE(UART0_UARTRXD);
    GPIO_AF_ENABLE(UART0_UARTTXD);

    SYS_EnableAPBClock(AG32_DBG_GPIO_APB_MASK);
    GPIO_SetSoftwareMode((GPIO_TypeDef *)AG32_DBG_GPIO_BASE,
                         AG32_DBG_PIN_SWDIO_BIT | AG32_DBG_PIN_SWCLK_BIT |
                         AG32_DBG_PIN_NRST_BIT  | AG32_DBG_PIN_TDI_BIT |
                         AG32_DBG_PIN_TDO_BIT);
    ag32_dbg_gpio_init(&s_board.gpio, AG32_DBG_GPIO_BASE, probex_pal_cycles_hz(),
                       AG32_DBG_PIN_SWDIO_BIT, AG32_DBG_PIN_SWCLK_BIT,
                       AG32_DBG_PIN_NRST_BIT, AG32_DBG_PIN_TDI_BIT,
                       AG32_DBG_PIN_TDO_BIT);
    ag32_dbg_fpga_init(&s_board.fpga, AGPX_MMIO_BASE);
    if (s_board.fpga.present) {
        ag32_dbg_fpga_soft_reset(&s_board.fpga);
        (void)ag32_dbg_fpga_set_pin_mux(
            &s_board.fpga,
            agpx_pin_mux(AG32_FPGA_PAD_SWCLK, AG32_FPGA_PAD_SWDIO,
                         AG32_FPGA_PAD_TDI,   AG32_FPGA_PAD_TDO,
                         AG32_FPGA_PAD_NRST,  AG32_FPGA_PAD_NTRST,
                         AG32_FPGA_PAD_DIR));
    }
    s_board.use_fpga = s_board.fpga.present;
#endif
    probex_board_debug_pins_release();
}

void probex_board_debug_log(const char *text) { (void)text; }
void probex_board_mark_boot_success(void) {}
bool probex_board_poll(bool cdc_open) { (void)cdc_open; return false; }
bool probex_board_cdc_tx_ready(bool cdc_open) { return cdc_open; }
bool probex_board_debug_gpio_available(void) { return true; }
bool probex_board_voltage_matched_for_debug(void) { return true; }
bool probex_board_get_voltage_status(probex_board_voltage_status_t *out) { (void)out; return false; }
probex_voltage_preset_t probex_board_get_voltage_preset(void) { return PROBEX_VOLTAGE_3V3; }
probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t preset, bool *reconnect)
{
    (void)preset;
    if (reconnect != NULL) {
        *reconnect = false;
    }
    return PROBER_STATUS_UNAVAILABLE;
}
probex_status_t probex_board_bootloader_status(probex_bootloader_t dest)
{
    (void)dest;
    return PROBER_STATUS_UNAVAILABLE;
}
probex_status_t probex_board_enter_bootloader(probex_bootloader_t dest)
{
    (void)dest;
    return PROBER_STATUS_UNAVAILABLE;
}
void probex_status_led_init(void) {}
void probex_status_led_poll(void) {}
void probex_board_cdc_set_dtr(bool enabled) { (void)enabled; }

bool probex_board_target_reset(uint8_t operation, bool *asserted)
{
    if (asserted == NULL || operation > 2U ||
        (operation == 1U && probex_usb_protocol_reset_pending())) {
        return false;
    }
    if (operation != 0U) {
        const bool low = (operation == 1U);
        if (refresh_fpga_backend()) {
            (void)ag32_dbg_fpga_set_nrst(&s_board.fpga, low);
        } else {
            (void)ag32_dbg_gpio_set_nrst(&s_board.gpio, low);
        }
        s_board.nrst_asserted = low;
    }
    *asserted = s_board.nrst_asserted;
    return true;
}

void probex_board_target_reset_release(void)
{
    if (refresh_fpga_backend()) {
        (void)ag32_dbg_fpga_set_nrst(&s_board.fpga, false);
    } else {
        (void)ag32_dbg_gpio_set_nrst(&s_board.gpio, false);
    }
    s_board.nrst_asserted = false;
}

bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    if (refresh_fpga_backend()) {
        return ag32_dbg_fpga_swj_pins(&s_board.fpga, jtag, output, select, sample);
    }
    return ag32_dbg_gpio_swj_pins(&s_board.gpio, jtag, output, select, sample);
}

void probex_board_debug_pins_release(void)
{
    if (refresh_fpga_backend()) {
        ag32_dbg_fpga_release(&s_board.fpga);
    }
    ag32_dbg_gpio_release(&s_board.gpio);
    s_board.link    = AG32_LINK_OFF;
    s_board.rate_hz = 0U;
}

void probex_board_debug_pins_park(void) { probex_board_debug_pins_release(); }
void probex_board_debug_pins_clear_park(void) {}

void probex_board_debug_pins_emergency_disable(void)
{
    probex_board_debug_pins_release();
    probex_board_target_reset_release();
}

void probex_wire_emergency_disable(void)
{
    probex_board_debug_pins_emergency_disable();
}

bool probex_board_debug_pins_acquire(uint32_t clock_hz)
{
    if (probex_usb_protocol_reset_pending()) {
        return false;
    }
    if (refresh_fpga_backend()) {
        (void)ag32_dbg_fpga_configure(&s_board.fpga, AGPX_MODE_JTAG, clock_hz, false, 255U);
    } else {
        ag32_dbg_gpio_set_clock(&s_board.gpio, clock_hz);
    }
    s_board.link    = AG32_LINK_JTAG;
    s_board.rate_hz = clock_hz;
    return true;
}

bool probex_board_two_wire_pins_acquire(bool drive_data)
{
    (void)drive_data;
    return !probex_usb_protocol_reset_pending();
}

/* =========================================================================
 * 2. Clock Queries
 * ========================================================================= */

bool probex_board_jtag_clock_supported(uint32_t hz)
{
    if (hz == 100000U || hz == 500000U) {
        return true;
    }
    uint32_t max_hz = AG32_BOARD_GPIO_SWD_MAX;
    if (refresh_fpga_backend()) {
        max_hz = (s_board.fpga.fab_hz != 0U) ? (s_board.fpga.fab_hz / 4U) : AG32_BOARD_FPGA_JTAG_MAX;
    }
    if (hz == 0U || hz > max_hz || (hz % 1000000U) != 0U) {
        return false;
    }
    return (AG32_SCAN_MHZ_BITMAP & (1U << (hz / 1000000U))) != 0U;
}

bool probex_board_arm_jtag_rate_supported(uint32_t hz) { return probex_board_jtag_clock_supported(hz); }
bool probex_wire_jtag_prepare(uint32_t hz)             { return probex_board_jtag_clock_supported(hz); }
bool probex_swd_rate_supported(uint32_t hz)            { return probex_board_jtag_clock_supported(hz); }
bool probex_board_swd_prepare_clock(uint32_t hz)       { return probex_swd_rate_supported(hz); }

void probex_board_jtag_get_supported_frequency_bitmap(uint32_t words[4])
{
    words[0] = AG32_SCAN_MHZ_BITMAP;
    words[1] = 0U;
    words[2] = 0U;
    words[3] = AG32_SUB_MHZ_BITMAP;
}

uint32_t probex_board_jtag_half_period_cycles(uint32_t clock_hz)
{
    return (clock_hz != 0U) ? (probex_pal_cycles_hz() / clock_hz / 2U) : 0U;
}

/* =========================================================================
 * 3. ARM CoreSight SWD (FPGA Command Streamer + ITIM GPIO Fallback)
 * ========================================================================= */

bool probex_swd_start(uint32_t hz)
{
    if (!probex_swd_rate_supported(hz) || probex_usb_protocol_reset_pending()) {
        return false;
    }
    if (refresh_fpga_backend()) {
        (void)ag32_dbg_fpga_configure(&s_board.fpga, AGPX_MODE_SWD, hz, false, 255U);
    } else {
        ag32_dbg_gpio_set_clock(&s_board.gpio, hz);
    }
    s_board.link    = AG32_LINK_SWD;
    s_board.rate_hz = hz;
    return true;
}

bool probex_swd_start_sequence(uint32_t hz)
{
    return probex_swd_start(hz);
}

void probex_swd_stop(void)
{
    if (s_board.link == AG32_LINK_SWD) {
        probex_board_debug_pins_release();
    }
}

bool probex_swd_sequence(unsigned bits, bool drive, uint64_t tx, uint64_t *rx)
{
    if (s_board.link != AG32_LINK_SWD) {
        return false;
    }
    if (s_board.use_fpga) {
        return drive ? ag32_dbg_fpga_swd_raw_out(&s_board.fpga, bits, tx)
                     : ag32_dbg_fpga_swd_raw_in(&s_board.fpga, bits, rx);
    }
    return ag32_dbg_gpio_swd_sequence(&s_board.gpio, bits, drive, tx, rx);
}

bool probex_swd_exchange(uint8_t request, uint32_t *data, uint8_t *ack)
{
    if (s_board.link != AG32_LINK_SWD || ack == NULL) {
        return false;
    }
    const bool is_read  = ((request & 0x02U) != 0U);
    const bool orun_en  = ((request & 0x10U) != 0U);
    const uint8_t wire  = build_swd_req_byte(request);

    if (s_board.use_fpga) {
        if (s_board.fpga.orun_en != orun_en) {
            (void)ag32_dbg_fpga_configure(&s_board.fpga, AGPX_MODE_SWD,
                                          s_board.rate_hz, orun_en, orun_en ? 0U : 255U);
        }
        return ag32_dbg_fpga_swd_xfer_word(&s_board.fpga, wire, is_read, data, ack);
    }
    return ag32_dbg_gpio_swd_exchange(&s_board.gpio, wire, is_read, orun_en, data, ack);
}

bool probex_swd_transfer(uint32_t hz, bool select_swd, uint8_t request, uint32_t *data, uint8_t *ack)
{
    if (s_board.link != AG32_LINK_SWD || s_board.rate_hz != hz) {
        if (!probex_swd_start(hz)) {
            return false;
        }
    }
    if (select_swd) {
        if (s_board.use_fpga) {
            if (!ag32_dbg_fpga_swd_line_reset(&s_board.fpga)) {
                return false;
            }
        } else {
            (void)ag32_dbg_gpio_swd_sequence(&s_board.gpio, 56U, true, 0x00FFFFFFFFFFFFFFULL, NULL);
            (void)ag32_dbg_gpio_swd_sequence(&s_board.gpio, 16U, true, 0xE79EU, NULL);
            (void)ag32_dbg_gpio_swd_sequence(&s_board.gpio, 56U, true, 0x00FFFFFFFFFFFFFFULL, NULL);
            (void)ag32_dbg_gpio_swd_sequence(&s_board.gpio, 8U,  true, 0U, NULL);
        }
    }
    return probex_swd_exchange(request, data, ack);
}

bool probex_swd_mem_ap_burst(unsigned words, const uint8_t *write_data, uint8_t *read_data)
{
    if (s_board.link != AG32_LINK_SWD || words == 0U) {
        return false;
    }
    const bool is_read = (read_data != NULL);
    /* AP DRW (APnDP=1, A[3:2]=3): Read = 0x9F (par=0), Write = 0xBB (par=1) */
    const uint8_t req = is_read ? 0x9FU : 0xBBU;

    if (s_board.use_fpga) {
        if (words == 1U) {
            uint32_t w = 0U;
            if (!is_read) {
                if (((uintptr_t)write_data & 3U) == 0U) {
                    w = *(const uint32_t *)(const void *)write_data;
                } else {
                    memcpy(&w, write_data, 4U);
                }
            }
            const bool ok = ag32_dbg_fpga_swd_xfer_word(&s_board.fpga, req, is_read, &w, NULL);
            if (ok && is_read) {
                if (((uintptr_t)read_data & 3U) == 0U) {
                    *(uint32_t *)(void *)read_data = w;
                } else {
                    memcpy(read_data, &w, 4U);
                }
            }
            return ok;
        }
        uint8_t ack = 0U;
        unsigned done = 0U;
        return ag32_dbg_fpga_swd_burst(
                   &s_board.fpga, req, is_read, words,
                   is_read ? NULL : (const uint32_t *)(const void *)write_data,
                   is_read ? (uint32_t *)(void *)read_data : NULL,
                   &ack, &done) &&
               (done == words);
    }

    /* GPIO bit-bang fallback: execute word-by-word with retry on WAIT. */
    for (unsigned i = 0U; i < words; ++i) {
        uint32_t w = 0U;
        if (!is_read) {
            memcpy(&w, write_data + (i * 4U), 4U);
        }
        uint8_t ack = 0U;
        bool ok = false;
        for (unsigned tries = 0U; tries < 64U; ++tries) {
            if (!ag32_dbg_gpio_swd_exchange(&s_board.gpio, req, is_read, false, &w, &ack)) {
                return false;
            }
            if (ack == 1U) {
                ok = true;
                break;
            }
            if (ack != 2U) {
                return false;
            }
        }
        if (!ok) {
            return false;
        }
        if (is_read) {
            memcpy(read_data + (i * 4U), &w, 4U);
        }
    }
    return true;
}

bool probex_swd_window_word(uint8_t request, uint32_t *data)
{
    uint8_t ack = 0U;
    return probex_swd_exchange(request, data, &ack) && (ack == 1U);
}

/* =========================================================================
 * 4. 4-Wire JTAG (Raw + ARM JTAG + RISC-V JTAG, FPGA + GPIO Fallback)
 * ========================================================================= */

bool probex_wire_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count, uint32_t hz)
{
    if ((s_board.link != AG32_LINK_JTAG && s_board.link != AG32_LINK_ARM_JTAG) ||
        s_board.rate_hz != hz) {
        if (s_board.link == AG32_LINK_ARM_JTAG) {
            if (!probex_wire_arm_jtag_start(hz)) {
                return false;
            }
        } else if (!probex_board_debug_pins_acquire(hz)) {
            return false;
        }
    }
    if (s_board.use_fpga) {
        return ag32_dbg_fpga_jtag_execute(&s_board.fpga, cycles, tdo, count);
    }
    return ag32_dbg_gpio_jtag_execute(&s_board.gpio, cycles, tdo, count);
}

bool probex_board_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bit_count,
                               uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    return probex_wire_jtag_execute(cycles, tdo, bit_count, clock_hz);
}

bool probex_board_jtag_clock_sample(bool tms, bool tdi, uint32_t half_period_cycles,
                                    uint32_t clock_hz, bool *tdo)
{
    (void)half_period_cycles;
    /* ProbeX cycles[] packs bit 0 = TDI, bit 1 = TMS */
    const uint8_t cyc = (uint8_t)((tdi ? 1U : 0U) | (tms ? 2U : 0U));
    uint8_t out = 0U;
    if (!probex_wire_jtag_execute(&cyc, tdo != NULL ? &out : NULL, 1U, clock_hz)) {
        return false;
    }
    if (tdo != NULL) {
        *tdo = (out & 1U) != 0U;
    }
    return true;
}

bool probex_board_jtag_repeat(bool tms, bool tdi, size_t count,
                              uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    const uint8_t pair = (uint8_t)((tdi ? 1U : 0U) | (tms ? 2U : 0U));
    const uint8_t packed = (uint8_t)(pair | (pair << 2) | (pair << 4) | (pair << 6));
    uint8_t buf[32];
    memset(buf, packed, sizeof(buf));
    size_t rem = count;
    while (rem > 0U) {
        const size_t chunk = (rem > (sizeof(buf) * 4U)) ? (sizeof(buf) * 4U) : rem;
        if (!probex_wire_jtag_execute(buf, NULL, chunk, clock_hz)) {
            return false;
        }
        rem -= chunk;
    }
    return true;
}

bool probex_board_jtag_scan_dr_41_idle(const uint8_t tdi[6], uint8_t tdo[6],
                                       uint32_t additional_idle_cycles,
                                       uint32_t half_period_cycles, uint32_t clock_hz)
{
    (void)half_period_cycles;
    if (tdi == NULL || tdo == NULL) {
        return false;
    }
    if (s_board.link != AG32_LINK_JTAG || s_board.rate_hz != clock_hz) {
        if (!probex_board_debug_pins_acquire(clock_hz)) {
            return false;
        }
    }
    if (!s_board.use_fpga) {
        return false;
    }
    uint32_t lo_tx = 0U;
    uint32_t hi_tx = 0U;
    memcpy(&lo_tx, tdi, 4U);
    hi_tx = (uint32_t)tdi[4] | ((uint32_t)(tdi[5] & 1U) << 8);
    uint32_t lo_rx = 0U;
    uint32_t hi_rx = 0U;
    /* RTI -> Select-DR(1) -> Capture-DR(0) -> Shift-DR(0) -> 32b + 9b (TMS-last) -> Update-DR(1) -> RTI(0) */
    if (!ag32_dbg_fpga_jtag_tms(&s_board.fpga, 3U, 0x01U) ||
        !ag32_dbg_fpga_jtag_shift(&s_board.fpga, 32U, false, false, true, lo_tx, &lo_rx) ||
        !ag32_dbg_fpga_jtag_shift(&s_board.fpga, 9U,  false, true,  true, hi_tx, &hi_rx) ||
        !ag32_dbg_fpga_jtag_tms(&s_board.fpga, 2U, 0x01U)) {
        return false;
    }
    uint32_t rem = additional_idle_cycles;
    while (rem > 0U) {
        const uint32_t chunk = (rem > 23U) ? 23U : rem;
        if (!ag32_dbg_fpga_jtag_tms(&s_board.fpga, chunk, 0U)) {
            return false;
        }
        rem -= chunk;
    }
    memcpy(tdo, &lo_rx, 4U);
    tdo[4] = (uint8_t)(hi_rx & 0xFFU);
    tdo[5] = (uint8_t)((hi_rx >> 8) & 1U);
    return true;
}

bool probex_board_jtag_bind_dmi_stream_backend(uint32_t clock_hz, jtag_dmi_stream_backend_t *backend)
{
    (void)clock_hz;
    (void)backend;
    return false;
}

bool probex_wire_arm_jtag_active(void) { return s_board.link == AG32_LINK_ARM_JTAG; }

bool probex_wire_arm_jtag_start(uint32_t hz)
{
    if (!probex_board_arm_jtag_rate_supported(hz) || probex_usb_protocol_reset_pending()) {
        return false;
    }
    if (refresh_fpga_backend()) {
        (void)ag32_dbg_fpga_configure(&s_board.fpga, AGPX_MODE_JTAG, hz, false, 255U);
    } else {
        ag32_dbg_gpio_set_clock(&s_board.gpio, hz);
    }
    s_board.link    = AG32_LINK_ARM_JTAG;
    s_board.rate_hz = hz;
    return true;
}

void probex_wire_arm_jtag_stop(void)
{
    if (s_board.link == AG32_LINK_ARM_JTAG) {
        probex_board_debug_pins_release();
    }
}

bool probex_wire_arm_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count)
{
    if (s_board.link != AG32_LINK_ARM_JTAG) {
        return false;
    }
    if (s_board.use_fpga) {
        return ag32_dbg_fpga_jtag_execute(&s_board.fpga, cycles, tdo, count);
    }
    return ag32_dbg_gpio_jtag_execute(&s_board.gpio, cycles, tdo, count);
}

unsigned probex_wire_arm_jtag_mem_batch(bool bypass, unsigned words, const uint8_t *write,
                                        uint8_t *read, unsigned extra_idle, uint8_t *ack)
{
    if (s_board.link != AG32_LINK_ARM_JTAG) {
        if (ack != NULL) {
            *ack = 0U;
        }
        return 0U;
    }
    if (s_board.use_fpga) {
        return ag32_dbg_fpga_arm_jtag_mem_batch(&s_board.fpga, bypass, words,
                                                write, read, extra_idle, ack);
    }
    if (ack != NULL) {
        *ack = 0U;
    }
    return 0U;
}

bool probex_arm_jtag_fast_ir_available(void) { return s_board.use_fpga; }

bool probex_arm_jtag_fast_ir(unsigned bits)
{
    if (s_board.link != AG32_LINK_ARM_JTAG || !s_board.use_fpga) {
        return false;
    }
    /* RTI -> Select-DR(1) -> Select-IR(1) -> Capture-IR(0) -> Shift-IR(0) */
    if (!ag32_dbg_fpga_jtag_tms(&s_board.fpga, 4U, 0x03U)) {
        return false;
    }
    /* 9-bit ARM JTAG IR (4-bit DP IR + 5-bit BYPASS 0x1F) with TMS-last -> Update-IR(1) -> RTI(0) */
    const uint32_t ir9 = 0x1F0U | (bits & 0x0FU);
    if (!ag32_dbg_fpga_jtag_shift(&s_board.fpga, 9U, false, true, false, ir9, NULL)) {
        return false;
    }
    return ag32_dbg_fpga_jtag_tms(&s_board.fpga, 2U, 0x01U);
}

bool probex_arm_jtag_scan(uint64_t request, bool bypass, bool capture_data, uint64_t *response)
{
    if (s_board.link != AG32_LINK_ARM_JTAG || response == NULL) {
        return false;
    }
    const unsigned total_bits = bypass ? 36U : 35U;
    if (s_board.use_fpga) {
        (void)capture_data;
        return ag32_dbg_fpga_arm_jtag_scan35(&s_board.fpga, request, bypass, response);
    }

    /* GPIO bit-bang fallback for 35/36-bit DR scan */
    uint8_t cyc[16];
    uint8_t tdo[8];
    memset(cyc, 0, sizeof(cyc));
    memset(tdo, 0, sizeof(tdo));
    /* Prefix 3 TMS clocks (1,0,0), total_bits DR shift (last TMS=1), suffix 2 TMS clocks (1,0) */
    size_t idx = 0U;
    const uint8_t pre[3] = { 2U, 0U, 0U }; /* bit 1 = TMS */
    for (size_t i = 0U; i < 3U; ++i, ++idx) {
        cyc[idx >> 2] |= (uint8_t)(pre[i] << ((idx & 3U) * 2U));
    }
    const size_t dr_start = idx;
    for (unsigned i = 0U; i < total_bits; ++i, ++idx) {
        const uint8_t tdi = (uint8_t)((request >> i) & 1U);
        const uint8_t tms = (i + 1U == total_bits) ? 2U : 0U;
        cyc[idx >> 2] |= (uint8_t)((tms | tdi) << ((idx & 3U) * 2U));
    }
    const uint8_t post[2] = { 2U, 0U };
    for (size_t i = 0U; i < 2U; ++i, ++idx) {
        cyc[idx >> 2] |= (uint8_t)(post[i] << ((idx & 3U) * 2U));
    }
    if (!ag32_dbg_gpio_jtag_execute(&s_board.gpio, cyc, tdo, idx)) {
        return false;
    }
    uint64_t r = 0U;
    for (unsigned i = 0U; i < total_bits; ++i) {
        const size_t bi = dr_start + i;
        if ((tdo[bi >> 3] >> (bi & 7U)) & 1U) {
            r |= (1ULL << i);
        }
    }
    *response = r;
    return true;
}

/* =========================================================================
 * 5. WCH 2-Wire RVSWD & 1-Wire SDI (FPGA Streamer + 0-LUT ITIM Fallback)
 * ========================================================================= */

#if PROBEX_ENABLE_WCH
probex_status_t probex_wch_rvswd_start(uint32_t clock_hz, bool narrow_reply)
{
    (void)narrow_reply;
    if (probex_usb_protocol_reset_pending()) {
        return PROBER_STATUS_CANCELLED;
    }
    if (refresh_fpga_backend()) {
        (void)ag32_dbg_fpga_configure(&s_board.fpga, AGPX_MODE_RVSWD, clock_hz, false, 0U);
    } else {
        ag32_dbg_gpio_set_clock(&s_board.gpio, clock_hz);
    }
    s_board.link    = AG32_LINK_RVSWD;
    s_board.rate_hz = clock_hz;
    return PROBER_STATUS_OK;
}

void probex_wch_rvswd_stop(void)
{
    if (s_board.link == AG32_LINK_RVSWD) {
        probex_board_debug_pins_release();
    }
}

probex_status_t probex_wch_rvswd_pio_short(uint8_t header, uint32_t data, bool early,
                                           wch_rvswd_capture_t *capture)
{
    (void)early;
    if (s_board.link != AG32_LINK_RVSWD || capture == NULL) {
        return PROBER_STATUS_NOT_CONFIGURED;
    }
    const uint8_t addr = (uint8_t)(header >> 1);
    const bool write   = ((header & 1U) != 0U);
    uint32_t val = data;
    uint8_t  ack = 0U;
    bool ok;

    if (s_board.use_fpga) {
        ok = ag32_dbg_fpga_rvswd_xfer(&s_board.fpga, addr, write, &val, &ack);
    } else {
        ok = ag32_dbg_gpio_rvswd_frame(&s_board.gpio, addr, write, &val, &ack);
    }
    capture->payload = val;
    /* Pack parity (bit7) + 2-bit ack (bits[5:4]) matching wch_rvswd_short_status(). */
    const uint8_t par_bit = (uint8_t)(ok ? __builtin_parity(val) : (__builtin_parity(val) ^ 1));
    capture->tail = (uint8_t)((par_bit << 7) | ((ack & 3U) << 4));
    return PROBER_STATUS_OK;
}

probex_status_t probex_wch_rvswd_pio_batch(uint8_t header, bool early, bool pullup,
                                           wch_rvswd_batch_t *batch)
{
    if (batch == NULL || s_board.link != AG32_LINK_RVSWD) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    const bool write   = (batch->write != NULL);
    const uint8_t addr = (uint8_t)(header >> 1);

    if (s_board.use_fpga && batch->abstractcs != NULL) {
        /* Back-to-back FPGA pair: queue DATA0 + ABSTRACTCS in one shot (halves AHB round-trips!). */
        for (; batch->completed < batch->words; ++batch->completed) {
            uint32_t word = 0U;
            if (write) {
                memcpy(&word, batch->write + (batch->completed * 4U), 4U);
            }
            uint32_t cs_val = 0U;
            uint8_t  ack0 = 0U, ack1 = 0U;
            batch->frames += 2U;
            const bool ok = ag32_dbg_fpga_rvswd_pair(&s_board.fpga, addr, write, &word, &ack0,
                                                     0x16U, &cs_val, &ack1);
            wch_rvswd_capture_t cap0 = {
                .payload = word,
                .tail = (uint8_t)(((ok ? __builtin_parity(word) : (__builtin_parity(word) ^ 1)) << 7) | ((ack0 & 3U) << 4)),
            };
            probex_status_t st = wch_rvswd_short_status(&cap0, write, pullup);
            if (st != PROBER_STATUS_OK) {
                return st;
            }
            wch_rvswd_capture_t cap1 = {
                .payload = cs_val,
                .tail = (uint8_t)(((ok ? __builtin_parity(cs_val) : (__builtin_parity(cs_val) ^ 1)) << 7) | ((ack1 & 3U) << 4)),
            };
            st = wch_rvswd_short_status(&cap1, false, pullup);
            if (st != PROBER_STATUS_OK) {
                return st;
            }
            *batch->abstractcs = cs_val;
            if ((cs_val & batch->error_mask) != 0U) {
                return PROBER_STATUS_IO_FAULT;
            }
            if ((cs_val & batch->busy_mask) != 0U) {
                bool done = false;
                for (uint32_t p = 1U; p < batch->poll_limit; ++p) {
                    wch_rvswd_capture_t cs_cap;
                    ++batch->frames;
                    st = probex_wch_rvswd_pio_short((uint8_t)(0x16U << 1), 0U, early, &cs_cap);
                    if (st != PROBER_STATUS_OK) {
                        return st;
                    }
                    st = wch_rvswd_short_status(&cs_cap, false, pullup);
                    if (st != PROBER_STATUS_OK) {
                        return st;
                    }
                    *batch->abstractcs = cs_cap.payload;
                    if ((cs_cap.payload & batch->error_mask) != 0U) {
                        return PROBER_STATUS_IO_FAULT;
                    }
                    if ((cs_cap.payload & batch->busy_mask) == 0U) {
                        done = true;
                        break;
                    }
                }
                if (!done) {
                    return PROBER_STATUS_TIMEOUT;
                }
            }
            if (!write && batch->read != NULL) {
                memcpy(batch->read + (batch->completed * 4U), &word, 4U);
            }
        }
        return PROBER_STATUS_OK;
    }

    for (; batch->completed < batch->words; ++batch->completed) {
        uint32_t word = 0U;
        if (write) {
            memcpy(&word, batch->write + (batch->completed * 4U), 4U);
        }
        wch_rvswd_capture_t cap;
        ++batch->frames;
        probex_status_t st = probex_wch_rvswd_pio_short(header, word, early, &cap);
        if (st != PROBER_STATUS_OK) {
            return st;
        }
        st = wch_rvswd_short_status(&cap, write, pullup);
        if (st != PROBER_STATUS_OK) {
            return st;
        }
        if (batch->abstractcs != NULL) {
            bool done = false;
            for (uint32_t p = 0U; p < batch->poll_limit; ++p) {
                wch_rvswd_capture_t cs_cap;
                ++batch->frames;
                st = probex_wch_rvswd_pio_short((uint8_t)(0x16U << 1), 0U, early, &cs_cap);
                if (st != PROBER_STATUS_OK) {
                    return st;
                }
                st = wch_rvswd_short_status(&cs_cap, false, pullup);
                if (st != PROBER_STATUS_OK) {
                    return st;
                }
                *batch->abstractcs = cs_cap.payload;
                if ((cs_cap.payload & batch->error_mask) != 0U) {
                    return PROBER_STATUS_IO_FAULT;
                }
                if ((cs_cap.payload & batch->busy_mask) == 0U) {
                    done = true;
                    break;
                }
            }
            if (!done) {
                return PROBER_STATUS_TIMEOUT;
            }
        }
        if (!write && batch->read != NULL) {
            memcpy(batch->read + (batch->completed * 4U), &cap.payload, 4U);
        }
    }
    return PROBER_STATUS_OK;
}

probex_status_t probex_wch_sdi_start(uint32_t reference_hz)
{
    if (probex_usb_protocol_reset_pending()) {
        return PROBER_STATUS_CANCELLED;
    }
    const uint32_t hz = (reference_hz != 0U) ? reference_hz : 8000000UL;
    s_board.wch_sdi_hz     = hz;
    s_board.gpio.sdi_t_cyc = probex_pal_cycles_hz() / hz;
    s_board.link           = AG32_LINK_SDI;
    s_board.rate_hz        = hz;
    return PROBER_STATUS_OK;
}

void probex_wch_sdi_stop(void)
{
    if (s_board.link == AG32_LINK_SDI) {
        probex_board_debug_pins_release();
    }
}

probex_status_t probex_wch_sdi_reset(void)
{
    if (s_board.link != AG32_LINK_SDI) {
        return PROBER_STATUS_NOT_CONFIGURED;
    }
    if (s_board.use_fpga) {
        ag32_dbg_fpga_sdi_reset(&s_board.fpga, probex_pal_cycles_hz());
    } else {
        ag32_dbg_gpio_sdi_reset(&s_board.gpio);
    }
    return PROBER_STATUS_OK;
}

probex_status_t probex_wch_sdi_frame(uint8_t address, uint32_t payload,
                                     uint32_t *read_data, uint32_t *status_data)
{
    if (s_board.link != AG32_LINK_SDI) {
        return PROBER_STATUS_NOT_CONFIGURED;
    }
    uint32_t w = payload;
    if (s_board.use_fpga) {
        (void)ag32_dbg_fpga_sdi_frame(&s_board.fpga, s_board.gpio.sdi_t_cyc,
                                      address, read_data == NULL, &w);
    } else {
        (void)ag32_dbg_gpio_sdi_frame(&s_board.gpio, address, read_data == NULL, &w);
    }
    if (read_data != NULL) {
        *read_data = w;
    }
    if (status_data != NULL) {
        *status_data = 0U;
    }
    return PROBER_STATUS_OK;
}

probex_status_t probex_wch_sdi_bypass_read(uint32_t *read_data)
{
    (void)read_data;
    return PROBER_STATUS_UNAVAILABLE;
}

probex_status_t probex_wch_sdi_bypass_write(uint32_t payload)
{
    (void)payload;
    return PROBER_STATUS_UNAVAILABLE;
}

probex_status_t probex_wch_sdi_data0_batch(uint32_t *read_data, const uint8_t *write_data,
                                           size_t words, uint32_t *abstractcs)
{
    (void)read_data;
    (void)write_data;
    (void)words;
    (void)abstractcs;
    return PROBER_STATUS_UNAVAILABLE;
}

bool probex_wch_rvswd_can_batch(void)
{
    /* Enable 4-pair (32-byte) ABSTRACTCS batching at high RVSWD clocks (>= 8 MHz)
     * for both FPGA and 0-LUT ITIM backends; low clocks keep per-pair checks. */
    return (s_board.link == AG32_LINK_RVSWD) && (s_board.rate_hz >= 8000000UL);
}

static inline __attribute__((always_inline)) probex_status_t rvswd_ack_to_status(
    bool par_ok, uint8_t ack, bool write, bool allow_pullup_ack)
{
    if (!write && !par_ok) {
        return PROBER_STATUS_IO_FAULT;
    }
    const uint8_t a = ack & 3U;
    if (a == 1U || (allow_pullup_ack && a == 3U)) {
        return PROBER_STATUS_OK;
    }
    return (a == 3U) ? PROBER_STATUS_BUSY : PROBER_STATUS_IO_FAULT;
}

#ifndef PROBEX_AG32_HOST_TEST
__attribute__((section(".text.itim")))
#endif
probex_status_t probex_wch_rvswd_data1_triple(uint32_t data[2], bool write,
                                              bool allow_pullup_ack, uint32_t *abstractcs)
{
    if (s_board.link != AG32_LINK_RVSWD || data == NULL) {
        return PROBER_STATUS_UNAVAILABLE;
    }
    uint8_t ack_d[2] = { 0U, 0U };
    uint8_t ack_cs   = 0U;
    bool ok;
    if (s_board.use_fpga) {
        ok = ag32_dbg_fpga_rvswd_triple(&s_board.fpga, write, data, ack_d,
                                        abstractcs, &ack_cs);
    } else {
        ok = ag32_dbg_gpio_rvswd_triple(&s_board.gpio, write, data, ack_d,
                                        abstractcs, &ack_cs);
    }
    probex_status_t st = rvswd_ack_to_status(ok, ack_d[0], write, allow_pullup_ack);
    if (st != PROBER_STATUS_OK) {
        return st;
    }
    st = rvswd_ack_to_status(ok, ack_d[1], write, allow_pullup_ack);
    if (st != PROBER_STATUS_OK) {
        return st;
    }
    if (abstractcs != NULL) {
        return rvswd_ack_to_status(ok, ack_cs, false, allow_pullup_ack);
    }
    return PROBER_STATUS_OK;
}
#endif /* PROBEX_ENABLE_WCH */
