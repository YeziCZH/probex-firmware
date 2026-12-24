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
#ifdef PROBEX_ARM_WORKER
static pio_sm_config normal_config;
#endif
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
#ifdef PROBEX_ARM_WORKER
    normal_config = cfg;
#endif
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

#include "hardware/structs/systick.h"

/* Only APACC is selected here. With ORUNDETECT disabled a WAIT
 * rejects the outgoing scan, so retry it without advancing the lane. */
static inline bool sparse_scan(bool bypass, uint64_t request, uint32_t *previous, unsigned *retries)
{
    for (unsigned n = 0; n <= 8; ++n) {
        uint64_t rx;
        if (active != ARM_JTAG || !scan_dr(35 + bypass, request, n ? 8 : 2, &rx))
            return false;
        if ((rx & 7) == 2) {
            if (previous)
                *previous = (uint32_t)(rx >> 3);
            return true;
        }
        if ((rx & 7) != 1 || n == 8)
            return false;
        ++*retries;
    }
    return false;
}

bool __not_in_flash_func(pico2_sparse_read)(bool jtag, bool bypass, const uint32_t *addresses,
                                          unsigned words, unsigned sequential, uint32_t *data,
                                          bool primed, unsigned *retries)
{
    /* TAR starts and finishes on lane zero. Bit i means a DRW read
     * can retire word i while requesting the following word.
     * The caller primes the first JTAG DRW after each status check. */
    if (jtag) {
        if (!primed && !sparse_scan(bypass, 7, NULL, retries))
            return false;
        for (unsigned i = 0; i < words; ++i) {
            unsigned next = i + 1 == words ? 0 : i + 1;
            if (sequential & (1U << i)) {
                if (!sparse_scan(bypass, 7, &data[i], retries))
                    return false;
                continue;
            }
            if (!sparse_scan(bypass, ((uint64_t)addresses[next] << 3) | 2U, &data[i], retries) ||
                (next && !sparse_scan(bypass, 7, NULL, retries)))
                return false;
        }
        return true;
    }

    /* Prime each run once. A further DRW retires the previous word.
     * A TAR write discards posted data, so drain before each jump. */
    uint8_t ack;
    uint32_t dummy = 0;
    for (unsigned i = 0; i < words; ++i) {
        if ((!i || !(sequential & (1U << (i - 1)))) &&
            (!exchange(0x0f, &dummy, &ack) || ack != SWD_ACK_OK))
            return false;
        if (sequential & (1U << i)) {
            if (!exchange(0x0f, &data[i], &ack) || ack != SWD_ACK_OK)
                return false;
        } else {
            uint32_t next = addresses[i + 1 == words ? 0 : i + 1];
            if (!exchange(0x0e, &data[i], &ack) || ack != SWD_ACK_OK ||
                !exchange(0x05, &next, &ack) || ack != SWD_ACK_OK)
                return false;
        }
    }
    return true;
}

static struct {
    uint32_t tx[4];
    unsigned n, left, next, offset, groups;
    uint32_t first, ticks;
    unsigned retries, streak, peak, idle, minimum, clean;
    probex_status_t status;
    bool jtag;
} stream;

void pico2_wait_stats(uint8_t *dst)
{
    probex_store_le32(dst, stream.retries);
    probex_store_le32(dst + 4, stream.streak);
    probex_store_le32(dst + 8, stream.peak);
}

static inline uint32_t paced_scan(unsigned lane, unsigned idle)
{
    uint32_t scan = stream.tx[lane];
    unsigned budget = scan & 0xfffU;
    return (scan - MIN(budget, 5 * idle)) | ((idle - 1) << 28);
}

/* ORUNDETECT is off during this read-only stream. WAIT rejects the
 * outgoing request; discard its invalid data and keep the same lane.
 * Never queue a successor until ACK has arrived. */
static inline probex_status_t queue_jtag(unsigned k)
{
    unsigned waits = 0;
    for (;;) {
        uint32_t ack = pio_sm_get_blocking(pio0, SM) >> 29;
        if (!k)
            stream.ticks = systick_hw->cvr;
        if (ack == 2) {
            if (stream.left) {
                unsigned next = k + 1 == stream.n ? 0 : k + 1;
                if (++stream.clean == 24) {
                    stream.clean = 0;
                    if (stream.idle > stream.minimum)
                        stream.idle -= stream.idle > 8 ? 1 : 2;
                }
                unsigned idle = stream.idle;
                pio_sm_put(pio0, SM, paced_scan(next, idle));
                --stream.left;
            }
            return PROBER_STATUS_OK;
        }
        if (ack != 1)
            return PROBER_STATUS_IO_FAULT;
        if (++waits > 8 || reset_pending())
            return waits > 8 ? PROBER_STATUS_TIMEOUT : PROBER_STATUS_CANCELLED;
        stream.clean = 0;
        stream.idle = MIN(16U, stream.idle + (stream.idle < 8 ? 2 : 4));
        stream.peak = MAX(stream.peak, stream.idle);
        stream.streak = MAX(stream.streak, waits);
        ++stream.retries;
        pio_sm_put(pio0, SM, paced_scan(k, stream.idle));
        (void)pio_sm_get_blocking(pio0, SM);
    }
}

/* Prefetch the first response before handing the prior block to USB. */
static inline void sample_first(void)
{
    if (stream.jtag) {
        stream.status = queue_jtag(0);
    } else {
        stream.first = pio_sm_get_blocking(pio0, SM);
        stream.ticks = systick_hw->cvr;
    }
}

/* PIO0 is exclusively owned throughout the MEM-AP lease. Swap its
 * instruction RAM without changing the pins or reselecting the DP. */
void pico2_sample_start(bool jtag, bool bypass, const uint8_t *requests, unsigned lanes,
                        unsigned interval, unsigned groups)
{
    const pio_program_t *program = jtag ? &mem_jtag_program : &mem_swd_program;
    pio_sm_set_enabled(pio0, SM, false);
    pio_remove_program(pio0, &swd_program, swd_offset);
    pio_remove_program(pio0, &jtag_program, jtag_offset);
    unsigned off = pio_add_program(pio0, program);
    stream.offset = off;
    stream.jtag = jtag;
    stream.status = PROBER_STATUS_OK;
    stream.clean = stream.retries = stream.streak = 0;
    /* In free-running mode six real IDLE clocks avoid recurring WAIT
     * on F103 at 30 MHz. Timed streams already have a low hold. */
    stream.minimum = jtag && lanes == 1 && interval < 500 ? 6 : 2;
    stream.peak = stream.idle = stream.minimum;
    stream.n = lanes;
    stream.groups = groups;
    pio_sm_config cfg = jtag ? mem_jtag_program_get_default_config(off)
                             : mem_swd_program_get_default_config(off);
    sm_config_set_sideset_pins(&cfg, CLK);
    sm_config_set_set_pins(&cfg, jtag ? TDI : MODE, jtag ? 2 : 1);
    sm_config_set_out_pins(&cfg, jtag ? TDI : MODE, jtag ? 2 : 1);
    sm_config_set_in_pins(&cfg, jtag ? TDO : MODE);
    sm_config_set_in_shift(&cfg, true, true, 32);
    sm_config_set_out_shift(&cfg, true, false, 32);
    pio_sm_init(pio0, SM, off, &cfg);
    /* 150 MHz PIO, five cycles per wire clock. Including the first
     * hold iteration, mem_swd takes 248 cycles and mem_jtag takes
     * 205 + 5*bypass cycles plus five cycles per real idle clock. */
    for (unsigned i = 0; i < lanes; ++i) {
        unsigned cycles = (i + 1) * interval / lanes - i * interval / lanes;
        if (jtag) {
            unsigned hold = cycles - (205 + 5 * bypass);
            stream.tx[i] = hold | (2U << 12) | (spread(requests[i]) << 17)
                           | ((30U + bypass) << 23);
        } else {
            stream.tx[i] = requests[i] | ((cycles - 248) << 8);
        }
    }
    if (jtag) {
        pio_sm_put(pio0, SM, paced_scan(0, stream.minimum));
    } else {
        for (unsigned i = 0; i < 4; ++i)
            pio_sm_put(pio0, SM, stream.tx[i % lanes]);
    }
    stream.left = groups * lanes - (jtag ? 1 : 4);
    stream.next = 4 % lanes;
    pio_sm_set_enabled(pio0, SM, true);
    sample_first();
}

probex_status_t __attribute__((noinline)) pico2_sample_words(uint32_t *ticks, uint8_t *previous, uint8_t *lane, unsigned stride)
{
    *ticks = stream.ticks;
    for (unsigned k = 0; k < stream.n; ++k) {
        uint32_t value;
        if (stream.jtag) {
            probex_status_t status = k ? queue_jtag(k) : stream.status;
            if (status != PROBER_STATUS_OK)
                return status;
            value = pio_sm_get_blocking(pio0, SM);
        } else {
            uint32_t lo = k ? pio_sm_get_blocking(pio0, SM) : stream.first;
            if (stream.left) {
                pio_sm_put(pio0, SM, stream.tx[stream.next]);
                if (++stream.next == stream.n)
                    stream.next = 0;
                --stream.left;
            }
            uint32_t hi = pio_sm_get_blocking(pio0, SM);
            value = (lo >> 3) | (hi << 1);
            if ((lo & 7) != 1 || (hi >> 31) != (unsigned)__builtin_parity(value))
                return PROBER_STATUS_IO_FAULT;
        }
        if (previous)
            probex_store_le32(previous, value);
        previous = lane;
        if (lane && k + 1 < stream.n)
            lane = (uint8_t *)((uintptr_t)lane + stride);
    }
    if (--stream.groups)
        sample_first();
    if (pio0->fdebug & ((1U << PIO_FDEBUG_RXSTALL_LSB) |
                        (stream.groups ? 1U << PIO_FDEBUG_TXSTALL_LSB : 0)))
        return PROBER_STATUS_OVERFLOW;
    return active == OFF ? PROBER_STATUS_CANCELLED : PROBER_STATUS_OK;
}

void pico2_sample_stop(void)
{
    /* Finish queued read-only scans in Idle before restoring the
     * normal TAP driver. Never wait indefinitely on a reset or bad ACK. */
    uint32_t start = time_us_32();
    while (!(pio0->fdebug & (1U << PIO_FDEBUG_TXSTALL_LSB)) &&
           active != OFF && time_us_32() - start < 80) {
        if (!pio_sm_is_rx_fifo_empty(pio0, SM))
            (void)pio_sm_get(pio0, SM);
    }
    pio_sm_set_enabled(pio0, SM, false);
    pio_remove_program(pio0, stream.jtag ? &mem_jtag_program : &mem_swd_program, stream.offset);
    swd_offset = pio_add_program(pio0, &swd_program);
    jtag_offset = pio_add_program(pio0, &jtag_program);
    pio_sm_init(pio0, SM, stream.jtag ? jtag_offset : swd_offset, &normal_config);
    driving = !stream.jtag;
    pio_sm_set_enabled(pio0, SM, true);
}
#endif
