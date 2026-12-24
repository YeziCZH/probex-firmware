// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "tunnel_arm_protocol.h"

void arm_worker_init(void);
bool arm_worker_abort(void);
probex_status_t arm_worker_submit(probex_session_t *session, const tunnel_frame_t *request,
                                  tunnel_reply_t *reply);

void arm_worker_release(void);
bool arm_stream_register(void);
void arm_stream_unregister(void);
probex_status_t arm_stream_begin(const probex_session_t *session, const uint8_t *p, bool vector);
void arm_stream_run(void);
bool pico2_sample_words(bool jtag, bool bypass, const uint8_t *requests, unsigned n, uint32_t *values);
