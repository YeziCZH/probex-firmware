// SPDX-License-Identifier: BSD-3-Clause
#include "arm_worker.h"
#include "debug_transport.h"
#include "probex_usb.h"
#include "probex_pal.h"
#include "hardware/structs/scb.h"
#include "pico/multicore.h"
#include "hardware/irq.h"
#include <stdatomic.h>

/* One owner of the debug bus at a time. The dispatcher keeps the input
 * span and reply slot borrowed until the completion notification. */
static _Alignas(32) uint32_t worker_stack[4096];
static struct {
    probex_session_t *session;
    const tunnel_frame_t *request;
    tunnel_reply_t *reply;
    probex_status_t status;
    atomic_bool pending;
} command;
/* Core 0's SDK table contains XIP default handlers. Give the worker
 * private SRAM vectors, including the unexpected exception path. */
static _Alignas(512) uint32_t worker_vectors[VTABLE_FIRST_IRQ + NUM_IRQS];
static unsigned reset_bell;
static volatile bool submitted; /* Core 0 foreground and USB ISR only. */

static void reset_irq(void)
{
    if (multicore_doorbell_is_set_current_core(reset_bell)) {
        debug_transport_emergency_disable();
        __dmb();
        multicore_doorbell_clear_current_core(reset_bell);
        __dsb();
        __sev();
    }
}

static _Noreturn void worker_fault(void)
{
    probex_pal_fatal_reset(0x434f5231U, (uintptr_t)worker_fault, __get_current_exception());
}

static void worker(void)
{
    const unsigned irq = multicore_doorbell_irq_num(reset_bell);
    scb_hw->vtor = (uintptr_t)worker_vectors;
    __dsb();
    __isb();
    irq_set_enabled(irq, true);
    for (;;) {
        while (!atomic_load_explicit(&command.pending, memory_order_acquire))
            __wfe();
        if (probex_usb_protocol_reset_pending()) {
            command.reply->opcode = command.request->opcode;
            command.reply->body_length = 0;
            command.reply->status = PROBER_STATUS_CANCELLED;
            command.status = PROBER_STATUS_CANCELLED;
        } else {
            command.status = tunnel_arm_handle(command.session, command.request, command.reply);
        }
        const bool stream = command.request->opcode == ARM_OP_SAMPLE_STREAM &&
            command.status == PROBER_STATUS_OK && command.reply->deferred;
        atomic_store_explicit(&command.pending, false, memory_order_release);
        __dsb();
        __sev();
        if (stream)
            arm_stream_run();
    }
}

void arm_worker_init(void)
{
    reset_bell = multicore_doorbell_claim_unused(2U, true);
    worker_vectors[0] = (uintptr_t)worker_stack + sizeof(worker_stack);
    for (unsigned i = 1; i < VTABLE_FIRST_IRQ + NUM_IRQS; ++i)
        worker_vectors[i] = (uintptr_t)worker_fault;
    worker_vectors[VTABLE_FIRST_IRQ + multicore_doorbell_irq_num(reset_bell)] = (uintptr_t)reset_irq;
    __dsb();
    multicore_launch_core1_with_stack(worker, worker_stack, sizeof(worker_stack));
}

/* Reset must run on the core owning PIO. Never block in the USB ISR. */
bool arm_worker_abort(void)
{
    if (!submitted)
        return false;
    __dmb();
    multicore_doorbell_set_other_core(reset_bell);
    return true;
}

probex_status_t arm_worker_submit(probex_session_t *session, const tunnel_frame_t *request,
                                  tunnel_reply_t *reply)
{
    const bool stream = request->opcode == ARM_OP_SAMPLE_STREAM;
    if (stream && !arm_stream_register()) {
        reply->opcode = request->opcode;
        reply->status = PROBER_STATUS_BUSY;
        reply->body_length = 0;
        return PROBER_STATUS_BUSY;
    }
    command.session = session;
    command.request = request;
    command.reply = reply;
    submitted = true;
    atomic_store_explicit(&command.pending, true, memory_order_release);
    __dsb();
    __sev();
    while (atomic_load_explicit(&command.pending, memory_order_acquire))
        __wfe();

    if (stream) {
        if (command.status == PROBER_STATUS_OK && reply->deferred)
            return command.status;
        arm_stream_unregister();
    }
    arm_worker_release();
    return command.status;
}

void arm_worker_release(void)
{
    /* Keep IRQs enabled while waiting, including a reset concurrent with
     * completion. Return pin ownership only after its handler retired. */
    for (;;) {
        uint32_t irq = save_and_disable_interrupts();
        if (!multicore_doorbell_is_set_other_core(reset_bell)) {
            submitted = false;
            restore_interrupts(irq);
            return;
        }
        restore_interrupts(irq);
        __wfe();
    }
}
