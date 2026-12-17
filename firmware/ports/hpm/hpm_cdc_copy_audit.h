/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_CDC_COPY_AUDIT_H
#define PROBEX_HPM_CDC_COPY_AUDIT_H

#include <stdbool.h>
#include <stddef.h>

bool probex_cdc_copy_audit_begin(void);
void probex_cdc_copy_audit_end(const void *source, const void *destination, size_t length, size_t first);

#endif
