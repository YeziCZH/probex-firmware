/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Single-core AG32 + On-Chip FPGA hardware-paced worker/stream adapter for
 * `ARM_OP_SAMPLE_STREAM (0x10)`. The 80 MHz FPGA command streamer + 512-word
 * M9K RX FIFO acts as the autonomous real-time sampling core while the RISC-V
 * CPU drains batches, encodes/compresses blocks, and chains USB FS TX slots.
 */
#ifndef PROBEX_AG32_ARM_WORKER_H
#define PROBEX_AG32_ARM_WORKER_H

#include "tunnel_arm_protocol.h"

#include <stdbool.h>
#include <stdint.h>

enum {
    ARM_STREAM_SPARSE_RAW  = 6,
    ARM_STREAM_REGIONS_RAW = 7,
};

void            arm_worker_init(void);
bool            arm_worker_abort(void);
probex_status_t arm_worker_submit(probex_session_t *session,
                                  const tunnel_frame_t *request,
                                  tunnel_reply_t *reply);

void            arm_worker_release(void);
bool            arm_stream_register(void);
void            arm_stream_unregister(void);
probex_status_t arm_stream_begin(const probex_session_t *session,
                                 const uint8_t *p, unsigned length);

#endif /* PROBEX_AG32_ARM_WORKER_H */
