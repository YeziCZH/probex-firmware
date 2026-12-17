/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hpm_paced_timer.h"

#include <stddef.h>

#include "board.h"
#include "hpm_clock_drv.h"
#include "hpm_gptmr_drv.h"
#include "probex_isr_context.h"
#include "probex_layout.h"

enum { channel = 0U, tick = GPTMR_CH_RLD_IRQ_MASK(channel) };

typedef struct {
    GPTMR_Type *regs;
    clock_name_t clock;
    uint32_t irq;
    hpm_paced_tick_fn_t callback;
    void *ctx;
} paced_timer_t;

static paced_timer_t s_timers[] = {
    [HPM_PACED_TIMER_0] = {HPM_GPTMR0, clock_gptmr0, IRQn_GPTMR0, NULL, NULL},
#ifdef PROBEX_LITE_FGPIO_PACED
    [HPM_PACED_TIMER_1] = {HPM_GPTMR1, clock_gptmr1, IRQn_GPTMR1, NULL, NULL},
#endif
};

static inline __attribute__((always_inline)) void dispatch_tick(paced_timer_t *timer)
{
    if (!gptmr_check_status(timer->regs, tick))
        return;
    gptmr_clear_status(timer->regs, tick);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (timer->callback != NULL)
        timer->callback(timer->ctx);
}

PROBEX_DECLARE_ISR_M(IRQn_GPTMR0, paced_timer0_irq)
void paced_timer0_irq(void)
{
    dispatch_tick(&s_timers[HPM_PACED_TIMER_0]);
}

#ifdef PROBEX_LITE_FGPIO_PACED
PROBEX_DECLARE_ISR_M(IRQn_GPTMR1, paced_timer1_irq)
void paced_timer1_irq(void)
{
    dispatch_tick(&s_timers[HPM_PACED_TIMER_1]);
}
#endif

bool hpm_paced_timer_prepare(hpm_paced_timer_id_t timer, uint32_t period_us, uint32_t *period_ticks)
{
    paced_timer_t *const port = &s_timers[timer];
    if (port->callback != NULL)
        return false;
    clock_add_to_group(port->clock, 0U);
    const uint64_t ticks = (uint64_t)clock_get_frequency(port->clock) * period_us;
    if (ticks < 1000000U || ticks % 1000000U != 0U || ticks / 1000000U > UINT32_MAX)
        return false;
    gptmr_channel_config_t config;
    gptmr_channel_get_default_config(port->regs, &config);
    config.reload = (uint32_t)(ticks / 1000000U);
    if (gptmr_channel_config(port->regs, channel, &config, false) != status_success)
        return false;
    *period_ticks = config.reload;
    return true;
}

void hpm_paced_timer_start(hpm_paced_timer_id_t timer, hpm_paced_tick_fn_t cb, void *ctx)
{
    paced_timer_t *const port = &s_timers[timer];
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    gptmr_clear_status(port->regs, tick);
    gptmr_channel_reset_count(port->regs, channel);
    port->ctx = ctx;
    port->callback = cb;
    intc_m_enable_irq_with_priority(port->irq, PLIC_INFO_MAX_PRIORITY_GET(HPM_PLIC->INFO));
    gptmr_enable_irq(port->regs, tick);
    gptmr_start_counter(port->regs, channel);
    restore_global_irq(irq);
}

PROBER_DEBUG_RAMFUNC void hpm_paced_timer_stop(hpm_paced_timer_id_t timer)
{
    paced_timer_t *const port = &s_timers[timer];
    const uint32_t irq = disable_global_irq(CSR_MSTATUS_MIE_MASK);
    gptmr_stop_counter(port->regs, channel);
    gptmr_disable_irq(port->regs, tick);
    gptmr_clear_status(port->regs, tick);
    intc_m_disable_irq(port->irq);
    port->callback = NULL;
    restore_global_irq(irq);
}

bool hpm_paced_timer_is_running(hpm_paced_timer_id_t timer)
{
    return s_timers[timer].callback != NULL;
}
