/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>

#include "probex_paced_engine.h"
#include "probex_stream.h"
#include "tunnel_dispatch.h"

typedef struct {
    bool ready;
    bool preempt;
    bool reset;
    unsigned frames;
} test_stream_t;

static bool active(void *ctx)
{
    return !((test_stream_t *)ctx)->reset;
}

static bool ready(void *ctx)
{
    return ((test_stream_t *)ctx)->ready;
}

static probex_status_t take(void *ctx, struct probex_vendor_tx_slot *slot, struct tunnel_reply *reply)
{
    (void)slot;
    test_stream_t *const stream = ctx;
    assert(stream->ready);
    stream->ready = false;
    reply->opcode = 42;
    ++stream->frames;
    return PROBER_STATUS_OK;
}

static void reset(void *ctx)
{
    ((test_stream_t *)ctx)->reset = true;
}

static probex_stream_profile_t profile(void *ctx)
{
    return ((test_stream_t *)ctx)->preempt ? PROBEX_STREAM_PROFILE_TIMER_PREEMPT : PROBEX_STREAM_PROFILE_COOPERATIVE;
}

static bool allows_request(const tunnel_frame_t *request)
{
    return request->opcode == 42U;
}

int main(void)
{
    assert(probex_paced_timer_tick(20000000U, 5U, 1U, true, false, 360000000U, 1128U) == 0U);
    assert(probex_paced_timer_tick(20000000U, 6U, 1U, true, false, 360000000U, 1128U) == 6U);
    assert(probex_paced_timer_tick(30000000U, 5U, 1U, true, false, 360000000U, 852U) == 5U);
    assert(probex_paced_timer_tick(30000000U, 5U, 1U, true, false, 360000000U, 1171U) == 0U);
    assert(probex_paced_timer_tick(30000000U, 33U, 1U, true, true, 360000000U, 1348U) == 33U);
    assert(probex_paced_timer_tick(30000000U, 33U, 1U, true, false, 360000000U, 1348U) == 0U);
    assert(probex_paced_timer_tick(30000000U, 33U, 1U, true, true, 360000000U, 7723U) == 0U);
    assert(probex_paced_timer_tick(30000000U, 33U, 1U, false, true, 360000000U, 1348U) == 0U);
    assert(probex_paced_timer_tick(30000000U, 20U, 4U, true, true, 360000000U, 852U) == 5U);

    static const probex_stream_ops_t ops = {
        .name = "test",
        .tunnel = 3,
        .owns_debug_batch = true,
        .allows_request = allows_request,
        .is_active = active,
        .has_ready_frame = ready,
        .take_ready_frame = take,
        .reset = reset,
        .profile = profile,
        .cdc_out_hold = ready,
    };
    test_stream_t first = {.ready = true}, second = {0};
    tunnel_reply_t reply = {0};
    tunnel_frame_t request = {0};

    assert(!probex_stream_is_active());
    assert(!probex_stream_owns_debug_batch() && probex_stream_allows_request(&request));
    assert(probex_stream_rt_source() == NULL);
    assert(probex_stream_profile() == PROBEX_STREAM_PROFILE_NONE);
    assert(!probex_stream_has_ready_frame() && !probex_stream_cdc_out_hold());
    assert(probex_stream_take_ready_frame(NULL, &reply) == PROBER_STATUS_UNAVAILABLE);

    assert(probex_stream_register(&ops, &first));
    assert(!probex_stream_register(&ops, &second));
    probex_stream_unregister(&ops, &second);
    assert(probex_stream_is_active());
    assert(probex_stream_owns_debug_batch() && !probex_stream_allows_request(&request));
    request.opcode = 42U;
    assert(probex_stream_allows_request(&request));
    assert(probex_stream_tunnel() == 3 && probex_stream_rt_source() == &ops.rt_source);
    assert(probex_stream_profile() == PROBEX_STREAM_PROFILE_COOPERATIVE);
    first.preempt = true;
    assert(probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT);
    assert(probex_stream_has_ready_frame() && probex_stream_cdc_out_hold());
    assert(probex_stream_take_ready_frame(NULL, &reply) == PROBER_STATUS_OK);
    assert(reply.opcode == 42 && first.frames == 1 && !probex_stream_has_ready_frame());
    assert(!probex_stream_take_pending_reply(&reply));

    probex_stream_reset();
    assert(first.reset && !second.reset && !probex_stream_is_active());
    request.opcode = 0U;
    assert(!probex_stream_owns_debug_batch() && probex_stream_allows_request(&request));
    assert(probex_stream_register(&ops, &second));
    probex_stream_unregister(&ops, &second);
    assert(probex_stream_profile() == PROBEX_STREAM_PROFILE_NONE);
}
