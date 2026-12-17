/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include "probex_sched.h"

static uint32_t cycles = UINT32_MAX - 4U;
static uint32_t runway = 49U;
static unsigned sampled;
static unsigned required_runs;
static unsigned optional_runs;
static uint32_t optional_cycles = 54U;

uint32_t probex_pal_cycles32_now(void)
{
    return cycles;
}

static void sample(bool wait)
{
    assert(wait);
    ++sampled;
    cycles += 2U;
}

static uint32_t available(void)
{
    return runway;
}

static void required(probex_rt_poll_t poll)
{
    assert(poll == sample || poll == NULL);
    ++required_runs;
    cycles += 8U;
}

static void optional(probex_rt_poll_t poll)
{
    assert(poll == sample || poll == NULL);
    ++optional_runs;
    cycles += optional_cycles;
}

int main(void)
{
    const probex_rt_source_t source = {sample, available};
    probex_task_t tasks[] = {{.run = required}, {.run = optional, .wcet_us = 5U}};
    probex_sched_run(tasks, 2U, &source, 10U);
    assert(required_runs == 1U && optional_runs == 0U && sampled == 2U);
    assert(tasks[0].max_observed_cycles == 8U && tasks[1].max_observed_cycles == 0U);

    runway = 50U;
    probex_sched_run(tasks, 2U, &source, 10U);
    assert(optional_runs == 1U && tasks[1].max_observed_cycles == 54U);
    optional_cycles = 40U;
    probex_sched_run(tasks, 2U, &source, 10U);
    /* A previous overrun remains visible, but the declared budget still fits. */
    assert(optional_runs == 2U && tasks[1].max_observed_cycles == 54U);

    probex_sched_run(tasks, 2U, NULL, 10U);
    assert(optional_runs == 3U && required_runs == 4U && sampled == 6U);
    return 0;
}
