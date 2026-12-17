/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBER_HSLINK_SCAN_H
#define PROBER_HSLINK_SCAN_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "jtag_dmi_backend.h"
#include "board_hal.h"
#include "hpm_csr_drv.h"

/* Keep the admission checks and the complete waveform inside the IRQ guard. */
static inline __attribute__((always_inline)) uint32_t hslink_scan_irq_save(void)
{
    uint32_t saved;
    __asm__ volatile("csrrci %0, mstatus, %1" : "=r"(saved) : "i"(CSR_MSTATUS_MIE_MASK) : "memory");
    return saved & CSR_MSTATUS_MIE_MASK;
}

static inline __attribute__((always_inline)) void hslink_scan_irq_restore(uint32_t saved)
{
    __asm__ volatile("csrs mstatus, %0" :: "r"(saved) : "memory");
}

extern const probex_paced_stream_t hslink_paced_stream;

bool hslink_jtag_fgpio_rate_supported(uint32_t hz);
bool hslink_jtag_rate_supported(uint32_t hz);
bool hslink_jtag_repeat(bool tms, bool tdi, size_t count);
bool hslink_jtag_dmi_full(const uint8_t request[6], uint8_t response[6], uint32_t idle);
bool hslink_jtag_bind_dmi(jtag_dmi_stream_backend_t *backend);
uint64_t hslink_timed_dmi(uint64_t request, uint32_t idle, unsigned period, const volatile bool *cjtag_active);
/* Call with IRQs masked through the last TDO read and the final TCKC fall. */
uint32_t hslink_cjtag_timed_bits_locked(uint32_t tdi, uint32_t tms, unsigned count, unsigned period);
uint64_t hslink_cjtag_chunk_locked(uint32_t *words, size_t count, uint32_t high, uint32_t idle, bool write, uint32_t period);
uint64_t hslink_cjtag_paced_word_locked(uint32_t low, uint32_t high, uint32_t idle);
/* A null activity flag selects four-wire JTAG. OScan1 supplies its live
 * flag so a release between groups stops the next one before any clocks. */
uint64_t hslink_dmi_burst(const uint8_t *write, uint8_t *read, size_t count, uint32_t high, uint32_t idle,
                          const struct debug_transport_dmi_stream *stream, const _Atomic uint32_t *abort_generation,
                          uint32_t epoch, const volatile bool *cjtag_active, uint32_t cjtag_period);
/** Release SWDIO and park the port briefly after a successful memory batch. */
void hslink_swd_finish_memory(void);

#endif
