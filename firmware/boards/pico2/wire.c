// SPDX-License-Identifier: BSD-3-Clause
#include "board_hal.h"
#include "jtag_gpio.h"
#include "scan_dr.h"
#include "probex_usb.h"
#include "probex_pal.h"
#include "scan.pio.h"
#include "swd_wire.h"
#include <string.h>

enum { TDI = 2, TDO = 5 };
enum link { OFF, SWD, JTAG, ARM_JTAG };
static volatile enum link active;
static unsigned swd_offset, jtag_offset;
static volatile unsigned rate;
static bool initialized, driving, overridden;
static probex_usb_reset_guard_t guard;

// Bound before the first scan. Keep the same checks as the USB dispatcher.
static inline bool reset_pending(void)
{
    return *guard.requested || *guard.rx_overflow || probex_pal_usb_link_event_pending();
}

bool probex_board_jtag_clock_supported(uint32_t hz)
{
    if (hz == 100000 || hz == 500000) return true;
    if (!hz || hz > probex_board_info()->jtag_max_clock_hz || hz % 1000000) return false;
    return (probex_board_info()->arm_jtag_clock_bitmap_word0 & (1U << (hz / 1000000))) != 0;
}

bool probex_board_arm_jtag_rate_supported(uint32_t hz) { return probex_board_jtag_clock_supported(hz); }
bool probex_wire_jtag_prepare(uint32_t hz) { return probex_board_jtag_clock_supported(hz); }
bool probex_swd_rate_supported(uint32_t hz)
{
    return hz <= probex_board_info()->swd_max_clock_hz && probex_board_jtag_clock_supported(hz);
}
bool probex_board_swd_prepare_clock(uint32_t hz) { return probex_swd_rate_supported(hz); }

void probex_board_jtag_get_supported_frequency_bitmap(uint32_t words[4])
{
    words[0] = probex_board_info()->arm_jtag_clock_bitmap_word0;
    words[1] = words[2] = 0;
    words[3] = probex_board_info()->arm_jtag_clock_bitmap_word3;
}

uint32_t probex_board_jtag_half_period_cycles(uint32_t hz)
{
    return hz ? probex_board_info()->cpu_clock_hz / hz / 2 : 0;
}

static void disconnect(void)
{
    for (unsigned pin = TDI; pin <= TDO; ++pin) {
        gpio_init(pin);
        gpio_disable_pulls(pin);
    }
    if (initialized) hw_clear_bits(&pio0->input_sync_bypass, (1u << TDO) | (1u << MODE));
    pico2_cjtag_disconnect();
    pico2_wch_disconnect();
    overridden = false;
    active = OFF;
    rate = 0;
}

void probex_board_debug_pins_release(void)
{
    disconnect();
    if (initialized) pio_sm_set_enabled(pio0, SM, false);
}

void probex_board_debug_pins_emergency_disable(void)
{
    /* IRQ: disconnect pads immediately but let a foreground FIFO wait finish. */
    disconnect();
    probex_board_target_reset_release();
}

void probex_board_debug_pins_clear_park(void) {} /* No retained lease. */
void probex_board_debug_pins_park(void) { probex_board_debug_pins_release(); }

static bool start(enum link link, uint32_t hz)
{
    if (!(link == SWD ? probex_swd_rate_supported(hz) : probex_board_jtag_clock_supported(hz)) ||
        probex_usb_protocol_reset_pending())
        return false;
    if (!initialized) {
        pio_sm_claim(pio0, SM);
        swd_offset = pio_add_program(pio0, &swd_program);
        jtag_offset = pio_add_program(pio0, &jtag_program);
        guard = probex_usb_bind_reset_guard();
        initialized = true;
    }
    probex_board_debug_pins_release();
    bool swd = link == SWD;
    pio_sm_config cfg = swd ? swd_program_get_default_config(swd_offset)
                            : jtag_program_get_default_config(jtag_offset);
    // A quarter-period delay misses the STM32F103 SWDIO window at low
    // rates. Keep the delayed sample at high rates for input setup time.
    if (swd && hz <= SAMPLE_EARLY_MAX_HZ)
        sm_config_set_wrap(&cfg, swd_offset + swd_offset_early, swd_offset + swd_offset_count);
    bool late = link == ARM_JTAG && hz >= SAMPLE_LATE_MIN_HZ;
    if (late)
        sm_config_set_wrap(&cfg, jtag_offset + jtag_offset_late, jtag_offset + jtag_offset_count);
    sm_config_set_sideset_pins(&cfg, CLK);
    sm_config_set_out_pins(&cfg, swd ? MODE : TDI, swd ? 1 : 2);
    sm_config_set_in_pins(&cfg, swd ? MODE : TDO);
    sm_config_set_in_shift(&cfg, true, true, swd ? 32 : 16);
    sm_config_set_out_shift(&cfg, true, true, 32);
    sm_config_set_clkdiv(&cfg, (float)probex_board_info()->cpu_clock_hz / ((late ? 5 : 4) * hz));
    if (pio_sm_init(pio0, SM, swd ? swd_offset : jtag_offset, &cfg) != PICO_OK)
        return false;
    const unsigned mask = (1u << TDI) | (1u << MODE) | (1u << CLK);
    pio_sm_set_pins_with_mask(pio0, SM, 0, mask);
    pio_sm_set_pindirs_with_mask(pio0, SM, swd ? (1u << CLK) : mask, mask);
    uint32_t irq = save_and_disable_interrupts();
    if (probex_usb_protocol_reset_pending()) {
        restore_interrupts(irq);
        return false;
    }
    for (unsigned pin = swd ? MODE : TDI; pin <= (swd ? CLK : TDO); ++pin)
        pio_gpio_init(pio0, pin);
    /* TDO and SWDIO are synchronous to our clock. Above 15 MHz the two extra input
     * synchronizer cycles can move the sample into the preceding bit. */
    if (hz > 15000000)
        hw_set_bits(&pio0->input_sync_bypass, 1u << (swd ? MODE : TDO));
    gpio_pull_up(MODE);
    pio_sm_set_enabled(pio0, SM, true);
    active = link;
    driving = !swd;
    rate = hz;
    restore_interrupts(irq);
    return true;
}

bool probex_board_debug_pins_acquire(uint32_t hz) { return start(JTAG, hz); }
bool probex_wire_arm_jtag_start(uint32_t hz) { return start(ARM_JTAG, hz); }
bool probex_wire_arm_jtag_active(void) { return active == ARM_JTAG; }
void probex_wire_arm_jtag_stop(void) { if (active == ARM_JTAG) probex_board_debug_pins_release(); }
bool probex_swd_start(uint32_t hz) { return start(SWD, hz); }
bool probex_swd_start_sequence(uint32_t hz) { return start(SWD, hz); }
void probex_swd_stop(void) { if (active == SWD) probex_board_debug_pins_release(); }

static void direction(bool drive)
{
    if (drive != driving) {
        pio_sm_set_consecutive_pindirs(pio0, SM, MODE, 1, drive);
        driving = drive;
    }
}

/* Static SWJ operations override the stalled SM, preserving unselected pins. */
static void override(unsigned pin, bool high)
{
    overridden = true;
    gpio_set_outover(pin, high ? GPIO_OVERRIDE_HIGH : GPIO_OVERRIDE_LOW);
}

bool probex_board_swj_pins(bool jtag, uint8_t output, uint8_t select, uint8_t *sample)
{
    if (!sample || active == OFF || jtag != (active != SWD)) return false;
    if (select & 2) {
        override(MODE, output & 2);
        direction(true);
    }
    if (jtag && (select & 4)) override(TDI, output & 4);
    if (select & 1) {
        busy_wait_us_32(1);
        override(CLK, output & 1);
    }
    busy_wait_us_32(1);
    *sample = gpio_get(CLK) | (gpio_get(MODE) << 1);
    if (jtag) *sample |= (gpio_get(TDI) << 2) | (gpio_get(TDO) << 3);
    return true;
}

static void resume_clock(void)
{
    if (!overridden) return;
    overridden = false;
    gpio_set_outover(CLK, GPIO_OVERRIDE_NORMAL);
    gpio_set_outover(MODE, GPIO_OVERRIDE_NORMAL);
    if (active != SWD) gpio_set_outover(TDI, GPIO_OVERRIDE_NORMAL);
}

static inline uint32_t swd_header(unsigned count, bool drive)
{
    return ((count - 1) << 16) | ((count & 31) << 1) | drive;
}

/* One FIFO transaction covers up to 64 clocks, including parity and
 * turnaround. The PIO pushes whole words followed by a partial word or zero. */
static bool __not_in_flash_func(swd_shift)(unsigned count, bool drive, uint64_t tx, uint64_t *rx)
{
    if (active != SWD || !count || count > 64 || reset_pending())
        return false;
    resume_clock();
    unsigned tail = count & 31;
    uint32_t header = swd_header(count, drive);
    pio_sm_put(pio0, SM, header);
    pio_sm_put(pio0, SM, (uint32_t)tx);
    if (count > 32) pio_sm_put(pio0, SM, tx >> 32);

    uint64_t raw = 0;
    for (unsigned i = 0; i < count / 32; ++i)
        raw |= (uint64_t)pio_sm_get_blocking(pio0, SM) << (32 * i);
    uint32_t last = pio_sm_get_blocking(pio0, SM);
    if (tail) raw |= (uint64_t)(last >> (32 - tail)) << (count - tail);
    driving = drive;
    if (rx) *rx = raw;
    return active == SWD && !reset_pending();
}

bool swd_wire_phase(unsigned period, unsigned clocks, bool drive, uint32_t tx,
                    uint32_t *capture, uint32_t *prefix)
{
    uint64_t raw, data = tx;
    if (drive && clocks > 32) data |= (uint64_t)__builtin_parity(tx) << 32;
    if (!period || !swd_shift(clocks, drive, data, &raw)) return false;
    if (clocks > 32) {
        if (prefix) *prefix = (uint32_t)raw & 3;
        raw >>= clocks - 32;
    }
    if (capture) *capture = (uint32_t)raw;
    return true;
}

bool __not_in_flash_func(probex_swd_sequence)(unsigned bits, bool drive, uint64_t tx, uint64_t *rx)
{
    return swd_shift(bits, drive, tx, drive ? NULL : rx);
}

// Queue the request and turnaround together. Only the ACK decides whether
// to drive the data phase. The shared recovery path handles WAIT/FAULT/ORUN.
static inline __attribute__((always_inline)) bool exchange(uint8_t request, uint32_t *data, uint8_t *ack)
{
    if (!ack) return false;
    uint32_t dummy = 0;
    if (!data) data = &dummy;
    bool read = request & SWD_REQ_READ;
    unsigned code = request & 15u;
    // Bit n of 0x6996 gives the parity of the four-bit request n.
    unsigned header = 0x81u | (code << 1) | (((0x6996u >> code) & 1u) << 5);
    for (unsigned attempt = 0; attempt < SWD_MAX_ATTEMPTS; ++attempt) {
        *ack = SWD_NO_ACK;
        if (active != SWD || reset_pending()) return false;
        resume_clock();
        pio_sm_put(pio0, SM, swd_header(8, true));
        pio_sm_put(pio0, SM, header);
        pio_sm_put(pio0, SM, swd_header(read ? 4 : 5, false));
        pio_sm_put(pio0, SM, 0);
        (void)pio_sm_get_blocking(pio0, SM);
        *ack = (pio_sm_get_blocking(pio0, SM) >> (read ? 29 : 28)) & 7;
        driving = false;
        if (active != SWD || reset_pending()) return false;
        if (*ack != SWD_ACK_OK) {
            if (!swd_wire_finish(rate, request, data, *ack, 8)) return false;
            if (*ack == SWD_ACK_WAIT && !(request & SWD_REQ_ORUN)) continue;
            return true;
        }

        // RX is empty and the SM has consumed all four request words.
        // Read parity and turnaround share the second RX word. Start idle
        // clocks before checking parity, including on a parity failure.
        pio_sm_put(pio0, SM, swd_header(read ? 34 : 41, !read));
        pio_sm_put(pio0, SM, read ? 0 : *data);
        pio_sm_put(pio0, SM, read ? 0 : __builtin_parity(*data));
        if (read) {
            pio_sm_put(pio0, SM, swd_header(8, true));
            pio_sm_put_blocking(pio0, SM, 0);
        }
        uint32_t word = pio_sm_get_blocking(pio0, SM);
        uint32_t tail = pio_sm_get_blocking(pio0, SM);
        if (read) (void)pio_sm_get_blocking(pio0, SM);
        driving = true;
        if (active != SWD || reset_pending()) return false;
        if (read) {
            if (((tail >> 30) & 1u) != (unsigned)__builtin_parity(word)) return false;
            *data = word;
        }
        return true;
    }
    return true; // WAIT exhausted, reported through ack.
}

bool __not_in_flash_func(probex_swd_exchange)(uint8_t request, uint32_t *data, uint8_t *ack)
{
    return exchange(request, data, ack);
}

bool probex_swd_transfer(uint32_t hz, bool select, uint8_t request, uint32_t *data, uint8_t *ack)
{
    if (!probex_swd_start(hz)) return false;
    bool ok = (!select || swd_wire_select_sequence(rate)) && probex_swd_exchange(request, data, ack);
    probex_swd_stop();
    return ok;
}

bool __not_in_flash_func(probex_swd_mem_ap_burst)(unsigned words, const uint8_t *write, uint8_t *read)
{
    for (unsigned i = 0; i < words; ++i) {
        uint32_t word = write ? probex_load_le32(write + 4*i) : 0;
        uint8_t ack;
        if (!(write ? exchange(0xd, &word, &ack) : exchange(0xf, &word, &ack)) || ack != SWD_ACK_OK)
            return false;
        if (read) probex_store_le32(read + 4*i, word);
    }
    return true;
}

static bool jtag_ready(uint32_t hz)
{
    return (active == ARM_JTAG || active == JTAG) && rate == hz && !reset_pending();
}

static bool jtag_running(void) { return active == JTAG || active == ARM_JTAG; }

static bool __not_in_flash_func(jtag_shift)(const uint8_t *cycles, uint32_t fill, uint8_t *tdo, size_t bits, uint32_t hz)
{
    if (!jtag_ready(hz)) return false;
    resume_clock();
    return scan_fifo(pio0, cycles, fill, 0, tdo, bits, jtag_running);
}

bool probex_board_jtag_execute(const uint8_t *cycles, uint8_t *tdo, size_t bits,
                               uint32_t half, uint32_t hz)
{
    (void)half;
    return cycles && bits && jtag_shift(cycles, 0, tdo, bits, hz);
}

bool probex_board_jtag_repeat(bool tms, bool tdi, size_t count, uint32_t half, uint32_t hz)
{
    (void)half;
    return jtag_shift(NULL, (tdi | (tms << 1)) * 0x55555555U, NULL, count, hz);
}

bool probex_board_jtag_clock_sample(bool tms, bool tdi, uint32_t half, uint32_t hz, bool *tdo)
{
    (void)half;
    if (!tdo || !jtag_ready(hz)) return false;
    uint8_t sample;
    if (!jtag_shift(NULL, tdi | (tms << 1), &sample, 1, hz)) return false;
    *tdo = sample != 0;
    return true;
}

static inline __attribute__((always_inline)) bool scan_dr(unsigned width, uint64_t request, unsigned idle, uint64_t *response)
{
    if (!jtag_running() || reset_pending()) return false;
    resume_clock();
    unsigned extra = MIN(idle, 64 - (width + 5));
    uint64_t result = fifo_dr(pio0, width, request, width + 5 + extra);
    if (!jtag_running() || reset_pending()) return false;
    if (idle > extra && !jtag_shift(NULL, 0, NULL, idle - extra, rate)) return false;
    *response = result;
    return true;
}

bool __not_in_flash_func(probex_board_jtag_scan_dr_41_idle)(const uint8_t tdi[6], uint8_t tdo[6], uint32_t idle,
                                       uint32_t half, uint32_t hz)
{
    (void)half;
    uint64_t request = 0, response;
    if (!tdi || !tdo || hz != rate) return false;
    memcpy(&request, tdi, 6);
    if (!scan_dr(41, request, idle, &response)) return false;
    memcpy(tdo, &response, 6);
    return true;
}

static inline __attribute__((always_inline)) bool scan41(uint64_t request, uint32_t idle, uint64_t *response)
{
    return active == JTAG && scan_dr(41, request, idle, response);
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

bool probex_board_jtag_bind_dmi_stream_backend(uint32_t hz, jtag_dmi_stream_backend_t *backend)
{
    if (!backend || !jtag_ready(hz)) return false;
    *backend = (jtag_dmi_stream_backend_t){
        .scan_data = jtag_gpio_scan_dr_41_idle,
        .scan_status = jtag_gpio_scan_dr_41_idle_status,
        .scan_data_packed = dmi_data,
        .scan_status_packed = dmi_status,
        .scan_status_packed_word = dmi_status_word,
        .burst = dmi_burst,
    };
    return true;
}

bool __not_in_flash_func(probex_arm_jtag_scan)(uint64_t request, bool bypass, bool capture, uint64_t *response)
{
    if (active != ARM_JTAG || !response || !scan_dr(35 + bypass, request, 0, response))
        return false;
    *response &= capture ? (1ULL << 35) - 1 : 7;
    return true;
}

unsigned probex_wire_arm_jtag_mem_batch(bool bypass, unsigned words, const uint8_t *write,
                                        uint8_t *read, unsigned idle, uint8_t *ack)
{
    if (!ack) return 0;
    *ack = 0;
    for (unsigned i = 0; i < words; ++i) {
        uint64_t word = write ? probex_load_le32(write + 4*i) : 0;
        uint64_t response;
        if (active != ARM_JTAG || !scan_dr(35 + bypass, (word << 3) | (write ? 6 : 7), idle, &response)) {
            *ack = 0;
            return i;
        }
        *ack = response & 7;
        if (*ack != 2) return i;
        /* The first response belongs to the previous transaction. */
        if (read && i) probex_store_le32(read + 4*(i - 1), response >> 3);
    }
    return words;
}

#ifdef PROBEX_ARM_WORKER
#include "arm_worker.h"

/* APACC stays on bank 1. SWD overlaps the next header with incoming
 * data. JTAG needs a gap after Update-DR for the target AP to finish. */
bool pico2_sample_words(bool jtag, bool bypass, const uint8_t *requests, unsigned n, uint32_t *values)
{
    bool ok = true;
    if (jtag) {
        const unsigned clocks = 47;
        const uint32_t header = ((clocks - 1) << 16) | (clocks & 15);
        const uint32_t end = 0xaU << (2 * (5 + bypass));
        pio_sm_put(pio0, SM, header);
        pio_sm_put(pio0, SM, spread(requests[0] << 3) | 2);
        pio_sm_put(pio0, SM, 0);
        pio_sm_put(pio0, SM, end);
        for (unsigned i = 0; i < n; ++i) {
            uint32_t lo = pio_sm_get_blocking(pio0, SM) >> 16;
            lo |= pio_sm_get_blocking(pio0, SM) & 0xffff0000u;
            uint32_t hi = pio_sm_get_blocking(pio0, SM) >> (64 - clocks);
            if (((lo >> 3) & 7) != 2)
                return false;
            if (i + 1 < n) {
                busy_wait_at_least_cycles(24);
                pio_sm_put(pio0, SM, header);
                pio_sm_put_blocking(pio0, SM, spread(requests[i+1] << 3) | 2);
                pio_sm_put_blocking(pio0, SM, 0);
                pio_sm_put_blocking(pio0, SM, end);
            }
            values[i] = (lo >> 6) | (hi << 26);
        }
        return active == ARM_JTAG;
    }
    pio_sm_put(pio0, SM, swd_header(8, true));
    pio_sm_put(pio0, SM, requests[0]);
    pio_sm_put(pio0, SM, swd_header(4, false));
    pio_sm_put(pio0, SM, 0);
    for (unsigned i = 0; i < n; ++i) {
        (void)pio_sm_get_blocking(pio0, SM);
        unsigned ack = pio_sm_get_blocking(pio0, SM) >> 29;
        if (ack != SWD_ACK_OK) {
            driving = false;
            (void)swd_wire_finish(rate, SWD_REQ_READ, NULL, ack, 8);
            return false;
        }
        pio_sm_put(pio0, SM, swd_header(34, false));
        pio_sm_put(pio0, SM, 0);
        pio_sm_put(pio0, SM, 0);
        if (i + 1 < n) {
            pio_sm_put(pio0, SM, swd_header(8, true));
            pio_sm_put_blocking(pio0, SM, requests[i+1]);
            pio_sm_put_blocking(pio0, SM, swd_header(4, false));
            pio_sm_put_blocking(pio0, SM, 0);
        } else {
            pio_sm_put(pio0, SM, swd_header(1, true));
            pio_sm_put_blocking(pio0, SM, 0);
        }
        uint32_t word = pio_sm_get_blocking(pio0, SM);
        uint32_t tail = pio_sm_get_blocking(pio0, SM);
        ok &= ((tail >> 30) & 1) == (unsigned)__builtin_parity(word);
        values[i] = word;
    }
    (void)pio_sm_get_blocking(pio0, SM);
    driving = true;
    return ok && active == SWD;
}
#endif
