// SPDX-License-Identifier: BSD-3-Clause
// Exercise the real parser, dispatch loop and TX queue with a synthetic USB endpoint.
#include <assert.h>
#include <stdlib.h>
#include "tunnel_dispatch.c"

static uint8_t input[8];
static size_t available;
static bool ready, submit_ok;
static unsigned submissions;
uint32_t g_probex_gpio_leased, g_probex_gpio_running;

size_t probex_usb_vendor_rx_peek(uint8_t **buf)
{
    *buf = input;
    return available;
}

void probex_usb_vendor_rx_consume(size_t size)
{
    assert(size <= available);
    available -= size;
}

void probex_usb_vendor_rx_flush(void) { available = 0; }
bool probex_usb_vendor_tx_ready(void) { return ready; }
bool probex_usb_vendor_submit_slot(probex_vendor_tx_slot_t *slot, probex_bootloader_t reboot)
{
    const uint8_t *frame = probex_vendor_tx_slot_frame(slot);
    assert(reboot == PROBEX_BOOTLOADER_NONE);
    assert(frame[0] == PROBER_TUNNEL_CONTROL && frame[1] == (PROBER_FRAME_RESPONSE | PROBER_FRAME_ERROR));
    assert(probex_load_le16(frame + 2) == 0 && probex_load_le16(frame + 4) == 0);
    assert(frame[6] == 0 && frame[7] == PROBER_STATUS_LENGTH_MISMATCH);
    ++submissions;
    return submit_ok;
}

void tunnel_gpio_reset(void) {}
void tunnel_gpio_poll(void) {}
void probex_board_target_reset_release(void) {}
void probex_board_debug_pins_clear_park(void) {}
static bool read_open, write_open;
void debug_transport_release(void) { assert(!read_open && !write_open); }
void tunnel_reset_abandon(void) {}
void tunnel_reset_poll(void) {}
void tunnel_reset_takeover(const tunnel_frame_t *r) { (void)r; }
static bool resetting;
bool tunnel_reset_request_allowed(const tunnel_frame_t *r) { (void)r; return !resetting; }
bool probex_usb_protocol_reset_pending(void) { return false; }
bool probex_usb_take_protocol_reset_request(void) { return false; }
bool probex_usb_take_vendor_tx_abandoned(void) { return false; }
debug_transport_status_t debug_transport_get_status(void) { return (debug_transport_status_t){ 0 }; }
bool tunnel_riscv_debug_stream_active(void) { return false; }
bool tunnel_riscv_debug_paced_sample_active(void) { return false; }
bool tunnel_riscv_debug_stream_abort_pending(void) { return false; }
bool tunnel_riscv_debug_write_stream_active(void) { return false; }
bool tunnel_riscv_debug_stream_ready(void) { return false; }
void tunnel_riscv_debug_prefetch_samples(void) {}
void tunnel_riscv_debug_invalidate(void) {}
void tunnel_riscv_debug_reject_write_window(void) {}
bool tunnel_riscv_debug_discard_write_fragment(const tunnel_frame_t *r) { (void)r; return false; }
void tunnel_riscv_debug_abort_stream(uint8_t status, uint8_t op) { (void)status; (void)op; }
probex_status_t tunnel_riscv_debug_pause_memory_read(void) { read_open = false; return PROBER_STATUS_OK; }
probex_status_t tunnel_riscv_debug_pause_memory_write(void) { write_open = false; return PROBER_STATUS_OK; }
probex_status_t tunnel_riscv_debug_stream_continue(tunnel_reply_t *out) { (void)out; abort(); }
probex_status_t tunnel_reset_handle(const tunnel_frame_t *r, tunnel_reply_t *out) { (void)r; (void)out; abort(); }

#define UNUSED_HANDLER(name) \
    probex_status_t name(probex_session_t *s, const tunnel_frame_t *r, tunnel_reply_t *out) \
    { (void)s; (void)r; (void)out; abort(); }
UNUSED_HANDLER(tunnel_riscv_debug_handle)
UNUSED_HANDLER(tunnel_jtag_handle)
UNUSED_HANDLER(tunnel_control_handle)
static unsigned gpio_calls;
probex_status_t tunnel_gpio_handle(probex_session_t *session, const tunnel_frame_t *request, tunnel_reply_t *reply)
{
    assert(session->hello_complete);
    ++gpio_calls;
    return make_status_reply(request, reply, PROBER_STATUS_OK);
}

static bool active(void *ctx) { (void)ctx; return true; }
static bool reject(const tunnel_frame_t *request) { (void)request; return false; }

static void test_gpio_admission(void)
{
    static const probex_stream_ops_t stream = { .is_active = active, .allows_request = reject };
    probex_session_t session = { 0 };
    tunnel_frame_t gpio = { .tag = 1, .tunnel_id = PROBER_TUNNEL_GPIO, .opcode = 3 };
    tunnel_reply_t reply;
    assert(tunnel_dispatch_request(&session, &gpio, &reply) == PROBER_STATUS_INVALID_STATE);
    session.hello_complete = true;
    resetting = true;
    assert(tunnel_dispatch_request(&session, &gpio, &reply) == PROBER_STATUS_BUSY);
    resetting = false;
    assert(probex_stream_register(&stream, NULL));
    assert(tunnel_dispatch_request(&session, &gpio, &reply) == PROBER_STATUS_BUSY);
    probex_stream_unregister(&stream, NULL);
    assert(gpio_calls == 0U);
    assert(tunnel_dispatch_request(&session, &gpio, &reply) == PROBER_STATUS_OK);
    g_probex_gpio_leased = g_probex_gpio_running = 1U;
    tunnel_frame_t debug = { .tag = 2, .tunnel_id = PROBER_TUNNEL_JTAG };
    assert(tunnel_dispatch_request(&session, &debug, &reply) == PROBER_STATUS_BUSY);
    assert(tunnel_dispatch_request(&session, &gpio, &reply) == PROBER_STATUS_OK);
    assert(gpio_calls == 2U);
    g_probex_gpio_running = 0U;
    debug.tunnel_id = PROBER_TUNNEL_RISCV_DEBUG;
    debug.opcode = RISCV_DEBUG_OP_PERIODIC_REGION_DUMP;
    assert(tunnel_dispatch_request(&session, &debug, &reply) == PROBER_STATUS_BUSY);
    g_probex_gpio_leased = 0U;
}

static void test_fault(bool delayed, bool success)
{
    probex_vendor_tx_slots_init();
    s_session.hello_complete = true;
    const uint32_t before = s_session.session_faults;
    probex_store_le16(input + 4, PROBER_MAX_WIRE_PAYLOAD + 1U);
    available = sizeof(input);
    ready = !delayed;
    submit_ok = success;
    submissions = 0;
    probex_protocol_engine_poll(NULL);
    if (delayed) {
        assert(!submissions && s_session.hello_complete);
        ready = true;
        probex_protocol_engine_poll(NULL);
    }
    assert(submissions == 1 && !available && !s_session.hello_complete);
    assert(s_session.session_faults == before + 1U);
    probex_protocol_engine_reset();
    assert(s_session.session_faults == before + 1U);
}

int main(void)
{
    read_open = true;
    probex_protocol_engine_reset();
    write_open = true;
    probex_protocol_engine_reset();
    test_gpio_admission();
    test_fault(false, true);
    test_fault(true, true);
    test_fault(false, false);
    test_fault(true, false);
    return 0;
}
