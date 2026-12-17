/* SPDX-License-Identifier: BSD-3-Clause */
#include "tunnel_gpio.h"

#include <string.h>

#include "board.h"
#include "hpm_board_hw.h"
#include "hpm_csr_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_interrupt.h"
#include "hpm_mchtmr_drv.h"
#include "probex_isr_context.h"
#include "spi0_dma.h"
#include "tunnel_arm.h"
#include "tunnel_riscv_debug.h"

enum {
    GET_CAPS = 1, GET_PIN, ACQUIRE, RENEW, RELEASE, READ, GET_IO_CAPS,
    RUN = 0x10, GET_RESULT, CANCEL, RUN_IO,
    SET = 1, SAMPLE, DELAY, PULSE, WAIT_LEVEL, WAIT_EDGE, DELAY_TICKS, SPI_TX,
    RUN_HEADER = 28, STEP_SIZE = 20, RESULT_HEADER = 56,
    STEP_LIMIT = 32, EDGE_LIMIT = 64, SPI_DATA_LIMIT = 1024,
    MAX_LEASE_MS = 30000, MAX_RUN_US = 2000000, MIN_PULSE_US = 100,
    SPI_INSTANCE_SHIFT = 8, SPI_INSTANCE_MASK = 7U << SPI_INSTANCE_SHIFT,
};

#include "probex_build_info.h"

#ifdef PROBEX_GPIO_TUNNEL_BOARD_HEADER
#include PROBEX_GPIO_TUNNEL_BOARD_HEADER
#else
#if PROBER_FIRMWARE_PROFILE_ID == 2
#define GPIO_HEADER "P1."
#else
#define GPIO_HEADER "J3."
#endif

static const struct {
    uint8_t pin;
    const char *name;
    const char *connector;
} lines[] = {
    {27, "PA27", GPIO_HEADER "23"},
    {28, "PA28", GPIO_HEADER "21"},
};
#define LINE_COUNT (sizeof(lines) / sizeof(lines[0]))
#define PORT GPIO_DI_GPIOA
#define GPIO_TUNNEL_IRQ IRQn_GPIO0_A
#define GPIO_TUNNEL_ASSIGN_PORT GPIOM_ASSIGN_GPIOA
#define GPIO_TUNNEL_PAD(pin) (IOC_PAD_PA00 + (pin))
#define GPIO_TUNNEL_DECLARE_ISR(isr) PROBEX_DECLARE_ISR_M(IRQn_GPIO0_A, isr)
#endif
#define LINE_MASK ((1U << LINE_COUNT) - 1U)

typedef struct {
    uint8_t kind;
    uint32_t mask, value, arg, timeout;
} gpio_step_t;

typedef struct {
    uint64_t start, end;
    uint32_t sample_mask, sample_high, edge_seq, sent;
    probex_status_t status;
} gpio_record_t;

typedef struct {
    uint64_t tick;
    uint8_t line, level;
} gpio_edge_t;

typedef struct {
    uint32_t id, mask, outputs, high;
    uint32_t last_id, released_id;
    uint64_t expires;
    uint8_t request[12];
} gpio_lease_t;

typedef struct {
    uint32_t id, lease_id, rising, falling, baseline, stable, candidates;
    uint32_t saved_output, last_match;
    uint64_t deadline, start, end, armed, step_due, stable_since, debounce;
    uint64_t changing_at[LINE_COUNT];
    uint16_t count, completed, records, edges, request_len, failed;
    uint8_t opcode, state, flags, spi_instance;
    bool waiting, level_match, cancelled, spi_open, spi_pending;
    probex_status_t status;
    gpio_step_t current_step;
    gpio_record_t record[STEP_LIMIT];
    gpio_edge_t edge[EDGE_LIMIT];
    uint8_t request[RUN_HEADER + STEP_LIMIT * STEP_SIZE + SPI_DATA_LIMIT];
} gpio_job_t;

typedef struct {
    gpio_lease_t lease;
    gpio_job_t job;
    volatile bool expired;
} gpio_instance_t;

/* Each board line has one logical instance with the same stable number. */
static gpio_instance_t instances[LINE_COUNT];
uint32_t g_probex_gpio_leased;
uint32_t g_probex_gpio_running;
static uint32_t timer_hz;

typedef struct {
    uint32_t mie;
    uint32_t gpio_priority;
} gpio_critical_t;

/* The GPIO tunnel only shares state with the GPIO and MCHTMR ISRs. Mask those
 * two sources instead of taking a machine-wide timer interrupt window. */
static gpio_critical_t gpio_critical_enter(void)
{
    gpio_critical_t state;
    state.gpio_priority = probex_hpm_mask_irq(GPIO_TUNNEL_IRQ);
    state.mie = read_csr(CSR_MIE);
    clear_csr(CSR_MIE, CSR_MIE_MTIE_MASK);
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    return state;
}

static void gpio_critical_exit(gpio_critical_t state)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if ((state.mie & CSR_MIE_MTIE_MASK) != 0U)
        set_csr(CSR_MIE, CSR_MIE_MTIE_MASK);
    else
        clear_csr(CSR_MIE, CSR_MIE_MTIE_MASK);
    intc_set_irq_priority(GPIO_TUNNEL_IRQ, state.gpio_priority);
}

static uint64_t us_ticks(uint32_t us)
{
    return ((uint64_t)us * timer_hz + 999999U) / 1000000U;
}

static uint32_t pad_mask(uint32_t mask)
{
    uint32_t pads = 0;
    for (uint8_t i = 0; i < LINE_COUNT; ++i)
        if (mask & (1U << i))
            pads |= 1U << lines[i].pin;
    return pads;
}

static uint32_t pin_levels(void)
{
    const uint32_t pads = gpio_read_port(HPM_GPIO0, PORT);
    uint32_t levels = 0;
    for (uint8_t i = 0; i < LINE_COUNT; ++i)
        levels |= ((pads >> lines[i].pin) & 1U) << i;
    return levels;
}

static void set_lines(gpio_lease_t *lease, uint32_t mask, uint32_t value)
{
    const uint32_t pads = pad_mask(mask);
    gpio_critical_t irq = gpio_critical_enter();
    HPM_GPIO0->DO[PORT].VALUE = (HPM_GPIO0->DO[PORT].VALUE & ~pads) | pad_mask(value);
    lease->high = (lease->high & ~mask) | value;
    gpio_critical_exit(irq);
}

static void configure(uint8_t id, uint8_t mode, uint8_t bias, uint8_t initial)
{
    const uint8_t pin = lines[id].pin;
    gpio_set_pin_input(HPM_GPIO0, PORT, pin);
    gpiom_set_pin_controller(HPM_GPIOM, GPIO_TUNNEL_ASSIGN_PORT, pin, gpiom_soc_gpio0);
    HPM_IOC->PAD[GPIO_TUNNEL_PAD(pin)].PAD_CTL = IOC_PAD_PAD_CTL_HYS_SET(1) |
        IOC_PAD_PAD_CTL_DS_SET(2) | IOC_PAD_PAD_CTL_OD_SET(mode == 2U) |
        IOC_PAD_PAD_CTL_PE_SET(bias != 0U) | IOC_PAD_PAD_CTL_PS_SET(bias == 1U);
    HPM_IOC->PAD[GPIO_TUNNEL_PAD(pin)].FUNC_CTL = IOC_PAD_FUNC_CTL_LOOP_BACK_MASK;
    if (mode != 0U)
        gpio_set_pin_output_with_initial(HPM_GPIO0, PORT, pin, initial);
}

static uint32_t instance_bit(const gpio_instance_t *instance)
{
    return 1U << (instance - instances);
}

static void release_pin(const gpio_instance_t *instance)
{
    const uint8_t pin = lines[instance - instances].pin;
    const uint32_t pad = 1U << pin;
    HPM_GPIO0->OE[PORT].CLEAR = pad;
    HPM_GPIO0->IE[PORT].CLEAR = pad;
    HPM_IOC->PAD[GPIO_TUNNEL_PAD(pin)].PAD_CTL = IOC_PAD_PAD_CTL_HYS_SET(1);
}

/* Called with interrupts masked. A single compare services all lease deadlines. */
static bool schedule_lease_expiry(bool enable_irq)
{
    uint64_t next = UINT64_MAX;
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        const gpio_instance_t *instance = &instances[id];
        if (instance->lease.id != 0U && !instance->expired && instance->lease.expires < next) {
            next = instance->lease.expires;
        }
    }
    disable_mchtmr_irq();
    if (next != UINT64_MAX) {
        mchtmr_set_compare_value(HPM_MCHTMR, next);
        if (enable_irq)
            enable_mchtmr_irq();
        return true;
    }
    return false;
}

SDK_DECLARE_MCHTMR_ISR(gpio_lease_expiry_isr)
void gpio_lease_expiry_isr(void)
{
    const uint64_t now = probex_pal_timer_ticks();
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        gpio_instance_t *instance = &instances[id];
        if (instance->lease.id != 0U && !instance->expired && now >= instance->lease.expires) {
            release_pin(instance);
            instance->expired = true;
        }
    }
    (void)schedule_lease_expiry(true);
}

static void restore_lines(gpio_instance_t *instance)
{
    if (instance->lease.id == 0U) {
        return;
    }
    gpio_critical_t irq = gpio_critical_enter();
    release_pin(instance);
    g_probex_gpio_leased &= ~instance_bit(instance);
    instance->lease.released_id = instance->lease.id;
    instance->lease.id = 0;
    instance->lease.mask = 0;
    instance->expired = false;
    if (schedule_lease_expiry(false))
        irq.mie |= CSR_MIE_MTIE_MASK;
    else
        irq.mie &= ~CSR_MIE_MTIE_MASK;
    gpio_critical_exit(irq);
}

static void edge_commit(gpio_job_t *job, uint8_t id, bool high, uint64_t tick)
{
    const uint32_t bit = 1U << id;
    job->stable = (job->stable & ~bit) | (high ? bit : 0U);
    if (((high ? job->rising : job->falling) & bit) == 0U)
        return;

    if (job->edges == EDGE_LIMIT) {
        job->flags |= 2U;
        HPM_GPIO0->IE[PORT].CLEAR = pad_mask(job->rising | job->falling);
        return;
    }
    job->edge[job->edges++] = (gpio_edge_t){tick, id, high};
}

static void debounce_edges(gpio_job_t *job, uint64_t now)
{
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        const uint32_t bit = 1U << id;
        if (((job->candidates ^ job->stable) & bit) != 0U &&
            now >= job->changing_at[id] && now - job->changing_at[id] >= job->debounce)
            edge_commit(job, id, (job->candidates & bit) != 0U, job->changing_at[id]);
    }
}

GPIO_TUNNEL_DECLARE_ISR(gpio_tunnel_isr)
void gpio_tunnel_isr(void)
{
    const uint32_t armed_pads = pad_mask(g_probex_gpio_running);
    const uint32_t pending = HPM_GPIO0->IF[PORT].VALUE & HPM_GPIO0->IE[PORT].VALUE & armed_pads;
    HPM_GPIO0->IF[PORT].VALUE = pending;
    if (pending == 0U) {
        return;
    }

    const uint64_t now = probex_pal_timer_ticks();
    const uint32_t high = pin_levels();
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        if ((pending & (1U << lines[id].pin)) == 0U) {
            continue;
        }
        gpio_job_t *job = &instances[id].job;
        const uint32_t bit = 1U << id;
        if (((job->stable ^ job->candidates) & bit) != 0U &&
            now - job->changing_at[id] >= job->debounce) {
            edge_commit(job, id, (job->candidates & bit) != 0U, job->changing_at[id]);
        }
        job->candidates = (job->candidates & ~bit) | (high & bit);
        job->changing_at[id] = now;
        if (job->debounce == 0U && ((job->stable ^ high) & bit) != 0U) {
            edge_commit(job, id, (high & bit) != 0U, now);
        }
    }
}

static void start_job(gpio_job_t *job, uint64_t now)
{
    job->state = 1;
    job->start = now;
    const uint32_t listen = job->rising | job->falling;
    if (listen == 0U)
        return;

    gpio_critical_t irq = gpio_critical_enter();
    const uint32_t pads = pad_mask(listen);
    HPM_GPIO0->IE[PORT].CLEAR = pads;
    for (uint8_t id = 0; id < LINE_COUNT; ++id)
        if (listen & (1U << id))
            gpio_config_pin_interrupt(HPM_GPIO0, PORT, lines[id].pin, gpio_interrupt_trigger_edge_both);
    HPM_GPIO0->IF[PORT].VALUE = pads;
    job->baseline = pin_levels() & listen;
    job->stable = job->candidates = job->baseline;
    job->armed = probex_pal_timer_ticks();
    job->flags |= 1U;
    intc_m_enable_irq(GPIO_TUNNEL_IRQ);
    HPM_GPIO0->IE[PORT].SET = pads;
    irq.gpio_priority = 2U;
    gpio_critical_exit(irq);
}

static void finish_job(gpio_instance_t *instance, probex_status_t status, uint16_t failed)
{
    gpio_job_t *job = &instance->job;
    if (job->spi_pending) {
        probex_spi_transfer_cancel();
        job->spi_pending = false;
    }
    gpio_critical_t irq = gpio_critical_enter();
    HPM_GPIO0->IE[PORT].CLEAR = pad_mask(job->rising | job->falling);
    HPM_GPIO0->IF[PORT].VALUE = pad_mask(job->rising | job->falling);
    gpio_critical_exit(irq);
    if (failed != UINT16_MAX && job->waiting) {
        gpio_record_t *rec = &job->record[failed];
        rec->status = status;
        rec->end = probex_pal_timer_ticks();
        job->records = failed + 1U;
    }
    if (status != PROBER_STATUS_OK) {
        job->flags |= 4U;
        if (job->spi_open)
            probex_spi_close(job->spi_instance);
        restore_lines(instance);
    }
    job->status = status;
    job->failed = failed;
    job->end = probex_pal_timer_ticks();
    job->state = 2;
    g_probex_gpio_running &= ~instance_bit(instance);
}

void tunnel_gpio_reset(void)
{
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        gpio_instance_t *instance = &instances[id];
        if (g_probex_gpio_running & (1U << id)) {
            finish_job(instance, PROBER_STATUS_CANCELLED, UINT16_MAX);
        }
        restore_lines(instance);
        instance->lease.last_id = instance->lease.released_id = 0;
        instance->job.id = 0;
    }
}

static uint32_t match_edge(const gpio_job_t *job, const gpio_step_t *step, uint64_t step_start)
{
    uint64_t from = job->armed;
    if (step->arg == UINT32_MAX)
        from = step_start;
    else if (step->arg != 0U)
        from = job->record[step->arg - 1U].start;

    for (uint32_t i = job->last_match; i < job->edges; ++i) {
        const gpio_edge_t *edge = &job->edge[i];
        if ((step->mask & (1U << edge->line)) != 0U &&
            (step->value & (edge->level ? 1U : 2U)) != 0U && edge->tick >= from)
            return i + 1U;
    }
    return 0;
}

static gpio_step_t decode_step(const uint8_t *p)
{
    return (gpio_step_t){p[0], probex_load_le32(p + 4), probex_load_le32(p + 8),
                        probex_load_le32(p + 12), probex_load_le32(p + 16)};
}

static void poll_instance(gpio_instance_t *instance)
{
    gpio_lease_t *lease = &instance->lease;
    gpio_job_t *job = &instance->job;
    if (lease->id == 0U)
        return;
    uint64_t now = probex_pal_timer_ticks();
    if (!(g_probex_gpio_running & instance_bit(instance))) {
        if (instance->expired || now >= lease->expires)
            restore_lines(instance);
        return;
    }

    gpio_critical_t irq = gpio_critical_enter();
    if (job->armed != 0U)
        debounce_edges(job, now);
    const bool overflow = (job->flags & 2U) != 0U;
    gpio_critical_exit(irq);
    if (job->spi_pending) {
        probex_status_t status;
        if (probex_spi_transfer_done(&status)) {
            probex_spi_transfer_reap();
            job->spi_pending = false;
            if (status != PROBER_STATUS_OK) {
                finish_job(instance, status, job->completed);
                return;
            }
            job->record[job->completed].sent = job->current_step.arg;
        }
    }
    if (job->cancelled || overflow || now >= job->deadline || instance->expired || now >= lease->expires) {
        finish_job(instance, job->cancelled ? PROBER_STATUS_CANCELLED : (overflow ? PROBER_STATUS_OVERFLOW : PROBER_STATUS_TIMEOUT),
                   job->waiting ? job->completed : UINT16_MAX);
        return;
    }
    if (job->state == 0U)
        start_job(job, now);

    const gpio_step_t *step = &job->current_step;
    gpio_record_t *rec = &job->record[job->completed];
    if (!job->waiting) {
        job->current_step = decode_step(job->request + RUN_HEADER + STEP_SIZE * job->completed);
        rec->start = probex_pal_timer_ticks();
        job->waiting = true;
        job->level_match = false;
        job->step_due = rec->start + us_ticks(step->timeout);
        if (step->kind == SET || step->kind == PULSE) {
            job->saved_output = lease->high & step->mask;
            set_lines(lease, step->mask, step->value);
            job->step_due = probex_pal_timer_ticks() + us_ticks(step->arg);
        } else if (step->kind == DELAY || step->kind == DELAY_TICKS) {
            if (step->kind == DELAY)
                job->step_due = rec->start + us_ticks(step->arg);
            else
                job->step_due = (job->completed == 0U ? job->start : job->record[job->completed - 1U].end) + step->arg;
        } else if (step->kind == SPI_TX) {
            const uint8_t *data = job->request + RUN_HEADER + STEP_SIZE * job->count + step->value;
            const probex_status_t status = probex_spi_transfer_start(job->spi_instance, (step->mask & 1U) != 0U,
                (step->mask & 2U) != 0U, false, data, step->arg, NULL, 0);
            if (status != PROBER_STATUS_OK) {
                finish_job(instance, status, job->completed);
                return;
            }
            job->spi_pending = true;
        }
    }

    now = probex_pal_timer_ticks();
    if (step->kind == SPI_TX && step->timeout != 0U && now >= job->step_due) {
        finish_job(instance, PROBER_STATUS_TIMEOUT, job->completed);
        return;
    }
    if (job->spi_pending) {
        return;
    }
    if (step->kind == DELAY || step->kind == DELAY_TICKS || step->kind == PULSE) {
        if (now < job->step_due)
            return;
        if (step->kind == PULSE)
            set_lines(lease, step->mask, job->saved_output);
    }
    if (step->kind == SAMPLE || step->kind == WAIT_LEVEL) {
        rec->sample_mask = step->mask;
        rec->sample_high = pin_levels() & step->mask;
    }
    bool done = true;
    if (step->kind == WAIT_LEVEL) {
        if (rec->sample_high != step->value) {
            job->level_match = false;
        } else if (!job->level_match) {
            job->level_match = true;
            job->stable_since = now;
        }
        done = job->level_match && now - job->stable_since >= us_ticks(step->arg);
    } else if (step->kind == WAIT_EDGE) {
        const gpio_critical_t lock = gpio_critical_enter();
        rec->edge_seq = match_edge(job, step, rec->start);
        gpio_critical_exit(lock);
        done = rec->edge_seq != 0U;
        if (done)
            job->last_match = rec->edge_seq;
    }
    if ((step->kind == WAIT_LEVEL || step->kind == WAIT_EDGE) && now >= job->step_due) {
        finish_job(instance, PROBER_STATUS_TIMEOUT, job->completed);
        return;
    }
    if (instance->expired || now >= job->deadline) {
        finish_job(instance, PROBER_STATUS_TIMEOUT, job->completed);
        return;
    }
    if (!done)
        return;
    rec->end = now;
    rec->status = PROBER_STATUS_OK;
    job->records = ++job->completed;
    job->waiting = false;
    if (job->completed == job->count)
        finish_job(instance, PROBER_STATUS_OK, UINT16_MAX);
}

void tunnel_gpio_poll(void)
{
    for (uint8_t id = 0; id < LINE_COUNT; ++id) {
        poll_instance(&instances[id]);
    }
}

static probex_status_t acquire(gpio_instance_t *instance, const tunnel_frame_t *req, tunnel_reply_t *reply,
                              uint64_t now)
{
    gpio_lease_t *lease = &instance->lease;
    const uint8_t *body = req->body;
    if (req->body_length != sizeof(lease->request)) {
        return PROBER_STATUS_LENGTH_MISMATCH;
    }
    const uint32_t id = probex_load_le32(body);
    const uint32_t ms = probex_load_le32(body + 4);
    const uint8_t mode = body[8], bias = body[9], initial = body[10];
    if (id == 0U || ms == 0U || ms > MAX_LEASE_MS || body[11] != 0U ||
        mode > 2U || bias > 2U || initial > 1U || (mode == 0U && initial != 0U)) {
        return PROBER_STATUS_INVALID_ARGUMENT;
    }

    if (id == lease->id) {
        if (memcmp(body, lease->request, sizeof(lease->request)) != 0) {
            return PROBER_STATUS_INVALID_ARGUMENT;
        }
    } else {
        if (id <= lease->last_id) {
            return PROBER_STATUS_INVALID_STATE;
        }
        if (lease->id != 0U || arm_paced_active() || tunnel_riscv_debug_paced_sample_active()) {
            return PROBER_STATUS_BUSY;
        }
        clock_add_to_group(clock_gpio, 0);
        configure(req->instance, mode, bias, initial);
        gpio_critical_t irq = gpio_critical_enter();
        const uint32_t bit = instance_bit(instance);
        lease->last_id = lease->id = id;
        lease->mask = bit;
        lease->outputs = mode != 0U ? bit : 0U;
        lease->high = initial != 0U ? bit : 0U;
        g_probex_gpio_leased |= bit;
        now = probex_pal_timer_ticks();
        lease->expires = now + us_ticks(1000U * ms);
        if (schedule_lease_expiry(false))
            irq.mie |= CSR_MIE_MTIE_MASK;
        else
            irq.mie &= ~CSR_MIE_MTIE_MASK;
        gpio_critical_exit(irq);
        memcpy(lease->request, body, sizeof(lease->request));
    }
    probex_store_le32(reply->body, lease->id);
    probex_store_le32(reply->body + 4, lease->mask);
    probex_store_le64(reply->body + 8, now);
    probex_store_le64(reply->body + 16, lease->expires);
    reply->body_length = 24;
    return PROBER_STATUS_OK;
}

static probex_status_t step_validate(const gpio_lease_t *lease, const gpio_step_t *s, uint16_t index, uint32_t rising, uint32_t falling,
                                     bool io, uint16_t tx_len, bool *selected, bool *uses_spi, uint32_t timeout,
                                     uint8_t spi_instance)
{
    const bool leased = s->mask != 0U && (s->mask & ~lease->mask) == 0U;
    const uint32_t inputs = lease->mask & ~lease->outputs;
    const bool valid_value = (s->value & ~s->mask) == 0U;
    switch (s->kind) {
    case SET:
    case PULSE:
        if (leased && (s->mask & ~lease->outputs) == 0U && valid_value && s->timeout == 0U &&
            (s->kind == SET ? s->arg == 0U : (s->arg >= MIN_PULSE_US && s->arg < timeout)))
            return PROBER_STATUS_OK;
        break;
    case SAMPLE:
        if (leased && s->value == 0U && s->arg == 0U && s->timeout == 0U)
            return PROBER_STATUS_OK;
        break;
    case DELAY:
    case DELAY_TICKS:
        if (s->kind == DELAY_TICKS && !io)
            break;
        if (s->mask == 0U && s->value == 0U && s->arg != 0U && s->timeout == 0U &&
            (s->kind == DELAY ? s->arg < timeout : s->arg < us_ticks(timeout)))
            return PROBER_STATUS_OK;
        break;
    case WAIT_LEVEL:
        if (leased && (s->mask & ~inputs) == 0U && valid_value &&
            s->timeout != 0U && s->timeout <= MAX_RUN_US && s->arg < s->timeout)
            return PROBER_STATUS_OK;
        break;
    case WAIT_EDGE:
        if (leased && (s->mask & (s->mask - 1U)) == 0U && s->value >= 1U && s->value <= 3U &&
            (!(s->value & 1U) || (s->mask & rising) != 0U) &&
            (!(s->value & 2U) || (s->mask & falling) != 0U) &&
            (s->arg <= index || s->arg == UINT32_MAX) && s->timeout != 0U && s->timeout <= MAX_RUN_US)
            return PROBER_STATUS_OK;
        break;
    case SPI_TX: {
        if (!io)
            break;
        const bool begin = (s->mask & 1U) != 0U, end = (s->mask & 2U) != 0U;
        if (s->mask > 3U || s->value > tx_len || s->arg > tx_len - s->value ||
            (s->arg == 0U && (s->value != 0U || !(begin ^ end))) ||
            begin == *selected || s->timeout > MAX_RUN_US)
            break;
        if (spi_instance >= probex_spi_count())
            return PROBER_STATUS_UNAVAILABLE;
        const uint32_t hz = probex_spi_clock_hz(spi_instance);
        if (hz == 0U || probex_spi_selected(spi_instance))
            return PROBER_STATUS_INVALID_STATE;
        /* Bound a cooperative step so it cannot hold the foreground at low SPI clocks. */
        const uint64_t wire_us = ((uint64_t)s->arg * 8000000U + hz - 1U) / hz;
        if (wire_us > 1000U || wire_us >= timeout || (s->timeout != 0U && wire_us >= s->timeout))
            return PROBER_STATUS_UNAVAILABLE;
        *selected = !end;
        *uses_spi = true;
        return PROBER_STATUS_OK;
    }
    default:
        return PROBER_STATUS_UNAVAILABLE;
    }
    return PROBER_STATUS_INVALID_ARGUMENT;
}

static probex_status_t run(gpio_instance_t *instance, const tunnel_frame_t *req, tunnel_reply_t *reply, uint64_t now)
{
    const gpio_lease_t *lease = &instance->lease;
    gpio_job_t *job = &instance->job;
    const uint8_t *body = req->body;
    const bool io = req->opcode == RUN_IO;
    if (req->body_length < RUN_HEADER)
        return PROBER_STATUS_LENGTH_MISMATCH;
    const uint32_t id = probex_load_le32(body + 4);
    if (id == 0U)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (id == job->id) {
        if (req->opcode != job->opcode || req->body_length != job->request_len ||
            memcmp(body, job->request, job->request_len) != 0)
            return PROBER_STATUS_INVALID_ARGUMENT;
    } else {
        if (id < job->id || lease->id == 0U || lease->id != probex_load_le32(body))
            return PROBER_STATUS_INVALID_STATE;
        if ((g_probex_gpio_running & instance_bit(instance)) || arm_paced_active() || tunnel_riscv_debug_any_stream_active())
            return PROBER_STATUS_BUSY;
        const uint32_t timeout = probex_load_le32(body + 8);
        const uint32_t rising = probex_load_le32(body + 12), falling = probex_load_le32(body + 16);
        const uint32_t debounce = probex_load_le32(body + 20);
        const uint16_t count = probex_load_le16(body + 24);
        const uint16_t flags = probex_load_le16(body + 26);
        const uint8_t spi_instance = (flags & SPI_INSTANCE_MASK) >> SPI_INSTANCE_SHIFT;
        const uint32_t data_offset = RUN_HEADER + STEP_SIZE * count;
        if (data_offset > req->body_length || (!io && data_offset != req->body_length))
            return PROBER_STATUS_LENGTH_MISMATCH;
        const uint16_t tx_len = req->body_length - data_offset;
        if (count == 0U || count > STEP_LIMIT || tx_len > SPI_DATA_LIMIT ||
            timeout == 0U || timeout > MAX_RUN_US || (!io && flags != 0U) || (flags & ~(SPI_INSTANCE_MASK | 1U)) != 0U ||
            ((rising | falling) & ~(lease->mask & ~lease->outputs)) != 0U ||
            ((rising | falling) == 0U && debounce != 0U) || debounce >= timeout)
            return PROBER_STATUS_INVALID_ARGUMENT;
        if ((flags & 1U) != 0U)
            return PROBER_STATUS_UNAVAILABLE;
        const uint64_t deadline = now + us_ticks(timeout);
        if (deadline > lease->expires)
            return PROBER_STATUS_BUSY;

        bool selected = false, uses_spi = false;
        for (uint16_t i = 0; i < count; ++i) {
            const uint8_t *encoded = body + RUN_HEADER + i * STEP_SIZE;
            if (encoded[1] != 0U || encoded[2] != 0U || encoded[3] != 0U)
                return PROBER_STATUS_INVALID_ARGUMENT;
            const gpio_step_t step = decode_step(encoded);
            const probex_status_t status = step_validate(lease, &step, i, rising, falling, io, tx_len,
                                                        &selected, &uses_spi, timeout, spi_instance);
            if (status != PROBER_STATUS_OK)
                return status;
        }
        if (selected || (!uses_spi && (tx_len != 0U || flags != 0U)))
            return PROBER_STATUS_INVALID_ARGUMENT;
        if (uses_spi) {
            /* All logical SPI instances share one transfer state machine. */
            for (uint8_t i = 0; i < LINE_COUNT; ++i) {
                const gpio_job_t *other = &instances[i].job;
                if ((g_probex_gpio_running & (1U << i)) != 0U && other->spi_open) {
                    return PROBER_STATUS_BUSY;
                }
            }
        }
        memset(job, 0, sizeof(*job));
        memcpy(job->request, body, req->body_length);
        job->request_len = req->body_length;
        job->opcode = req->opcode;
        job->id = id;
        job->lease_id = lease->id;
        job->count = count;
        job->failed = UINT16_MAX;
        job->deadline = deadline;
        job->rising = rising;
        job->falling = falling;
        job->debounce = us_ticks(debounce);
        job->spi_open = uses_spi;
        job->spi_instance = spi_instance;
        g_probex_gpio_running |= instance_bit(instance);
    }
    probex_store_le32(reply->body, id);
    reply->body_length = 4;
    return PROBER_STATUS_OK;
}

static probex_status_t result(const gpio_job_t *job, const probex_session_t *session, const uint8_t *body, tunnel_reply_t *reply)
{
    const uint8_t kind = body[4];
    const uint16_t cursor = probex_load_le16(body + 6), max = probex_load_le16(body + 8);
    if (kind > 2U || (kind == 2U && job->opcode != RUN_IO) || body[5] != 0U || probex_load_le16(body + 10) != 0U)
        return PROBER_STATUS_INVALID_ARGUMENT;
    gpio_critical_t irq = gpio_critical_enter();
    const uint16_t size = kind == 1U ? 16U : 32U;
    const uint16_t total = kind == 1U ? job->edges : job->records;
    if (cursor > total) {
        gpio_critical_exit(irq);
        return PROBER_STATUS_INVALID_ARGUMENT;
    }
    const uint16_t limit = (tunnel_response_limit(session) - RESULT_HEADER) / size;
    uint16_t count = total - cursor;
    if (count > max)
        count = max;
    if (count > limit)
        count = limit;

    uint8_t *p = reply->body;
    memset(p, 0, RESULT_HEADER);
    probex_store_le32(p, job->id);
    p[4] = job->state;
    p[5] = job->status;
    p[7] = job->flags;
    probex_store_le16(p + 8, job->failed);
    probex_store_le16(p + 10, job->completed);
    probex_store_le32(p + 12, job->lease_id);
    probex_store_le64(p + 16, job->start);
    probex_store_le64(p + 24, job->end);
    probex_store_le64(p + 32, job->armed);
    probex_store_le32(p + 40, (job->flags & 1U) ? job->rising | job->falling : 0U);
    probex_store_le32(p + 44, job->baseline);
    probex_store_le16(p + 48, job->records);
    probex_store_le16(p + 50, job->edges);
    probex_store_le16(p + 52, cursor + count);
    probex_store_le16(p + 54, count);
    /* Existing records are immutable. The IRQ can append records after this snapshot. */
    gpio_critical_exit(irq);
    p += RESULT_HEADER;
    for (uint16_t i = cursor; i < cursor + count; ++i, p += size) {
        memset(p, 0, size);
        if (kind == 1U) {
            probex_store_le32(p, i + 1U);
            p[4] = job->edge[i].line;
            p[5] = job->edge[i].level;
            probex_store_le64(p + 8, job->edge[i].tick);
        } else {
            const gpio_record_t *r = &job->record[i];
            probex_store_le16(p, i);
            if (kind == 0U) {
                p[2] = r->status;
                probex_store_le64(p + 4, r->start);
                probex_store_le64(p + 12, r->end);
                probex_store_le32(p + 20, r->sample_mask);
                probex_store_le32(p + 24, r->sample_high);
                probex_store_le32(p + 28, r->edge_seq);
            } else {
                p[3] = 6U | ((job->request[RUN_HEADER + i * STEP_SIZE] == SPI_TX && r->status != PROBER_STATUS_OK) ? 32U : 0U);
                probex_store_le32(p + 4, r->sent);
                probex_store_le64(p + 16, r->start);
                probex_store_le64(p + 24, r->end);
            }
        }
    }
    reply->body_length = RESULT_HEADER + count * size;
    return PROBER_STATUS_OK;
}

static probex_status_t gpio_command(gpio_instance_t *instance, const probex_session_t *session, const tunnel_frame_t *req, tunnel_reply_t *reply)
{
    gpio_lease_t *lease = &instance->lease;
    gpio_job_t *job = &instance->job;
    const uint8_t *b = req->body;
    uint8_t *p = reply->body;
    if (timer_hz == 0U)
        timer_hz = probex_pal_timer_hz();
    const uint64_t now = probex_pal_timer_ticks();
    if (instance->expired) {
        if ((g_probex_gpio_running & instance_bit(instance)))
            finish_job(instance, PROBER_STATUS_TIMEOUT, job->waiting ? job->completed : UINT16_MAX);
        else
            restore_lines(instance);
    }
    switch (req->opcode) {
    case GET_CAPS:
        if (req->body_length != 0U)
            break;
        probex_store_le32(p, instance_bit(instance));
        probex_store_le16(p + 4, STEP_LIMIT);
        probex_store_le16(p + 6, EDGE_LIMIT);
        probex_store_le32(p + 8, MAX_RUN_US);
        probex_store_le32(p + 12, MAX_LEASE_MS);
        probex_store_le32(p + 16, MIN_PULSE_US);
        probex_store_le32(p + 20, 0);
        probex_store_le32(p + 24, LINE_MASK);
        reply->body_length = 28;
        return PROBER_STATUS_OK;
    case GET_PIN: {
        if (req->body_length != 0U) {
            break;
        }
        const uint8_t id = req->instance;
        const uint8_t name = strlen(lines[id].name);
        const uint8_t connector = strlen(lines[id].connector);
        memset(p, 0, 16);
        p[0] = id;
        p[1] = 0x7f;
        p[6] = 1;
        probex_store_le16(p + 8, 3300);
        p[14] = name;
        p[15] = connector;
        memcpy(p + 16, lines[id].name, name);
        memcpy(p + 16 + name, lines[id].connector, connector);
        reply->body_length = 16U + name + connector;
        return PROBER_STATUS_OK;
    }
    case ACQUIRE:
        return acquire(instance, req, reply, now);
    case RELEASE: {
        if (req->body_length != 4U)
            break;
        const uint32_t id = probex_load_le32(b);
        if (id == 0U || (id != lease->id && id != lease->released_id))
            return PROBER_STATUS_INVALID_STATE;
        if (id == lease->id) {
            if ((g_probex_gpio_running & instance_bit(instance)))
                return PROBER_STATUS_BUSY;
            restore_lines(instance);
        }
        memset(p, 0, 8);
        reply->body_length = 8;
        return PROBER_STATUS_OK;
    }
    case RENEW: {
        if (req->body_length != 12U)
            break;
        if (lease->id == 0U || probex_load_le32(b) != lease->id)
            return PROBER_STATUS_INVALID_STATE;
        const uint64_t expiry = probex_load_le64(b + 4);
        if (expiry > now + us_ticks(1000U * MAX_LEASE_MS))
            return PROBER_STATUS_INVALID_ARGUMENT;
        gpio_critical_t irq = gpio_critical_enter();
        if (instance->expired || probex_pal_timer_ticks() >= lease->expires) {
            gpio_critical_exit(irq);
            return PROBER_STATUS_INVALID_STATE;
        }
        if (expiry > lease->expires) {
            lease->expires = expiry;
            if (schedule_lease_expiry(false))
                irq.mie |= CSR_MIE_MTIE_MASK;
            else
                irq.mie &= ~CSR_MIE_MTIE_MASK;
        }
        gpio_critical_exit(irq);
        probex_store_le64(p, now);
        probex_store_le64(p + 8, lease->expires);
        reply->body_length = 16;
        return PROBER_STATUS_OK;
    }
    case READ: {
        if (req->body_length != 8U)
            break;
        if (lease->id == 0U || probex_load_le32(b) != lease->id)
            return PROBER_STATUS_INVALID_STATE;
        const uint32_t mask = probex_load_le32(b + 4);
        if (mask == 0U || (mask & ~lease->mask) != 0U)
            return PROBER_STATUS_INVALID_ARGUMENT;
        const uint64_t tick = probex_pal_timer_ticks();
        const uint32_t sampled = pin_levels() & mask;
        probex_store_le64(p, tick);
        probex_store_le32(p + 8, lease->outputs & mask);
        probex_store_le32(p + 12, lease->high & mask);
        probex_store_le32(p + 16, mask);
        probex_store_le32(p + 20, sampled);
        reply->body_length = 24;
        return PROBER_STATUS_OK;
    }
    case GET_IO_CAPS:
        if (req->body_length != 0U)
            break;
        probex_store_le32(p, (1U << SPI_TX) - 1U);
        probex_store_le16(p + 4, SPI_DATA_LIMIT);
        probex_store_le16(p + 6, 0);
        reply->body_length = 8;
        return PROBER_STATUS_OK;
    case RUN:
    case RUN_IO:
        return run(instance, req, reply, now);
    case GET_RESULT:
    case CANCEL:
        if (req->body_length != (req->opcode == CANCEL ? 4U : 12U))
            break;
        if (job->id == 0U || probex_load_le32(b) != job->id)
            return PROBER_STATUS_UNAVAILABLE;
        if (req->opcode == GET_RESULT)
            return result(job, session, b, reply);
        if ((g_probex_gpio_running & instance_bit(instance)))
            job->cancelled = true;
        return PROBER_STATUS_OK;
    default:
        return PROBER_STATUS_UNSUPPORTED_OPCODE;
    }
    return PROBER_STATUS_LENGTH_MISMATCH;
}

probex_status_t tunnel_gpio_handle(probex_session_t *session, const tunnel_frame_t *req, tunnel_reply_t *reply)
{
    reply->opcode = req->opcode;
    reply->body_length = 0;
    reply->status = req->instance < LINE_COUNT ? gpio_command(&instances[req->instance], session, req, reply)
                                              : PROBER_STATUS_UNAVAILABLE;
    return reply->status;
}
