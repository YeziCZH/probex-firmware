/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_pal.h"

#include "board.h"
#ifdef PROBEX_AKALINK_LITE
#include "board_pins.h"
#endif
#include "board_hal.h"
#include "hpm_board_hw.h"
#include "hpm_clock_drv.h"
#include "hpm_csr_drv.h"
#include "hpm_ewdg_drv.h"
#include "hpm_mchtmr_drv.h"
#include "hpm_otp_drv.h"
#include "hpm_otp_table.h"
#include "hpm_paced_timer.h"
#include "hpm_ppor_drv.h"
#include "hpm_usb_drv.h"
#include "probex_isr_context.h"
#include "probex_usb.h"
#include "probex_watchdog.h"
#include "usbd_core.h"

void probex_hpm_usb_irq(void);

static uint32_t s_watchdog_refresh_interval;
static uint32_t s_watchdog_last_refresh;
static bool s_sampling_irq_active;
#ifdef PROBEX_MIE_LATENCY_AUDIT
static volatile uint32_t s_active_irq_lock_peak_cycles;
static volatile uint32_t s_active_irq_lock_samples;
static volatile uint32_t s_idle_irq_lock_peak_cycles;
static volatile uint32_t s_idle_irq_lock_samples;

static __attribute__((noinline)) void record_irq_lock(bool active, uint32_t elapsed)
{
    volatile uint32_t *peak_ptr = active ? &s_active_irq_lock_peak_cycles : &s_idle_irq_lock_peak_cycles;
    volatile uint32_t *samples_ptr = active ? &s_active_irq_lock_samples : &s_idle_irq_lock_samples;
    uint32_t peak = __atomic_load_n(peak_ptr, __ATOMIC_RELAXED);
    while (elapsed > peak &&
           !__atomic_compare_exchange_n(peak_ptr, &peak, elapsed, false,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
    (void)__atomic_fetch_add(samples_ptr, 1U, __ATOMIC_RELAXED);
}

void probex_pal_irq_lock_audit_read(uint32_t *active_peak_cycles, uint32_t *active_samples,
                                    uint32_t *idle_peak_cycles, uint32_t *idle_samples)
{
    if (active_peak_cycles != NULL)
        *active_peak_cycles = __atomic_load_n(&s_active_irq_lock_peak_cycles, __ATOMIC_RELAXED);
    if (active_samples != NULL)
        *active_samples = __atomic_load_n(&s_active_irq_lock_samples, __ATOMIC_RELAXED);
    if (idle_peak_cycles != NULL)
        *idle_peak_cycles = __atomic_load_n(&s_idle_irq_lock_peak_cycles, __ATOMIC_RELAXED);
    if (idle_samples != NULL)
        *idle_samples = __atomic_load_n(&s_idle_irq_lock_samples, __ATOMIC_RELAXED);
}
#endif

void probex_hpm_set_sampling_irq_active(bool active)
{
    s_sampling_irq_active = active;
    if (!active)
        probex_hpm_usb_set_deferred(false);
}

bool probex_hpm_sampling_irq_active(void)
{
    return s_sampling_irq_active;
}

void probex_pal_delay_us(uint32_t delay_us)
{
    clock_cpu_delay_us(delay_us);
}

uint32_t probex_pal_cycles_hz(void)
{
#ifdef PROBEX_AKALINK_LITE
    return PROBER_BOARD_CPU_CLOCK_HZ;
#else
    return clock_get_frequency(clock_cpu0);
#endif
}

#ifdef PROBEX_PAL_HAS_TIMER_LOW
PROBER_DEBUG_RAMFUNC
uint32_t probex_pal_timer_low(void)
{
    const volatile uint32_t *const timer = (const volatile uint32_t *)&HPM_MCHTMR->MTIME;
    return timer[0];
}
#endif

PROBER_DEBUG_RAMFUNC
uint64_t probex_pal_timer_ticks(void)
{
    const volatile uint32_t *const timer = (const volatile uint32_t *)&HPM_MCHTMR->MTIME;
    uint32_t high;
    uint32_t low;
    do {
        high = timer[1];
        low = timer[0];
    } while (high != timer[1]);
    return ((uint64_t)high << 32U) | low;
}

uint32_t probex_pal_timer_hz(void)
{
    return clock_get_frequency(clock_mchtmr0);
}

uint32_t probex_pal_take_reset_flags(void)
{
    const uint32_t flags = HPM_PPOR->RESET_FLAG;
    /* Write-one-to-clear so the next boot reports only subsequent resets. */
    HPM_PPOR->RESET_FLAG = flags;
    return flags;
}

bool probex_pal_fault_read(uint32_t *cause, uint32_t *pc, uint32_t *value, bool clear)
{
    const bool present = HPM_PGPR1->PMIC_GPR12 == PROBER_FAULT_RECORD_MAGIC;
    if (present) {
        if (cause != NULL) {
            *cause = HPM_PGPR1->PMIC_GPR13;
        }
        if (pc != NULL) {
            *pc = HPM_PGPR1->PMIC_GPR14;
        }
        if (value != NULL) {
            *value = HPM_PGPR1->PMIC_GPR15;
        }
        if (clear) {
            HPM_PGPR1->PMIC_GPR12 = 0U;
            HPM_PGPR1->PMIC_GPR13 = 0U;
            HPM_PGPR1->PMIC_GPR14 = 0U;
            HPM_PGPR1->PMIC_GPR15 = 0U;
        }
    }
    return present;
}

void probex_pal_fault_write(uint32_t cause, uint32_t pc, uint32_t value)
{
    HPM_PGPR1->PMIC_GPR12 = 0U;
    HPM_PGPR1->PMIC_GPR13 = cause;
    HPM_PGPR1->PMIC_GPR14 = pc;
    HPM_PGPR1->PMIC_GPR15 = value;
    HPM_PGPR1->PMIC_GPR12 = PROBER_FAULT_RECORD_MAGIC;
}

static bool read_otp_words(uint32_t index, uint32_t *words, size_t count)
{
    uint32_t any_set = 0U;
    uint32_t all_set = UINT32_MAX;
    for (size_t i = 0U; i < count; ++i) {
        const uint32_t word = otp_read_from_shadow(index + (uint32_t)i);
        words[i] = word;
        any_set |= word;
        all_set &= word;
    }
    return (any_set != 0U) && (all_set != UINT32_MAX);
}

size_t probex_pal_read_uid_words(uint32_t *words, size_t max_words)
{
    const size_t uid_words = OTP_TABLE_UUID_BIT_LENGTH / 32U;
    if ((words == NULL) || (max_words < uid_words)) {
        return 0U;
    }
    if (read_otp_words(OTP_SOC_UUID_IDX, words, uid_words) ||
        read_otp_words(OTP_TABLE_DIE_TRACE_OFFSET, words, uid_words)) {
        return uid_words;
    }
    return 0U;
}

_Noreturn void probex_pal_fatal_reset(uint32_t cause, uint32_t pc, uint32_t value)
{
    (void)probex_pal_irq_lock();
    probex_board_debug_pins_emergency_disable();
    probex_pal_fault_write(cause, pc, value);
    ppor_sw_reset(HPM_PPOR, 1000U);
    for (;;) {
        __asm__ volatile("wfi");
    }
}

long exception_handler(long cause, long epc)
{
    probex_pal_fatal_reset((uint32_t)cause, (uint32_t)epc, read_csr(CSR_MTVAL));
}

void probex_pal_watchdog_start(void)
{
    ewdg_config_t config;
    clock_add_to_group(clock_watchdog0, 0U);
    ewdg_get_default_config(HPM_EWDG0, &config);
    config.enable_watchdog = true;
    config.ctrl_config.use_lowlevel_timeout = false;
    config.ctrl_config.timeout_reset_us = 8000000U;
    config.cnt_src_freq = 32768U;
    config.int_rst_config.enable_timeout_reset = true;
    s_watchdog_refresh_interval = clock_get_frequency(clock_mchtmr0) / 10U;
    if (ewdg_init(HPM_EWDG0, &config) != status_success) {
        probex_fatal_reset(UINT32_C(0x101), 0U, 0U);
    }
    s_watchdog_last_refresh = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
}

void probex_pal_watchdog_kick(void)
{
    const uint32_t now = (uint32_t)mchtmr_get_count(HPM_MCHTMR);
    if ((now - s_watchdog_last_refresh) >= s_watchdog_refresh_interval) {
        (void)ewdg_refresh(HPM_EWDG0);
        s_watchdog_last_refresh = now;
    }
}

PROBEX_DECLARE_ISR_M(CONFIG_HPM_USBD_IRQn, probex_hpm_usb_isr)
void probex_hpm_usb_isr(void)
{
    probex_hpm_usb_irq();
}

void probex_pal_usb_hw_init(uint8_t busid, uintptr_t *reg_base)
{
    (void)busid;
    board_init_usb((USB_Type *)CONFIG_HPM_USBD_BASE);
    intc_set_irq_priority(CONFIG_HPM_USBD_IRQn, 2);
    if (reg_base != NULL) {
        *reg_base = CONFIG_HPM_USBD_BASE;
    }
}

PROBER_DEBUG_RAMFUNC
uint32_t probex_hpm_mask_irq(uint32_t irq)
{
    /* Keep a source from being vectored as its PLIC priority is cleared.
     * The caller's critical section begins after machine IRQs are restored. */
    const uint32_t state = probex_pal_irq_lock();
#ifdef PROBEX_MIE_LATENCY_AUDIT
    const bool active = s_sampling_irq_active && hpm_paced_timer_is_running(HPM_PACED_TIMER_0);
    const uint32_t started = read_csr(CSR_MCYCLE);
#endif
    volatile uint32_t *priority = (volatile uint32_t *)(HPM_PLIC_BASE +
        HPM_PLIC_PRIORITY_OFFSET + ((irq - 1U) << HPM_PLIC_PRIORITY_SHIFT_PER_SOURCE));
    const uint32_t previous = *priority;
    *priority = 0U;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
#ifdef PROBEX_MIE_LATENCY_AUDIT
    const uint32_t elapsed = read_csr(CSR_MCYCLE) - started;
#endif
    probex_pal_irq_unlock(state);
#ifdef PROBEX_MIE_LATENCY_AUDIT
    record_irq_lock(active, elapsed);
#endif
    return previous;
}

PROBER_DEBUG_RAMFUNC
uint32_t probex_pal_usb_irq_lock(void)
{
    /* Let GPTMR post sample events while foreground changes USB state. */
    return probex_hpm_mask_irq(CONFIG_HPM_USBD_IRQn);
}

PROBER_DEBUG_RAMFUNC
void probex_pal_usb_irq_unlock(uint32_t state)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    intc_set_irq_priority(CONFIG_HPM_USBD_IRQn, state);
}

static uint32_t hpm_usb_deadline_after_ms(uint32_t milliseconds)
{
    uint32_t ticks_per_ms = clock_get_frequency(clock_mchtmr0) / 1000U;
    if (ticks_per_ms == 0U) {
        ticks_per_ms = 24000U;
    }
    const uint32_t ticks = (milliseconds > (0x7FFFFFFFU / ticks_per_ms)) ? 0x7FFFFFFFU : (ticks_per_ms * milliseconds);
    const uint32_t deadline = (uint32_t)mchtmr_get_count(HPM_MCHTMR) + ticks;
    return (deadline == 0U) ? 1U : deadline;
}

static void hpm_disable_noncontrol_endpoints(USB_Type *regs)
{
    for (uint32_t ep = 1U; ep < USB_SOC_DCD_MAX_ENDPOINT_COUNT; ++ep) {
        regs->ENDPTCTRL[ep] = USB_ENDPTCTRL_TXT_SET(usb_xfer_bulk) | USB_ENDPTCTRL_RXT_SET(usb_xfer_bulk);
    }
}

static void hpm_quiesce_usb_endpoints(USB_Type *regs, uint32_t mask)
{
    const uint32_t deadline = hpm_usb_deadline_after_ms(1U);
    while ((regs->ENDPTPRIME & mask) != 0U) {
        if ((int32_t)((uint32_t)mchtmr_get_count(HPM_MCHTMR) - deadline) >= 0) {
            probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, regs->ENDPTPRIME & mask);
        }
    }
    uint32_t endpoints = mask;
    do {
        if ((int32_t)((uint32_t)mchtmr_get_count(HPM_MCHTMR) - deadline) >= 0) {
            probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, endpoints);
        }
        regs->ENDPTFLUSH = endpoints;
        while ((regs->ENDPTFLUSH & mask) != 0U) {
            if ((int32_t)((uint32_t)mchtmr_get_count(HPM_MCHTMR) - deadline) >= 0) {
                probex_fatal_reset(PROBER_FAULT_USB_DMA_TIMEOUT, 0U, regs->ENDPTFLUSH & mask);
            }
        }
        endpoints = regs->ENDPTSTAT & mask;
    } while (endpoints != 0U);
    regs->ENDPTCOMPLETE = mask;
}

void __wrap_usb_dcd_bus_reset(USB_Type *regs, uint16_t ep0_max_packet_size)
{
    /* The SDK reuses descriptor memory after this call. Wait for DMA to stop. */
    (void)ep0_max_packet_size;
    hpm_disable_noncontrol_endpoints(regs);
    regs->ENDPTNAK = regs->ENDPTNAK;
    regs->ENDPTNAKEN = 0U;
    regs->USBSTS = regs->USBSTS;
    regs->ENDPTSETUPSTAT = regs->ENDPTSETUPSTAT;
    regs->ENDPTCOMPLETE = regs->ENDPTCOMPLETE;
    hpm_quiesce_usb_endpoints(regs, UINT32_MAX);
    probex_usb_on_hw_bus_reset();
}

void __real_usbd_event_ep0_setup_complete_handler(uint8_t busid, uint8_t *setup);

void __wrap_usbd_event_ep0_setup_complete_handler(uint8_t busid, uint8_t *setup)
{
    bool need_quiesce = false;
    if (!probex_usb_on_ep0_setup_precheck(busid, setup, &need_quiesce)) {
        return;
    }
    if (need_quiesce) {
        USB_Type *regs = (USB_Type *)g_usbdev_bus[busid].reg_base;
        const uint32_t noncontrol = UINT32_MAX & ~((1UL << 16U) | 1UL);
        hpm_disable_noncontrol_endpoints(regs);
        regs->ENDPTNAKEN &= ~noncontrol;
        regs->ENDPTNAK = noncontrol;
        hpm_quiesce_usb_endpoints(regs, noncontrol);
        probex_usb_on_hw_bus_reset();
    }
    __real_usbd_event_ep0_setup_complete_handler(busid, setup);
}
