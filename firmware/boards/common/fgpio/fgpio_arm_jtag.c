/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "fgpio_internal.h"

bool probex_wire_arm_jtag_active(void)
{
    return g_fgpio_debug_owner == fgpio_debug_jtag;
}

bool probex_wire_arm_jtag_start(uint32_t hz)
{
    if (fgpio_debug_start(fgpio_debug_jtag, hz) != PROBER_STATUS_OK)
        return false;
    const uint32_t irq = fgpio_irq_mask();
    if (g_fgpio_debug_owner != fgpio_debug_jtag || probex_usb_protocol_reset_pending()) {
        fgpio_irq_restore(irq);
        fgpio_debug_stop(fgpio_debug_jtag);
        return false;
    }
    FGPIO_DEBUG_OE.CLEAR = FGPIO_JTAG_TDI | FGPIO_JTAG_TDO;
    gpiom_set_pin_controller(HPM_GPIOM, PROBER_JTAG_GPIO_ASSIGN_PORT, PROBER_JTAG_TDI_PIN,
                             PROBER_JTAG_GPIOM_CONTROLLER);
    gpiom_enable_pin_visibility(HPM_GPIOM, PROBER_JTAG_GPIO_ASSIGN_PORT, PROBER_JTAG_TDO_PIN,
                                PROBER_JTAG_GPIOM_CONTROLLER);
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].FUNC_CTL = IOC_PA05_FUNC_CTL_GPIO_A_05;
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].FUNC_CTL = IOC_PA04_FUNC_CTL_GPIO_A_04;
    HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].PAD_CTL = PROBER_BOARD_JTAG_TDO_PAD_CTL;
    HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_ACTIVE;
    if (hz >= 20000000U) {
        HPM_IOC->PAD[PROBER_JTAG_TCK_PAD].PAD_CTL &= ~IOC_PAD_PAD_CTL_SR_MASK;
    }
    if (hz == 30000000U) {
        HPM_IOC->PAD[PROBER_JTAG_TDO_PAD].PAD_CTL &= ~IOC_PAD_PAD_CTL_HYS_MASK;
    }
    FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI;
    FGPIO_DEBUG_OE.SET = FGPIO_JTAG_TDI;
    fgpio_irq_restore(irq);
    return true;
}

void probex_wire_arm_jtag_stop(void)
{
    if (probex_wire_arm_jtag_active()) {
        FGPIO_DEBUG_OE.CLEAR = FGPIO_JTAG_TDI;
        HPM_IOC->PAD[PROBER_JTAG_TDI_PAD].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_IDLE;
        fgpio_debug_stop(fgpio_debug_jtag);
    }
}

bool probex_wire_arm_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t count)
{
    return fgpio_jtag_execute(cycles, tdo, count, fgpio_debug_jtag);
}

#ifdef PROBEX_ARM_FAST_IR
bool probex_arm_jtag_fast_ir_available(void)
{
    return probex_wire_arm_jtag_active() && g_fgpio_debug_ticks <= 45U;
}

/* The checked clock driver starts with both lines high. Enter Shift-IR,
 * shift DPACC or APACC followed by five BYPASS bits, then return to Idle. */
bool probex_arm_jtag_fast_ir(unsigned bits)
{
    const uint8_t masks[16] = {
        [0] = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA,
        [1] = FGPIO_DEBUG_DATA, [3] = FGPIO_DEBUG_DATA,
        [5] = (bits & 1U) ? FGPIO_JTAG_TDI : 0U,
        [6] = (bits & 1U) ? 0U : FGPIO_JTAG_TDI,
        [7] = FGPIO_JTAG_TDI, [8] = FGPIO_JTAG_TDI,
        [13] = FGPIO_DEBUG_DATA, [14] = FGPIO_JTAG_TDI, [15] = FGPIO_DEBUG_DATA,
    };
    uint32_t samples[17];
    return fgpio_jtag_clock_checked(masks, samples, 16U, g_fgpio_debug_ticks, fgpio_debug_jtag);
}
#endif

static PROBER_DEBUG_RAMFUNC bool fgpio_arm_jtag_scan_frame(uint64_t request, unsigned width, bool capture, uint64_t *response)
{
    const unsigned count = width + 9U;
    union {
        uint8_t bytes[48];
        uint32_t words[12];
    } masks;
    uint32_t samples[46];
    static uint64_t cached_request;
    static unsigned cached_width;
    static uint8_t cached_masks[48];
    const uint8_t *wire = cached_masks;
    if (request > 7U || request != cached_request || width != cached_width) {
        const uint64_t tdi = (request << 3U) ^ ((request << 4U) | 1U);
        uint32_t low = (uint32_t)tdi;
        uint32_t high = tdi >> 32U;
        const unsigned shift = PROBER_JTAG_TMS_PIN - PROBER_JTAG_TDI_PIN;
        for (unsigned i = 0; i < 8U; ++i, low >>= 4U) {
            masks.words[i] = g_fgpio_swd_mask4[low & 15U] >> shift;
        }
        for (unsigned i = 8U; i < 12U; ++i, high >>= 4U) {
            masks.words[i] = g_fgpio_swd_mask4[high & 15U] >> shift;
        }
        masks.bytes[1] |= FGPIO_DEBUG_DATA;
        masks.bytes[width + 2U] |= FGPIO_DEBUG_DATA;
        masks.bytes[width + 4U] |= FGPIO_DEBUG_DATA;
        if (request <= 7U) {
            memcpy(cached_masks, masks.bytes, sizeof(cached_masks));
            cached_request = request;
            cached_width = width;
        } else {
            wire = masks.bytes;
        }
    }
    if (!fgpio_jtag_clock_checked(wire, samples, count, g_fgpio_debug_ticks, fgpio_debug_jtag)) {
        return false;
    }
    const uint32_t *p = samples + 4U;
    const uint32_t ack = ((p[0] & FGPIO_JTAG_TDO) >> 4U) |
                         ((p[1] & FGPIO_JTAG_TDO) >> 3U) |
                         ((p[2] & FGPIO_JTAG_TDO) >> 2U);
    uint32_t value = 0;
    if (capture) {
        p += 3U;
        for (unsigned bit = 0; bit < 32U; bit += 4U, p += 4U) {
            const uint32_t packed = ((p[0] & FGPIO_JTAG_TDO) >> 4U) |
                ((p[1] & FGPIO_JTAG_TDO) >> 3U) | ((p[2] & FGPIO_JTAG_TDO) >> 2U) |
                ((p[3] & FGPIO_JTAG_TDO) >> 1U);
            value |= packed << bit;
        }
    }
    *response = ((uint64_t)value << 3U) | ack;
    return true;
}

bool probex_arm_jtag_scan(uint64_t request, bool bypass, bool capture, uint64_t *response)
{
    return probex_wire_arm_jtag_active() && fgpio_arm_jtag_scan_frame(request, bypass ? 36U : 35U, capture, response);
}

/* Toggle TMS to enter Shift-DR, then send the three DRW request bits. */
static uint8_t s_arm_jtag_prefix[][6] = {
    {FGPIO_DEBUG_DATA, FGPIO_DEBUG_DATA, 0U, FGPIO_JTAG_TDI, 0U, 0U},
    {FGPIO_DEBUG_DATA, FGPIO_DEBUG_DATA, 0U, 0U, FGPIO_JTAG_TDI, 0U},
};

typedef struct {
    const uint8_t *prefix;
    unsigned idle;
    unsigned tms_first;
    unsigned tms_second;
    unsigned step;
} arm_drw_schedule_t;

typedef unsigned (*arm_drw_kernel_t)(const uint32_t *, uint16_t *, unsigned,
                                      const arm_drw_schedule_t *, uint32_t);

_Static_assert(offsetof(arm_drw_schedule_t, prefix) == 0U &&
               offsetof(arm_drw_schedule_t, idle) == 4U &&
               offsetof(arm_drw_schedule_t, tms_first) == 8U &&
               offsetof(arm_drw_schedule_t, tms_second) == 12U &&
               offsetof(arm_drw_schedule_t, step) == 16U,
               "Arm DRW assembly schedule layout");

#define ARM_DRW_KERNEL(mhz, half, odd) \
    unsigned arm_drw_##half(const uint32_t *in, uint16_t *out, unsigned frames, \
                            const arm_drw_schedule_t *schedule, uint32_t ticks);
LITE_DEBUG_SHORT_PHASE_CLOCKS(ARM_DRW_KERNEL)
ARM_DRW_KERNEL(0, 0, 0)
#undef ARM_DRW_KERNEL

#define ARM_JTAG_BATCH_WORDS 32U

unsigned probex_wire_arm_jtag_mem_batch(bool bypass, unsigned words, const uint8_t *write, uint8_t *read,
                                 unsigned extra_idle, uint8_t *ack)
{
    const unsigned half = g_fgpio_debug_ticks;
    if (half * 2U * (45U + extra_idle) > fgpio_slice_cycles(PROBER_BOARD_CPU_CLOCK_HZ)) {
        for (unsigned i = 0U; i < words; ++i) {
            const uint64_t request = write ? ((uint64_t)probex_load_le32(write + 4U * i) << 3U) | 6U : 7U;
            uint64_t response;
            if (!fgpio_arm_jtag_scan_frame(request, bypass ? 36U : 35U, read != NULL, &response)) {
                *ack = 0U;
                return i;
            }
            if (extra_idle != 0U && !probex_board_jtag_repeat(false, false, extra_idle, half, 0U)) {
                *ack = 0U;
                return i;
            }
            *ack = (uint8_t)(response & 7U);
            if (*ack != 2U) {
                return i;
            }
            if (read && i != 0U) {
                probex_store_le32(read + 4U * (i - 1U), (uint32_t)(response >> 3U));
            }
        }
        return words;
    }
    arm_drw_kernel_t clock_frames = arm_drw_0;
    switch (half) {
#define ARM_DRW_SELECT(mhz, half, odd) case half: clock_frames = arm_drw_##half; break;
    LITE_DEBUG_SHORT_PHASE_CLOCKS(ARM_DRW_SELECT)
#undef ARM_DRW_SELECT
    default:
        break;
    }
    /* The high-speed AP needs extra Run-Test/Idle clocks between scans. */
    const unsigned margin = half == 6U ? 8U : half == 7U ? 4U : 0U;
    const unsigned clocks = (bypass ? 45U : 44U) + margin + extra_idle;
    const arm_drw_schedule_t schedule = {
        .prefix = s_arm_jtag_prefix[write != NULL],
        .idle = clocks - 41U,
        .tms_first = bypass ? 0U : FGPIO_DEBUG_DATA,
        .tms_second = bypass ? FGPIO_DEBUG_DATA : 0U,
        .step = write ? sizeof(uint32_t) : 0U,
    };
    const unsigned cycles = half * 2U * clocks + 40U;
    const unsigned limit = MAX(1U, MIN(ARM_JTAG_BATCH_WORDS, fgpio_slice_cycles(PROBER_BOARD_CPU_CLOCK_HZ) / cycles));
    const bool aligned = ((uintptr_t)write & 3U) == 0U;
    const uint32_t zero = 0U;
    for (unsigned base = 0; base < words;) {
        const unsigned count = MIN(words - base, limit);
        uint32_t staged[ARM_JTAG_BATCH_WORDS];
        uint32_t captured[ARM_JTAG_BATCH_WORDS];
        const uint32_t *data = &zero;
        if (write) {
            data = (const uint32_t *)(write + 4U * base);
            if (!aligned) {
                probex_memcpy(staged, write + 4U * base, 4U * count);
                data = staged;
            }
        }

        const uint32_t irq = fgpio_irq_mask();
        if (!probex_wire_arm_jtag_active() || probex_usb_protocol_reset_pending()) {
            fgpio_irq_restore(irq);
            *ack = 0U;
            return base;
        }
        FGPIO_DEBUG_DO.CLEAR = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        const unsigned result = clock_frames(data, (uint16_t *)captured, count, &schedule, half);
        FGPIO_DEBUG_DO.SET = FGPIO_JTAG_TDI | FGPIO_DEBUG_DATA;
        fgpio_irq_restore(irq);

        const unsigned accepted = count - (result >> 3U);
        if (read) {
            /* The first scan of each TAR window returns the TAR ACK.
             * The next TAR write or RDBUFF supplies the final word. */
            const unsigned skip = base == 0U;
            if (accepted > skip)
                probex_memcpy(read + 4U * (base + skip - 1U), captured + skip, 4U * (accepted - skip));
        }
        base += accepted;
        if (accepted != count) {
            *ack = result & 7U;
            return base;
        }
    }
    return words;
}
