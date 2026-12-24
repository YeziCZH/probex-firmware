// SPDX-License-Identifier: BSD-3-Clause
// TAP.7 control-level sequence from src/jtag/cjtag_gpio.c, derived from
// CherryDAP, Copyright (c) 2025 runcheng,lu.
#include "board_hal.h"
#include "cjtag_gpio.h"
#include "scan.pio.h"
#include "scan_dr.h"

static unsigned offset;
static const pio_program_t *loaded;
static volatile uint32_t rate;
static volatile bool online;

bool cjtag_gpio_is_available(void) { return true; }
bool cjtag_gpio_is_acquired(void) { return rate != 0; }
uint32_t cjtag_gpio_get_clock_hz(void) { return rate; }

void cjtag_gpio_get_supported_frequency_bitmap(uint32_t words[4])
{
    if (words) probex_board_jtag_get_supported_frequency_bitmap(words);
}

void pico2_cjtag_disconnect(void)
{
    // An IRQ detaches the pins but must let a foreground FIFO read finish.
    rate = 0;
    online = false;
    if (loaded) hw_clear_bits(&pio1->input_sync_bypass, 1u << MODE);
}

void cjtag_gpio_release(void)
{
    if (rate) {
        probex_board_debug_pins_release();
        pio_sm_set_enabled(pio1, SM, false);
    }
}

void cjtag_gpio_emergency_disable(void)
{
    if (rate) probex_board_debug_pins_emergency_disable();
}

bool cjtag_gpio_acquire(uint32_t hz)
{
    if (!probex_board_jtag_clock_supported(hz) || hz > probex_board_info()->cjtag_max_clock_hz)
        return false;
    probex_board_debug_pins_release();
    const bool late = hz >= SAMPLE_LATE_MIN_HZ;
    const pio_program_t *program = late ? &oscan1_late_program : &oscan1_program;
    if (loaded != program) {
        if (loaded) {
            pio_sm_set_enabled(pio1, SM, false);
            pio_remove_program(pio1, loaded, offset);
        } else {
            pio_sm_claim(pio1, SM);
        }
        offset = pio_add_program(pio1, program);
        loaded = program;
    }
    pio_sm_config cfg = late ? oscan1_late_program_get_default_config(offset)
                             : oscan1_program_get_default_config(offset);
    if (hz <= SAMPLE_EARLY_MAX_HZ)
        sm_config_set_wrap(&cfg, offset + oscan1_offset_early, offset + oscan1_offset_release);
    sm_config_set_sideset_pins(&cfg, CLK);
    sm_config_set_out_pins(&cfg, MODE, 1);
    sm_config_set_set_pins(&cfg, MODE, 1);
    sm_config_set_in_pins(&cfg, MODE);
    sm_config_set_in_shift(&cfg, true, true, 16);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_clkdiv(&cfg, (float)probex_board_info()->cpu_clock_hz / ((late ? 5 : 4) * hz));
    if (pio_sm_init(pio1, SM, offset, &cfg) != PICO_OK) return false;
    const unsigned mask = (1u << CLK) | (1u << MODE);
    pio_sm_set_pins_with_mask(pio1, SM, 0, mask);
    pio_sm_set_pindirs_with_mask(pio1, SM, 1u << CLK, mask);
    uint32_t irq = save_and_disable_interrupts();
    if (!probex_usb_protocol_reset_pending()) {
        pio_gpio_init(pio1, CLK);
        pio_gpio_init(pio1, MODE);
        gpio_pull_up(MODE);
        if (hz > 15000000) hw_set_bits(&pio1->input_sync_bypass, 1u << MODE);
        rate = hz;
    }
    restore_interrupts(irq);
    // debug_transport_configure calls the TAP reset callback immediately.
    return rate != 0;
}

// Forced instructions keep both pins on PIO1 throughout activation. An
// emergency disconnect cannot be undone by an interrupted entry sequence.
static void control(unsigned instruction, bool high)
{
    pio_sm_exec(pio1, SM, instruction | pio_encode_sideset(1, high));
}

static void slot(bool value, bool drive)
{
    if (!drive) control(pio_encode_set(pio_pindirs, 0), true);
    control(pio_encode_nop(), false);
    if (drive) {
        control(pio_encode_set(pio_pins, value), false);
        control(pio_encode_set(pio_pindirs, 1), false);
    }
    busy_wait_us_32(5);
    control(pio_encode_nop(), true);
    busy_wait_us_32(5);
}

static void entry_bits(unsigned data, unsigned count, bool oscan)
{
    while (count--) {
        if (oscan) slot(true, true); // nTDI
        slot(data & 1, true);
        if (oscan) slot(false, false);
        data >>= 1;
    }
}

static void escape(unsigned edges, bool high)
{
    control(pio_encode_set(pio_pins, 0), high);
    control(pio_encode_set(pio_pindirs, 1), high);
    busy_wait_us_32(5);
    control(pio_encode_nop(), true);
    busy_wait_us_32(5);
    for (unsigned i = 0; i < edges; ++i) {
        control(pio_encode_set(pio_pins, !(i & 1)), true);
        busy_wait_us_32(10);
    }
    control(pio_encode_nop(), false);
    control(pio_encode_set(pio_pins, 0), false);
    busy_wait_us_32(5);
}

bool cjtag_gpio_escape_sequence(uint8_t edges)
{
    if (!rate || !edges || probex_usb_protocol_reset_pending()) return false;
    online = false;
    pio_sm_set_enabled(pio1, SM, false);
    pio_sm_restart(pio1, SM);
    pio_sm_exec(pio1, SM, pio_encode_jmp(offset));
    escape(edges, false);
    return rate != 0;
}

static void command(unsigned op, unsigned arg, bool oscan)
{
    // Select-DR, Capture-DR, N shifts, Exit1-DR, Update-DR, Idle.
    entry_bits(1u | (3u << (op + 2)), op + 5, oscan);
    entry_bits(1u | (3u << (arg + 2)), arg + 5, oscan);
}

bool cjtag_gpio_reenter(void)
{
    // Same long-form control-level entry as variant 5 on ProbeX Lite.
    if (!cjtag_gpio_escape_sequence(10)) return false;
    entry_bits(0x3fffff, 24, false);
    escape(7, true);
    entry_bits(0, 36, false);
    entry_bits(0x0d, 5, false);
    entry_bits(0x0d, 5, false);
    entry_bits(0x19, 6, false);
    command(1, 1, false); // STC1.SREDGE
    command(3, 9, false); // STFMT = OScan1
    entry_bits(0, 4, false);
    command(7, 0, true);  // MSC
    entry_bits(0, 1, true);
    entry_bits(0, 4, false);
    entry_bits(0x1b, 6, true);
    control(pio_encode_nop(), false);
    if (!rate || probex_usb_protocol_reset_pending()) return false;
    pio_sm_set_enabled(pio1, SM, true);
    online = true;
    return rate != 0;
}

static bool running(void) { return online && rate; }

static bool __not_in_flash_func(scan)(const uint8_t *cycles, uint32_t fill, uint8_t *tdo, size_t bits)
{
    return running() && bits && !probex_usb_protocol_reset_pending() &&
           scan_fifo(pio1, cycles, fill, 0x55555555u, tdo, bits, running);
}

bool cjtag_gpio_execute(const uint8_t *cycles, uint8_t *tdo, size_t bits)
{
    return cycles && tdo && scan(cycles, 0, tdo, bits);
}

bool cjtag_gpio_zero_bit_scans(uint16_t count)
{
    // TMS = 10110 in wire order.
    while (count--)
        if (!scan(NULL, 0xa2, NULL, 5)) return false;
    return true;
}

static bool clock_bit(bool tms, bool tdi, bool *tdo)
{
    uint8_t data;
    if (!scan(NULL, tdi | (tms << 1), &data, 1)) return false;
    if (tdo) *tdo = data != 0;
    return true;
}

static bool shift(const uint8_t *tdi, uint8_t *tdo, size_t bits, bool exit_on_last)
{
    if (!bits) return false;
    while (bits) {
        uint8_t symbols[16] = {0};
        unsigned n = bits > 64 ? 64 : bits;
        for (unsigned i = 0; i < n; ++i) {
            unsigned bit = tdi ? (tdi[i / 8] >> (i % 8)) & 1 : 0;
            if (exit_on_last && i + 1 == bits) bit |= 2;
            symbols[i / 4] |= bit << (2 * (i % 4));
        }
        if (!scan(symbols, 0, tdo, n)) return false;
        bits -= n;
        if (bits && tdi) tdi += 8;
        if (bits && tdo) tdo += 8;
    }
    return true;
}

/* PIO1 expands each logical bit into nTDI, TMS and released TDO.
 * Invert the payload before packing. Outside Shift-DR, nTDI stays
 * low as in tap_scan(). Retain its two extra recovery clocks. */
static inline __attribute__((always_inline)) bool scan41(uint64_t request, uint32_t idle, uint64_t *response)
{
    if (!running() || probex_usb_protocol_reset_pending()) return false;
    unsigned extra = MIN(idle, 16u);
    uint64_t result = fifo_dr(pio1, 41, ~request, 48 + extra);
    if (!running() || probex_usb_protocol_reset_pending()) return false;
    if (idle > extra && !scan(NULL, 0x55555555u, NULL, idle - extra)) return false;
    *response = result;
    return true;
}

static bool __not_in_flash_func(scan41_bytes)(const uint8_t tdi[6], uint8_t tdo[6], uint32_t idle)
{
    uint64_t request = 0, response;
    if (!tdi || !tdo) return false;
    memcpy(&request, tdi, 6);
    if (!scan41(request, idle, &response)) return false;
    memcpy(tdo, &response, 6);
    return true;
}

static uint64_t __not_in_flash_func(dmi_data)(uint32_t lo, uint32_t hi, uint32_t idle)
{
    uint64_t response;
    if (!scan41(((uint64_t)hi << 32) | lo, idle, &response))
        return 0;
    return jtag_dmi_pack_data(response);
}

static uint32_t __not_in_flash_func(dmi_status)(uint32_t lo, uint32_t hi, uint32_t idle)
{
    uint64_t result = dmi_data(lo, hi, idle);
    return result ? 4u | (result & 3u) : 0;
}

static uint32_t __not_in_flash_func(dmi_status_word)(const uint8_t *data, uint32_t hi, uint32_t idle)
{
    uint32_t value = probex_load_le32(data);
    return dmi_status(2u | (value << 2), hi | (value >> 30), idle);
}

static uint64_t __not_in_flash_func(dmi_burst)(const uint8_t *write, uint8_t *read, size_t count,
    uint32_t high, uint32_t idle, const debug_transport_dmi_stream_t *stream,
    const _Atomic uint32_t *abort_generation, uint32_t epoch)
{
    return fifo_dmi_burst(scan41, write, read, count, high, idle, stream, abort_generation, epoch);
}

const jtag_tap_backend_t *cjtag_gpio_tap_backend(void)
{
    static const jtag_tap_backend_t backend = {
        .reset = cjtag_gpio_reenter, .clock = clock_bit, .shift = shift,
        .scan_dr_41_idle = scan41_bytes,
    };
    return &backend;
}

bool cjtag_gpio_bind_dmi_stream_backend(jtag_dmi_stream_backend_t *backend)
{
    if (!backend || !running()) return false;
    *backend = (jtag_dmi_stream_backend_t){
        .scan_data = jtag_tap_scan_dr_41_idle,
        .scan_status = jtag_tap_scan_dr_41_idle_status,
        .scan_data_packed = dmi_data,
        .scan_status_packed = dmi_status,
        .scan_status_packed_word = dmi_status_word,
        .burst = dmi_burst,
    };
    return true;
}

void cjtag_gpio_bind_continuous_scanner(jtag_dmi_stream_backend_t *backend, bool periodic)
{
    (void)backend;
    (void)periodic;
}
