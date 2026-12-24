// SPDX-License-Identifier: BSD-3-Clause
#include "board_hal.h"
#include "fgpio/fgpio_sdi.h"
#include "scan.pio.h"
#include "scan_fifo.h"
#include "wch_rvswd.h"
#include "wch_sdi.h"

// PIO2 SM0 is shared by the mutually exclusive WCH transports.
static const pio_program_t *loaded;
static unsigned offset;
static volatile uint32_t rate;
static bool narrow;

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
    const pio_program_t *program = sdi ? &wch_sdi_program : &wch_rvswd_program;
    if (loaded != program) {
        if (loaded) pio_remove_program(pio2, loaded, offset);
        else pio_sm_claim(pio2, SM);
        offset = pio_add_program(pio2, program);
        loaded = program;
    }
    pio_sm_config cfg = sdi ? wch_sdi_program_get_default_config(offset)
                            : wch_rvswd_program_get_default_config(offset);
    sm_config_set_sideset_pins(&cfg, sdi ? MODE : CLK);
    sm_config_set_in_pins(&cfg, MODE);
    sm_config_set_out_pins(&cfg, MODE, 1);
    sm_config_set_set_pins(&cfg, MODE, 1);
    sm_config_set_in_shift(&cfg, false, true, 32);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_clkdiv(&cfg, (float)probex_board_info()->cpu_clock_hz / ((sdi ? 8 : 4) * hz));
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

// Never block in the SDK FIFO helpers. USB reset can stop SM0 in the IRQ,
// and an SDI target can stretch a low pulse indefinitely.
static probex_status_t __not_in_flash_func(exchange)(const uint32_t *tx, unsigned words,
                                                    uint32_t rx[2], unsigned timeout_us)
{
    uint32_t deadline = time_us_32() + timeout_us;
    unsigned sent = 0, received = 0;
    while (received < 2) {
        if (!rate || probex_usb_protocol_reset_pending()) return PROBER_STATUS_CANCELLED;
        if (sent < words && !pio_sm_is_tx_fifo_full(pio2, SM))
            pio_sm_put(pio2, SM, tx[sent++]);
        if (!pio_sm_is_rx_fifo_empty(pio2, SM))
            rx[received++] = pio_sm_get(pio2, SM);
        if ((int32_t)(time_us_32() - deadline) >= 0) {
            probex_board_debug_pins_release();
            return PROBER_STATUS_TIMEOUT;
        }
    }
    return rate && !probex_usb_protocol_reset_pending() ? PROBER_STATUS_OK : PROBER_STATUS_CANCELLED;
}

probex_status_t probex_wch_sdi_start(uint32_t hz)
{
    return wch_sdi_clock_supported(hz) ? start(hz, true) : PROBER_STATUS_INVALID_ARGUMENT;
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

static probex_status_t sdi_frame(uint8_t address, uint32_t value, uint32_t *read, bool bypass)
{
    unsigned hz = rate;
    if (!hz || loaded != &wch_sdi_program) return PROBER_STATUS_NOT_CONFIGURED;
    if (!gpio_get(MODE)) return PROBER_STATUS_IO_FAULT;
    unsigned bits = bypass ? WCH_SDI_BYPASS_FRAME_SLOTS : WCH_SDI_FRAME_SLOTS;
    uint64_t pulses = fgpio_sdi_pulses(address, !read, bypass, value);
    uint32_t tx[] = {bits - 1, (uint32_t)pulses, pulses >> 32}, rx[2];
    probex_status_t status = exchange(tx, 3, rx, ticks_us(12 * bits + 64, hz) + 100);
    if (status != PROBER_STATUS_OK) return status;
    if (read) *read = (rx[0] << (bits - 32)) | rx[1];
    busy_wait_us_32(ticks_us(20, hz) + (hz <= 400000 ? 25 : 0));
    return rate ? PROBER_STATUS_OK : PROBER_STATUS_CANCELLED;
}

probex_status_t probex_wch_sdi_frame(uint8_t address, uint32_t value, uint32_t *read, uint32_t *status)
{
    if (address >= 128) return PROBER_STATUS_INVALID_ARGUMENT;
    probex_status_t result = sdi_frame(address, value, read, false);
    if (result != PROBER_STATUS_OK || !status) return result;
    return sdi_frame(0x16, 0, status, false);
}

probex_status_t probex_wch_sdi_bypass_read(uint32_t *read)
{
    return read ? sdi_frame(0, 0, read, true) : PROBER_STATUS_INVALID_ARGUMENT;
}

probex_status_t probex_wch_sdi_bypass_write(uint32_t value)
{
    return sdi_frame(0, value, NULL, true);
}

probex_status_t probex_wch_sdi_data0_batch(uint32_t *read, const uint8_t *write,
                                          size_t words, uint32_t *status)
{
    if (words && !!read == !!write) return PROBER_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < words; ++i) {
        uint32_t value = write ? probex_load_le32(write + 4 * i) : 0;
        probex_status_t result = sdi_frame(4, value, read ? read + i : NULL, false);
        if (result != PROBER_STATUS_OK) return result;
    }
    return status ? sdi_frame(0x16, 0, status, false) : PROBER_STATUS_OK;
}

probex_status_t probex_wch_rvswd_start(uint32_t hz, bool narrow_reply)
{
    if (!wch_rvswd_clock_supported(hz)) return PROBER_STATUS_INVALID_ARGUMENT;
    probex_status_t status = start(hz, false);
    if (status == PROBER_STATUS_OK) {
        narrow = narrow_reply;
        pio_sm_set_enabled(pio2, SM, true);
    }
    return status;
}

void probex_wch_rvswd_stop(void)
{
    if (rate && loaded == &wch_rvswd_program) probex_board_debug_pins_release();
}

// 9 header clocks, 3 released, 2 prefix, 33 data/parity, 3 status, 3 stop.
// Each phase starts on a word boundary. The first pair precedes the
// narrow flag, leaving every following two-bit OUT aligned within a word.
probex_status_t probex_wch_rvswd_run(const uint8_t *symbols, unsigned clocks, bool stop,
                                     const uint32_t *write, wch_rvswd_capture_t *capture)
{
    if (!symbols || !capture || clocks != WCH_RVSWD_SHORT_FRAME_SLOTS || !stop)
        return PROBER_STATUS_INVALID_ARGUMENT;
    unsigned hz = rate;
    if (!hz || loaded != &wch_rvswd_program) return PROBER_STATUS_NOT_CONFIGURED;
    static const uint8_t lengths[] = {9, 3, 2, 33, 3, 3};
    uint32_t tx[9] = {0}, rx[2];
    unsigned word = 0, bit = 0, level = 0;
    for (unsigned phase = 0; phase < sizeof(lengths); ++phase) {
        unsigned count = lengths[phase];
        // Allow 300 ns for turnaround. Give the weak pull-up 1.5 us
        // before status, so an unconnected line returns an all-high ACK.
        unsigned delay = phase == 4 ? (hz - 1) / 1000000 : (hz - 1) / 5000000;
        if (!phase || phase == 5) delay = 0;
        bool short_low = narrow && (phase == 4 || (phase == 3 && !write));
        tx[word] = count | (delay << 6) | (short_low << 13);
        for (unsigned i = 0; i < count; ++i, ++bit) {
            unsigned symbol = bit < clocks ? symbols[bit] : 0;
            if (symbol == WCH_RVSWD_PAYLOAD_BIT) {
                if (!write || bit < 14 || bit > 45) return PROBER_STATUS_INVALID_ARGUMENT;
                symbol = (*write >> (45 - bit)) & 1;
            }
            // Preserve the latch until OE drops, avoiding a low glitch.
            bool drive = symbol != WCH_RVSWD_RELEASE;
            if (drive) level = symbol;
            unsigned pair = level | (drive << 1);
            unsigned pos = i ? 12 + 2 * i : 11;
            tx[word + pos / 32] |= pair << (pos % 32);
        }
        word += (12 + 2 * count + 31) / 32;
    }
    probex_status_t status = exchange(tx, word + 1, rx, ticks_us(100, hz) + 100);
    if (status != PROBER_STATUS_OK) return status;
    capture->payload = (rx[0] << 14) | (rx[1] >> 7);
    capture->tail = (rx[1] >> 3 & 15u) << 4;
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
