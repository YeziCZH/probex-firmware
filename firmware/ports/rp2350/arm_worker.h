// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "tunnel_arm_protocol.h"

void arm_worker_init(void);
bool arm_worker_abort(void);
probex_status_t arm_worker_submit(probex_session_t *session, const tunnel_frame_t *request,
                                  tunnel_reply_t *reply);
