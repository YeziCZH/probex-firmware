/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/** @file uf2_handoff.h @brief Shared reset mailbox for the ProbeX TinyUF2 loader and application. */
/** @addtogroup probex_uf2
 * @{ */
#ifndef PROBEX_UF2_HANDOFF_H
#define PROBEX_UF2_HANDOFF_H

#include <stdbool.h>
#include <stdint.h>

#include "hpm_soc.h"

/** Application request consumed by the loader after a software reset.
 * The mailbox is GPR11 in PGPR1. ROM owns the low registers, and the
 * application uses GPR12–15 for fault diagnostics. */
#define PROBEX_UF2_REQUEST UINT32_C(0x50585532)
/** Capability marker placed by the loader just before entering the application. */
#define PROBEX_UF2_READY   UINT32_C(0x50585231)

/** Write the retained mailbox and order the MMIO write before reset or handoff.
 * @param[in] value Mailbox value, normally a UF2 marker or zero to clear.
 */
static inline void probex_uf2_write(uint32_t value)
{
    HPM_PGPR1->PMIC_GPR11 = value;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}

/** Clear the mailbox only if it matches @p value. @return true if consumed.
 * @param[in] value Exact mailbox marker to compare and consume.
 */
static inline bool probex_uf2_take(uint32_t value)
{
    if (HPM_PGPR1->PMIC_GPR11 != value)
        return false;
    probex_uf2_write(0U);
    return true;
}

#endif
/** @} */
