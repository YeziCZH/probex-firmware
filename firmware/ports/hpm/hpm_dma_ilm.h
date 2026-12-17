/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_DMA_ILM_H
#define PROBEX_HPM_DMA_ILM_H

#include "hpm_dmav2_drv.h"

/* The CDC TX hot path starts a DMA batch from the preemptible foreground. */
__attribute__((section(".fast.dma_setup_channel")))
hpm_stat_t dma_setup_channel(DMAV2_Type *ptr, uint8_t ch_num, dma_channel_config_t *ch, bool start_transfer);

#endif
