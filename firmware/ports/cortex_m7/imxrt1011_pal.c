/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_pal.h"

#include <stdint.h>

#include "board_hal.h"
#include "imxrt1011_regs.h"
#include "probex_watchdog.h"

static uint32_t s_dwt_last_lo;
static uint32_t s_dwt_hi;
static uint32_t s_gpt_last_lo;
static uint32_t s_gpt_hi;
static uint32_t s_wdog_last_kick_ticks;

static inline uintptr_t cacheline_floor(uintptr_t addr)
{
    return addr & ~(uintptr_t)(CM7_DCACHE_LINE_BYTES - 1U);
}

void probex_cm7_dcache_clean(uintptr_t addr, size_t size)
{
    if ((size == 0U) || ((CM7_SCB_CCR & CM7_SCB_CCR_DC) == 0U)) {
        return;
    }
    const uintptr_t end = addr + size;
    uintptr_t line = cacheline_floor(addr);
    __asm__ volatile("dsb" ::: "memory");
    while (line < end) {
        CM7_SCB_DCCMVAC = (uint32_t)line;
        line += CM7_DCACHE_LINE_BYTES;
    }
    __asm__ volatile("dsb\n\tisb" ::: "memory");
}

void probex_cm7_dcache_invalidate(uintptr_t addr, size_t size)
{
    if ((size == 0U) || ((CM7_SCB_CCR & CM7_SCB_CCR_DC) == 0U)) {
        return;
    }
    const uintptr_t end = addr + size;
    uintptr_t line = cacheline_floor(addr);
    __asm__ volatile("dsb" ::: "memory");
    while (line < end) {
        CM7_SCB_DCIMVAC = (uint32_t)line;
        line += CM7_DCACHE_LINE_BYTES;
    }
    __asm__ volatile("dsb\n\tisb" ::: "memory");
}

void probex_cm7_dcache_clean_invalidate(uintptr_t addr, size_t size)
{
    if ((size == 0U) || ((CM7_SCB_CCR & CM7_SCB_CCR_DC) == 0U)) {
        return;
    }
    const uintptr_t end = addr + size;
    uintptr_t line = cacheline_floor(addr);
    __asm__ volatile("dsb" ::: "memory");
    while (line < end) {
        CM7_SCB_DCCIMVAC = (uint32_t)line;
        line += CM7_DCACHE_LINE_BYTES;
    }
    __asm__ volatile("dsb\n\tisb" ::: "memory");
}

void usb_dcache_clean(uintptr_t addr, size_t size)
{
    probex_cm7_dcache_clean(addr, size);
}

void usb_dcache_invalidate(uintptr_t addr, size_t size)
{
    probex_cm7_dcache_invalidate(addr, size);
}

void usb_dcache_flush(uintptr_t addr, size_t size)
{
    probex_cm7_dcache_clean_invalidate(addr, size);
}

/*
 * Configure Cortex-M7 L1 caches, MPU Non-Cacheable OCRAM window (0x20200000,
 * 64 KiB), DWT CYCCNT, and GPT1 24 MHz monotonic reference counter.
 */
void imxrt1011_cortex_m7_init(void)
{
    /* Enable FlexRAM configuration (32 KiB ITCM + 32 KiB DTCM + 64 KiB OCRAM). */
    IMXRT_IOMUXC_GPR17 = IMXRT_FLEXRAM_BANK_CFG;
    IMXRT_IOMUXC_GPR16 |= (1UL << 2);

    /* Program MPU region 0: 0x20200000..0x2020FFFF Shareable Non-Cacheable Normal. */
    CM7_MPU_CTRL = 0U;
    CM7_MPU_RNR = 0U;
    CM7_MPU_RBAR = 0x20200000UL;
    /* ENABLE | SIZE=64K (15 << 1) | AP=RW (3 << 24) | TEX=001 | S=1 | C=0 | B=0 | XN=1 */
    CM7_MPU_RASR = (1UL << 0) | (15UL << 1) | (3UL << 24) | (1UL << 19) | (1UL << 18) | (1UL << 28);
    /* PRIVDEFENA | ENABLE: keep default memory map for remaining regions. */
    CM7_MPU_CTRL = (1UL << 2) | (1UL << 0);
    __asm__ volatile("dsb\n\tisb" ::: "memory");

    /* Invalidate and enable L1 I-Cache; invalidate/enable D-Cache if inactive. */
    CM7_SCB_ICIALLU = 0U;
    __asm__ volatile("dsb\n\tisb" ::: "memory");
    CM7_SCB_CCR |= CM7_SCB_CCR_IC | CM7_SCB_CCR_DC;
    __asm__ volatile("dsb\n\tisb" ::: "memory");

    /* Enable DWT CYCCNT @ 500 MHz for cycle-accurate wire timings. */
    CM7_COREDEBUG_DEMCR |= CM7_DEMCR_TRCENA;
    CM7_DWT_LAR = 0xC5ACCE55UL;
    CM7_DWT_CYCCNT = 0U;
    CM7_DWT_CTRL |= CM7_DWT_CTRL_CYCCNTENA;
    s_dwt_last_lo = 0U;
    s_dwt_hi = 0U;

    /* Ungate GPT1 (CCM_CCGR1 CG10..11) and run free-running 24 MHz OSC counter. */
    IMXRT_CCM_CCGR1 |= (3UL << 20);
    IMXRT_GPT1_CR = IMXRT_GPT1_CR_SWR;
    while ((IMXRT_GPT1_CR & IMXRT_GPT1_CR_SWR) != 0U) {
    }
    IMXRT_GPT1_PR = 0U;
    IMXRT_GPT1_CR = IMXRT_GPT1_CR_EN | IMXRT_GPT1_CR_CLKSRC_24M | IMXRT_GPT1_CR_FRR | IMXRT_GPT1_CR_24MEN;
    s_gpt_last_lo = IMXRT_GPT1_CNT;
    s_gpt_hi = 0U;
}

uint64_t probex_cm7_dwt_cycles64_now(void)
{
    const uint32_t state = probex_pal_irq_lock();
    const uint32_t now = CM7_DWT_CYCCNT;
    if (now < s_dwt_last_lo) {
        ++s_dwt_hi;
    }
    s_dwt_last_lo = now;
    const uint64_t full = ((uint64_t)s_dwt_hi << 32U) | (uint64_t)now;
    probex_pal_irq_unlock(state);
    return full;
}

void probex_pal_delay_us(uint32_t delay_us)
{
    if (delay_us == 0U) {
        return;
    }
    const uint64_t ticks = ((uint64_t)delay_us * (uint64_t)IMXRT1011_CORE_CLK_HZ + 999999ULL) / 1000000ULL;
    const uint64_t start = probex_pal_cycles_now();
    while ((probex_pal_cycles_now() - start) < ticks) {
    }
}

uint32_t probex_pal_cycles_hz(void)
{
    return IMXRT1011_CORE_CLK_HZ;
}

uint64_t probex_pal_timer_ticks(void)
{
    const uint32_t state = probex_pal_irq_lock();
    const uint32_t now = IMXRT_GPT1_CNT;
    if (now < s_gpt_last_lo) {
        ++s_gpt_hi;
    }
    s_gpt_last_lo = now;
    const uint64_t full = ((uint64_t)s_gpt_hi << 32U) | (uint64_t)now;
    probex_pal_irq_unlock(state);
    return full;
}

uint32_t probex_pal_timer_hz(void)
{
    return IMXRT_GPT1_OSC_HZ;
}

uint32_t probex_pal_take_reset_flags(void)
{
    const uint32_t flags = IMXRT_SRC_SRSR;
    /* Write-one-to-clear so the next boot reports only subsequent reset events. */
    IMXRT_SRC_SRSR = flags;
    return flags;
}

bool probex_pal_fault_read(uint32_t *cause, uint32_t *pc, uint32_t *value, bool clear)
{
    const bool present = (IMXRT_SNVS_LPGPR(0) == PROBER_FAULT_RECORD_MAGIC);
    if (present) {
        if (cause != NULL) {
            *cause = IMXRT_SNVS_LPGPR(1);
        }
        if (pc != NULL) {
            *pc = IMXRT_SNVS_LPGPR(2);
        }
        if (value != NULL) {
            *value = IMXRT_SNVS_LPGPR(3);
        }
        if (clear) {
            IMXRT_SNVS_LPGPR(0) = 0U;
            IMXRT_SNVS_LPGPR(1) = 0U;
            IMXRT_SNVS_LPGPR(2) = 0U;
            IMXRT_SNVS_LPGPR(3) = 0U;
        }
    }
    return present;
}

void probex_pal_fault_write(uint32_t cause, uint32_t pc, uint32_t value)
{
    IMXRT_SNVS_LPGPR(0) = 0U;
    IMXRT_SNVS_LPGPR(1) = cause;
    IMXRT_SNVS_LPGPR(2) = pc;
    IMXRT_SNVS_LPGPR(3) = value;
    IMXRT_SNVS_LPGPR(0) = PROBER_FAULT_RECORD_MAGIC;
}

size_t probex_pal_read_uid_words(uint32_t *words, size_t max_words)
{
    if ((words == NULL) || (max_words < 2U)) {
        return 0U;
    }
    /* Ungate OCOTP (CCM_CCGR2 CG6) before reading Unique ID fuses CFG0/CFG1. */
    IMXRT_REG32(0x400FC070UL) |= (3UL << 12);
    const uint32_t w0 = IMXRT_OCOTP_CFG0;
    const uint32_t w1 = IMXRT_OCOTP_CFG1;
    if (((w0 | w1) == 0U) || ((w0 & w1) == UINT32_MAX)) {
        return 0U;
    }
    words[0] = w0;
    words[1] = w1;
    return 2U;
}

void probex_pal_watchdog_start(void)
{
    /* Ungate WDOG1 (CCM_CCGR3 CG8) and arm 2 s hardware watchdog timeout. */
    IMXRT_REG32(0x400FC074UL) |= (3UL << 16);
    IMXRT_WDOG1_WCR = (uint16_t)(IMXRT_WDOG1_WT_2S | IMXRT_WDOG1_WCR_WDW | IMXRT_WDOG1_WCR_WDE);
    IMXRT_WDOG1_WSR = 0x5555U;
    IMXRT_WDOG1_WSR = 0xAAAAU;
    s_wdog_last_kick_ticks = (uint32_t)probex_pal_timer_ticks();
}

void probex_pal_watchdog_kick(void)
{
    const uint32_t now = (uint32_t)probex_pal_timer_ticks();
    if ((now - s_wdog_last_kick_ticks) >= (IMXRT_GPT1_OSC_HZ / 10UL)) {
        IMXRT_WDOG1_WSR = 0x5555U;
        IMXRT_WDOG1_WSR = 0xAAAAU;
        s_wdog_last_kick_ticks = now;
    }
}

void probex_pal_usb_hw_init(uint8_t busid, uintptr_t *reg_base)
{
    (void)busid;
    imxrt1011_cortex_m7_init();

    /* Enable USB_OTG1 (CCM_CCGR6 CG0) and bring up USB1 480 MHz PLL & PHY. */
    IMXRT_CCM_CCGR6 |= (3UL << 0);
    IMXRT_ANALOG_PLL_USB1 = (1UL << 13) | (1UL << 12) | (1UL << 6); /* ENABLE | POWER | EN_USB_CLKS */
    while ((IMXRT_ANALOG_PLL_USB1 & (1UL << 31)) == 0U) {
    }
    IMXRT_USBPHY1_CTRL_SET = (1UL << 31); /* SFTRST */
    IMXRT_USBPHY1_CTRL_CLR = (1UL << 31) | (1UL << 30);
    IMXRT_USBPHY1_PWD = 0U;
    IMXRT_USBPHY1_CTRL_SET = (1UL << 14) | (1UL << 15); /* ENUTMILEVEL2/3 */

    if (reg_base != NULL) {
        *reg_base = (uintptr_t)IMXRT_USB_OTG1_BASE;
    }
}

_Noreturn void probex_pal_fatal_reset(uint32_t cause, uint32_t pc, uint32_t value)
{
    (void)probex_pal_irq_lock();
    probex_board_debug_pins_emergency_disable();
    probex_pal_fault_write(cause, pc, value);
    __asm__ volatile("dsb" ::: "memory");
    CM7_SCB_AIRCR = CM7_SCB_AIRCR_VECTKEY | CM7_SCB_AIRCR_SYSRESET;
    for (;;) {
        __asm__ volatile("wfi");
    }
}
