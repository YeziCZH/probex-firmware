// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "tunnel_arm_protocol.h"
enum { ARM_STREAM_SPARSE_RAW = 6, ARM_STREAM_REGIONS_RAW = 7 };

void arm_worker_init(void);
bool arm_worker_abort(void);
probex_status_t arm_worker_submit(probex_session_t *session, const tunnel_frame_t *request,
                                  tunnel_reply_t *reply);

void arm_worker_release(void);
bool arm_stream_register(void);
void arm_stream_unregister(void);
probex_status_t arm_stream_begin(const probex_session_t *session, const uint8_t *p, unsigned length);
void arm_stream_run(void);
void pico2_sample_start(bool jtag, bool bypass, const uint8_t *requests, unsigned lanes, unsigned interval, unsigned groups);
probex_status_t pico2_sample_words(uint32_t *ticks, uint8_t *previous, uint8_t *lane, unsigned stride);
void pico2_sample_stop(void);
void pico2_wait_stats(uint8_t *dst);

bool pico2_sparse_read(bool jtag, bool bypass, const uint32_t *addresses, unsigned words,
                       unsigned sequential, uint32_t *data, bool primed, unsigned *retries);
