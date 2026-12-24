// SPDX-License-Identifier: BSD-3-Clause
#include "board_hal.h"
#include "pico/bit_ops.h"
#include "scan.pio.h"
#include "probex_pal.h"
#include "rvswd_pack.h"
#include "scan_fifo.h"
#include "wch_rvswd.h"
#include "wch_sdi.h"

// PIO2 SM0 is shared by the mutually exclusive WCH transports.
static const pio_program_t *loaded;
static unsigned offset;
static volatile uint32_t rate;
static rv_encoder_t encoder;
static unsigned rv_timeout_us;
static probex_usb_reset_guard_t wire_guard;
static uint32_t rv_read_body[2][6];

static inline bool wire_cancelled(void)
{
    return !rate || *wire_guard.requested || *wire_guard.rx_overflow || probex_pal_usb_link_event_pending();
}

void pico2_wch_disconnect(void)
{
    if (rate) {
        rate = 0;
        pio_sm_set_enabled(pio2, SM, false);
        hw_clear_bits(&pio2->input_sync_bypass, 1u << MODE);
    }
}

static probex_status_t start(uint32_t hz, bool sdi)
{
    if (rate) return PROBER_STATUS_RESOURCE_CONFLICT;
    probex_board_debug_pins_release();
    const bool late = !sdi && hz >= SAMPLE_LATE_MIN_HZ;
    const pio_program_t *program = sdi ? &wch_sdi_program :
                                   late ? &wch_rvswd_late_program :
                                   hz <= SAMPLE_EARLY_MAX_HZ ? &wch_rvswd_early_program :
                                   &wch_rvswd_program;
    if (loaded != program) {
        if (loaded) pio_remove_program(pio2, loaded, offset);
        else pio_sm_claim(pio2, SM);
        offset = pio_add_program(pio2, program);
        loaded = program;
    }
    // All four programs wrap over the full image. SDI side-sets OE,
    // while the RVSWD variants side-set the clock.
    pio_sm_config cfg = pio_get_default_sm_config();
    sm_config_set_wrap(&cfg, offset, offset + program->length - 1U);
    sm_config_set_sideset(&cfg, 1, false, sdi);
    sm_config_set_sideset_pins(&cfg, sdi ? MODE : CLK);
    sm_config_set_in_pins(&cfg, MODE);
    sm_config_set_out_pins(&cfg, MODE, 1);
    sm_config_set_set_pins(&cfg, MODE, 1);
    sm_config_set_in_shift(&cfg, false, true, 32);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_clkdiv(&cfg, (float)probex_board_info()->cpu_clock_hz / ((sdi ? 8 : late ? 5 : 4) * hz));
    if (pio_sm_init(pio2, SM, offset, &cfg) != PICO_OK) return PROBER_STATUS_UNAVAILABLE;
    const uint32_t mask = (1u << MODE) | (1u << CLK);
    pio_sm_set_pins_with_mask(pio2, SM, sdi ? 0 : mask, mask);
    pio_sm_set_pindirs_with_mask(pio2, SM, sdi ? 0 : mask, mask);

    const uint32_t irq = save_and_disable_interrupts();
    if (!probex_usb_protocol_reset_pending()) {
        if (!sdi) pio_gpio_init(pio2, CLK);
        pio_gpio_init(pio2, MODE);
        gpio_pull_up(MODE);
        if (hz > 15000000) hw_set_bits(&pio2->input_sync_bypass, 1u << MODE);
        wire_guard = probex_usb_bind_reset_guard();
        rate = hz;
    }
    restore_interrupts(irq);
    busy_wait_us_32(5);
    return rate ? PROBER_STATUS_OK : PROBER_STATUS_CANCELLED;
}

static unsigned ticks_us(unsigned ticks, unsigned hz)
{
    return (ticks * 1000000u + hz - 1) / hz;
}

static unsigned sdi_gap_us, sdi_timeout_us[2];

probex_status_t probex_wch_sdi_start(uint32_t hz)
{
    if (!wch_sdi_clock_supported(hz)) return PROBER_STATUS_INVALID_ARGUMENT;
    probex_status_t status = start(hz, true);
    if (status == PROBER_STATUS_OK) {
        sdi_gap_us = ticks_us(20, hz) + (hz <= 400000 ? 25 : 0);
        sdi_timeout_us[0] = ticks_us(12 * WCH_SDI_FRAME_SLOTS + 64, hz) + 100;
        sdi_timeout_us[1] = ticks_us(12 * WCH_SDI_BYPASS_FRAME_SLOTS + 64, hz) + 100;
    }
    return status;
}

void probex_wch_sdi_stop(void)
{
    if (rate && loaded == &wch_sdi_program) probex_board_debug_pins_release();
}

probex_status_t probex_wch_sdi_reset(void)
{
    unsigned hz = rate;
    if (!hz || loaded != &wch_sdi_program) return PROBER_STATUS_NOT_CONFIGURED;
    if (!gpio_get(MODE)) return PROBER_STATUS_IO_FAULT;
    pio_sm_exec(pio2, SM, pio_encode_nop() | pio_encode_sideset(1, 1));
    busy_wait_us_32(ticks_us(512, hz));
    pio_sm_exec(pio2, SM, pio_encode_nop());
    busy_wait_us_32(ticks_us(36, hz));
    if (!rate || probex_usb_protocol_reset_pending()) return PROBER_STATUS_CANCELLED;
    pio_sm_set_enabled(pio2, SM, true);
    return PROBER_STATUS_OK;
}

static probex_status_t __not_in_flash_func(sdi_frame)(uint8_t address, uint32_t value, uint32_t *read, bool bypass)
{
    if (!rate || loaded != &wch_sdi_program) return PROBER_STATUS_NOT_CONFIGURED;
    if (wire_cancelled()) return PROBER_STATUS_CANCELLED;
    if (!gpio_get(MODE)) return PROBER_STATUS_IO_FAULT;

    // MSB-first on the wire, LSB-first in the PIO FIFO. A bypass frame
    // replaces the start and address with one long low pulse.
    unsigned prefix = bypass ? WCH_SDI_BYPASS_HEADER_SLOTS : WCH_SDI_HEADER_SLOTS;
    uint32_t header = bypass ? 0 : 1u | (__rev(address) >> 24) | ((read == NULL) << 8);
    uint32_t data = read ? UINT32_MAX : __rev(value);
    // The previous final push drained TX. All three words fit,
    // including a partial last word. Never block across a USB reset.
    pio_sm_put(pio2, SM, 31 + prefix);
    pio_sm_put(pio2, SM, header | (data << prefix));
    pio_sm_put(pio2, SM, data >> (32 - prefix));
    uint32_t deadline = time_us_32() + sdi_timeout_us[bypass];
    while (pio_sm_get_rx_fifo_level(pio2, SM) < 2) {
        if (wire_cancelled()) return PROBER_STATUS_CANCELLED;
        if ((int32_t)(time_us_32() - deadline) >= 0) {
            probex_board_debug_pins_release();
            return PROBER_STATUS_TIMEOUT;
        }
    }
    uint32_t high = pio_sm_get(pio2, SM);
    uint32_t low = pio_sm_get(pio2, SM);
    if (read) *read = (high << prefix) | low;
    busy_wait_us_32(sdi_gap_us);
    return wire_cancelled() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_OK;
}

probex_status_t __not_in_flash_func(probex_wch_sdi_frame)(uint8_t address, uint32_t value, uint32_t *read, uint32_t *status)
{
    if (address >= 128) return PROBER_STATUS_INVALID_ARGUMENT;
    probex_status_t result = sdi_frame(address, value, read, false);
    if (result != PROBER_STATUS_OK || !status) return result;
    return sdi_frame(0x16, 0, status, false);
}

probex_status_t __not_in_flash_func(probex_wch_sdi_bypass_read)(uint32_t *read)
{
    return read ? sdi_frame(0, 0, read, true) : PROBER_STATUS_INVALID_ARGUMENT;
}

probex_status_t __not_in_flash_func(probex_wch_sdi_bypass_write)(uint32_t value)
{
    return sdi_frame(0, value, NULL, true);
}

probex_status_t __not_in_flash_func(probex_wch_sdi_data0_batch)(uint32_t *read, const uint8_t *write,
                                          size_t words, uint32_t *status)
{
    if (words && !!read == !!write) return PROBER_STATUS_INVALID_ARGUMENT;
    // ABSTRACTCS changes the address, so each group starts with DATA0.
    const bool repeat = write ? wch_sdi_can_bypass_write() : wch_sdi_can_bypass_read();
    for (size_t i = 0; i < words; ++i) {
        uint32_t value = write ? probex_load_le32(write + 4 * i) : 0;
        probex_status_t result = sdi_frame(4, value, read ? read + i : NULL, i && repeat);
        if (result != PROBER_STATUS_OK) return result;
    }
    return status ? sdi_frame(0x16, 0, status, false) : PROBER_STATUS_OK;
}

probex_status_t probex_wch_rvswd_start(uint32_t hz, bool narrow_reply)
{
    if (!wch_rvswd_clock_supported(hz)) return PROBER_STATUS_INVALID_ARGUMENT;
    probex_status_t status = start(hz, false);
    if (status == PROBER_STATUS_OK) {
        rv_prepare(&encoder, hz, narrow_reply);
        for (unsigned early = 0; early < 2; ++early)
            rv_body(&encoder, false, 0, early, rv_read_body[early]);
        rv_timeout_us = ticks_us(100, hz) + 100;
        pio_sm_set_enabled(pio2, SM, true);
    }
    return status;
}

void probex_wch_rvswd_stop(void)
{
    if (rate && loaded != &wch_sdi_program) probex_board_debug_pins_release();
}

// A completed frame has consumed the STOP descriptor, leaving the four
// TX slots free. Start the header before expanding this frame's payload.
static inline __attribute__((always_inline)) probex_status_t rv_frame(
    uint8_t header, uint32_t data, bool early, wch_rvswd_capture_t *capture)
{
    // At 30 MHz a USB interrupt can starve the FIFO between payload
    // words. Mask only while feeding this frame, never during ACK wait.
    const bool protect = rate == 30000000u;
    uint32_t irq = protect ? save_and_disable_interrupts() : 0;
    if (wire_cancelled()) {
        if (protect) restore_interrupts(irq);
        return PROBER_STATUS_CANCELLED;
    }
    bool write = header & 1u;
    uint32_t first = encoder.header[header];
    pio_sm_put(pio2, SM, first);
    pio_sm_put(pio2, SM, rv_turnaround(&encoder, first));
    pio_sm_put(pio2, SM, rv_prefix(&encoder, write, early));

    uint32_t tx[6];
    if (write) rv_body(&encoder, true, data, early, tx);
    const uint32_t *body = write ? tx : rv_read_body[early];
    pio_sm_put(pio2, SM, body[0]);
    uint32_t deadline = time_us_32() + rv_timeout_us;
    // Keep all four FIFO slots occupied. The STOP push confirms that
    // every TX word has been consumed before the following frame starts.
    for (unsigned sent = 1; sent < 6; ++sent) {
        while (pio_sm_is_tx_fifo_full(pio2, SM)) {
            if (wire_cancelled()) {
                if (protect) restore_interrupts(irq);
                return PROBER_STATUS_CANCELLED;
            }
            if ((int32_t)(time_us_32() - deadline) >= 0) {
                if (protect) restore_interrupts(irq);
                probex_board_debug_pins_release();
                return PROBER_STATUS_TIMEOUT;
            }
        }
        pio_sm_put(pio2, SM, body[sent]);
    }
    if (protect) restore_interrupts(irq);

    // STOP produces the second word. Poll in short groups so timer
    // reads do not dominate the gap between frames.
    while (pio_sm_get_rx_fifo_level(pio2, SM) < 2) {
        if (wire_cancelled()) return PROBER_STATUS_CANCELLED;
        if (pio_sm_get_rx_fifo_level(pio2, SM) >= 2) break;
        if ((int32_t)(time_us_32() - deadline) >= 0) {
            probex_board_debug_pins_release();
            return PROBER_STATUS_TIMEOUT;
        }
    }
    uint32_t high = pio_sm_get(pio2, SM);
    uint32_t low = pio_sm_get(pio2, SM);
    capture->payload = (high << 14) | (low >> 7);
    capture->tail = (low >> 3 & 15u) << 4;
    return wire_cancelled() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_OK;
}

probex_status_t __not_in_flash_func(probex_wch_rvswd_pio_short)(
    uint8_t header, uint32_t data, bool early, wch_rvswd_capture_t *capture)
{
    if (!rate || loaded == &wch_sdi_program) return PROBER_STATUS_NOT_CONFIGURED;
    return rv_frame(header, data, early, capture);
}

probex_status_t __not_in_flash_func(probex_wch_rvswd_pio_batch)(
    uint8_t header, bool early, bool pullup, wch_rvswd_batch_t *batch)
{
    if (!rate || loaded == &wch_sdi_program) return PROBER_STATUS_NOT_CONFIGURED;
    const uint8_t *write = batch->write;
    uint8_t *read = batch->read;
    const size_t count = batch->words;
    unsigned poll = 0;
    uint32_t value = 0;
    // Keep the next request local until the previous ACK and parity are
    // known. A BUSY status may only repeat ABSTRACTCS, never DATA0.
    for (size_t i = 0; i < count;) {
        bool sending = write && !poll;
        uint32_t data = sending ? probex_load_le32(write + 4*i) : 0;
        wch_rvswd_capture_t reply;
        ++batch->frames;
        probex_status_t status = rv_frame(poll ? WCH_RVSWD_DMI_ABSTRACTCS << 1 : header,
                                          data, early, &reply);
        if (status != PROBER_STATUS_OK) return status;
        status = wch_rvswd_short_status(&reply, sending, pullup);
        if (status != PROBER_STATUS_OK) return status;
        if (poll) {
            *batch->abstractcs = reply.payload;
            if (reply.payload & batch->busy_mask) {
                if (poll == batch->poll_limit) return PROBER_STATUS_TIMEOUT;
                ++poll;
                continue;
            }
            if (reply.payload & batch->error_mask) return PROBER_STATUS_OK;
            poll = 0;
        } else {
            value = reply.payload;
            if (batch->abstractcs) {
                poll = 1;
                continue;
            }
        }
        if (read) probex_store_le32(read + 4*i, value);
        batch->completed = ++i;
    }
    return PROBER_STATUS_OK;
}

// Let the common layer issue checked DATA0, DATA1 and ABSTRACTCS frames.
probex_status_t probex_wch_rvswd_data1_triple(uint32_t data[2], bool write, bool pullup, uint32_t *status)
{
    (void)data;
    (void)write;
    (void)pullup;
    (void)status;
    return PROBER_STATUS_UNAVAILABLE;
}
