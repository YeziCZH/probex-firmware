/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "cdc_uart_bridge.h"

#include <string.h>

#include "probex_dma_memory.h"
#include "probex_memory.h"
#include "probex_pal.h"
#include "probex_sched.h"

#include "board.h"
#include "hpm_board_hw.h"
#include PROBEX_CDC_UART_PINS
#include "hpm_clock_drv.h"
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
#include "hpm_gptmr_drv.h"
#include "probex_irq_slice.h"
#endif
#include "hpm_dmav2_drv.h"
#include "hpm_dmamux_drv.h"
#include "hpm_interrupt.h"
#include "probex_isr_context.h"
#include "hpm_uart_drv.h"
#include "probex_usb.h"
#include "probex_stream.h"

static const probex_board_uart_t *s_target_uart;

#define TARGET_UART                   (s_target_uart->base)
#define TARGET_UART_CLOCK             (s_target_uart->clock_name)
#define TARGET_UART_IRQ               (s_target_uart->uart_irq)
#define TARGET_UART_RX_DMA_REQUEST    (s_target_uart->rx_dma_request)
#define TARGET_UART_TX_DMA_REQUEST    (s_target_uart->tx_dma_request)
#define TARGET_UART_DMA               (s_target_uart->dma)
#define TARGET_UART_DMA_IRQ           (s_target_uart->dma_irq)
#define TARGET_UART_DMAMUX            (s_target_uart->dmamux)
#define TARGET_UART_DMA_IRQ_PRIORITY  (s_target_uart->dma_irq_priority)
#define TARGET_UART_RX_DMA_CHANNEL    (s_target_uart->rx_dma_channel)
#define TARGET_UART_TX_DMA_CHANNEL    (s_target_uart->tx_dma_channel)
#define TARGET_UART_RX_DMAMUX_CHANNEL (s_target_uart->rx_dmamux_channel)
#define TARGET_UART_TX_DMAMUX_CHANNEL (s_target_uart->tx_dmamux_channel)

#ifndef PROBER_BOARD_CDC_RX_DMA_SEGMENTS
#define PROBER_BOARD_CDC_RX_DMA_SEGMENTS 2U
#endif
#define CDC_UART_RX_DMA_SEGMENT_SIZE 2048U
#define CDC_UART_RX_DMA_BUFFER_SIZE  (PROBER_BOARD_CDC_RX_DMA_SEGMENTS * CDC_UART_RX_DMA_SEGMENT_SIZE)
#define CDC_UART_TX_PACKET_BYTES     PROBER_USB_BULK_PACKET_SIZE_HS
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
#define CDC_UART_TX_PACKETS          16U
#else
#define CDC_UART_TX_PACKETS          8U
#endif
#define CDC_UART_USB_BATCH_SIZE      PROBER_USB_CDC_IN_BATCH_BYTES
#define CDC_UART_RX_FLUSH_CYCLES     (PROBER_BOARD_CPU_CLOCK_HZ / 1000U)
#define CDC_UART_RX_IDLE_BITS        20U
#define CDC_UART_RX_IDLE_PRIORITY    1U
#define CDC_UART_ONLY_DMA_LOCK       (UINT32_C(1) << 30U)
#define CDC_UART_DMA_POLLED          (UINT32_C(1) << 29U)

#if ((CDC_UART_RX_DMA_BUFFER_SIZE & (CDC_UART_RX_DMA_BUFFER_SIZE - 1U)) != 0U)
#error "CDC UART RX DMA buffer size must be a power of two"
#endif
_Static_assert((CDC_UART_TX_PACKETS & (CDC_UART_TX_PACKETS - 1U)) == 0U,
               "CDC UART TX packet count must be a power of two");
_Static_assert(CDC_UART_TX_PACKET_BYTES % 4U == 0U, "CDC UART TX packets require word alignment");
#if (CDC_UART_RX_DMA_SEGMENT_SIZE < CDC_UART_USB_BATCH_SIZE)
#error "Each CDC UART RX DMA segment must hold at least one USB batch"
#endif

/* The RX DMA ring stays armed across both idle and segment-completion events. */
PROBER_AHB_DMA __attribute__((aligned(4)))
static uint8_t s_uart_rx_dma_buffer[CDC_UART_RX_DMA_BUFFER_SIZE];

/* Each USB OUT packet starts on a word boundary. DMA uses the published
 * length, so a short packet neither shifts the next copy nor sends padding. */
PROBER_AHB_DMA USB_MEM_ALIGNX
static uint8_t s_uart_tx_ring[CDC_UART_TX_PACKETS][CDC_UART_TX_PACKET_BYTES];
static uint16_t s_uart_tx_packet_lengths[CDC_UART_TX_PACKETS];
PROBER_AHB_DMA __attribute__((aligned(DMA_LINKED_DESCRIPTOR_ALIGN)))
static dma_linked_descriptor_t s_uart_tx_dma_pong;


static volatile uint32_t s_uart_rx_dma_completed_bytes;
static volatile uint32_t s_uart_rx_dma_length;
static uint32_t s_uart_rx_dma_ctrl;
static uint32_t s_uart_rx_last_refresh;
static volatile uint16_t s_uart_rx_loan_length;
static volatile bool s_uart_rx_discard_pending;
static volatile uint32_t s_uart_rx_dma_events;
static volatile uint32_t s_uart_rx_idle_events;
static volatile bool s_uart_rx_dma_fault;
static uint32_t s_uart_dma_irq_priority;
static bool s_uart_dma_polled;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static void (*s_dma_observer)(unsigned events, bool fault);
static uint32_t s_dma_observer_mask;
static volatile bool s_uart_rx_dma_ready;
static volatile bool s_cdc_service_active;
static bool s_uart_rx_flush_pending;
static volatile bool s_cdc_service_port_ready;
static int32_t s_usb_prime_runway;
volatile uint32_t probex_hpm_sample_deadline;
#endif
static volatile bool s_uart_tx_dma_done;
static volatile bool s_uart_tx_dma_fault;

/* USB publishes the head after copying. TX completion advances the tail
 * under uart_lock(), from the foreground or the HSLink DMA IRQ. */
static volatile uint32_t s_uart_tx_head;
static volatile uint32_t s_uart_tx_tail;
static uint32_t s_uart_tx_dma_length;
static volatile uint32_t s_uart_tx_enqueued_bytes;
static volatile uint32_t s_uart_tx_retired_bytes;
static uint32_t s_uart_tx_budget;
static uint8_t s_uart_tx_dma_packets;
static volatile bool s_uart_tx_dma_active;
static bool s_uart_tx_dma_ready;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static volatile bool s_uart_tx_foreground_resume;
#endif
#ifdef PROBEX_SCHED_AUDIT
static uint32_t s_uart_tx_chain_count;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static uint32_t s_uart_tx_usb_direct_bytes;
#endif
#endif


static uint32_t s_uart_rx_seen_idle_events;
static uint32_t s_uart_rx_seen_dma_events;
static uint32_t s_uart_rx_produced;
static volatile uint32_t s_uart_rx_consumed_bytes;
static struct cdc_line_coding s_active_line_coding;
static struct cdc_line_coding s_reported_line_coding;
static struct cdc_line_coding s_requested_line_coding;
static volatile uint32_t s_line_coding_request_sequence;
static uint32_t s_line_coding_applied_sequence;
#ifdef PROBEX_CDC_SHARED_TDI_TDO
static volatile bool s_dtr;
#endif
static volatile bool s_rts;
static volatile bool s_session_reset_requested;
static cdc_uart_bridge_stats_t s_stats;

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static inline uint32_t uart_lock(void)
{
    const uint32_t usb = probex_pal_usb_irq_deferred() ? CDC_UART_ONLY_DMA_LOCK : probex_pal_usb_irq_lock();
    if (s_uart_dma_polled)
        return usb | CDC_UART_DMA_POLLED;
    const uint32_t dma = probex_hpm_mask_irq(TARGET_UART_DMA_IRQ);
    return usb | (dma << 16U);
}

static inline void uart_unlock(uint32_t irq)
{
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if ((irq & CDC_UART_DMA_POLLED) == 0U)
        intc_set_irq_priority(TARGET_UART_DMA_IRQ, (irq & ~CDC_UART_ONLY_DMA_LOCK) >> 16U);
    if ((irq & CDC_UART_ONLY_DMA_LOCK) == 0U)
        probex_pal_usb_irq_unlock(irq & 0xFFFFU);
}

static uint32_t dma_address(const void *ptr)
{
    return core_local_mem_to_sys_address(BOARD_RUNNING_CORE, (uint32_t)ptr);
}

static bool line_coding_is_valid(const struct cdc_line_coding *line_coding)
{
    if ((line_coding == NULL) || (line_coding->dwDTERate == 0U) || (line_coding->bDataBits < 5U) || (line_coding->bDataBits > 8U) ||
        (line_coding->bParityType > 4U) || (line_coding->bCharFormat > 2U)) {
        return false;
    }

    /* The UART interprets the extended stop bit as 1.5 only for 5-bit words. */
    if (((line_coding->bCharFormat == 1U) && (line_coding->bDataBits != 5U)) || ((line_coding->bCharFormat == 2U) && (line_coding->bDataBits == 5U))) {
        return false;
    }
    return true;
}

static bool line_coding_equal(const struct cdc_line_coding *a, const struct cdc_line_coding *b)
{
    return a->dwDTERate == b->dwDTERate && a->bDataBits == b->bDataBits &&
           a->bParityType == b->bParityType && a->bCharFormat == b->bCharFormat;
}

static uint32_t uart_tx_budget(const struct cdc_line_coding *coding)
{
    static const uint8_t stop_half_bits[] = {2U, 3U, 4U};
    const unsigned frame_half_bits = 2U * (1U + coding->bDataBits + (coding->bParityType != 0U)) +
        stop_half_bits[coding->bCharFormat];
    return coding->dwDTERate / 50U / frame_half_bits;
}

static inline bool uart_tx_has_space(uint32_t head, size_t length)
{
    const uint32_t queued = s_uart_tx_enqueued_bytes - s_uart_tx_retired_bytes;
    /* A single USB packet is indivisible. At low baud, allow one oversized
     * packet into an empty queue, but never build a backlog behind it. */
    return head - s_uart_tx_tail < CDC_UART_TX_PACKETS &&
           (queued == 0U || (queued < s_uart_tx_budget && length <= s_uart_tx_budget - queued));
}

static hpm_stat_t uart_configure(const struct cdc_line_coding *line_coding)
{
    uart_config_t config = { 0 };

    uart_default_config(TARGET_UART, &config);
    if (s_target_uart->set_baud_clock != NULL) {
        hpm_stat_t status = s_target_uart->set_baud_clock(line_coding->dwDTERate);
        if (status != status_success) {
            return status;
        }
    }
    config.src_freq_in_hz = clock_get_frequency(TARGET_UART_CLOCK);
    config.baudrate = line_coding->dwDTERate;
    config.word_length = (uint8_t)(line_coding->bDataBits - 5U);
    config.parity = line_coding->bParityType;
    config.num_of_stop_bits = line_coding->bCharFormat;
    config.fifo_enable = true;
    config.dma_enable = true;
    config.tx_fifo_level = uart_tx_fifo_trg_not_full;
    config.rx_fifo_level = uart_rx_fifo_trg_not_empty;
    config.rxidle_config.detect_enable = true;
    config.rxidle_config.detect_irq_enable = true;
    config.rxidle_config.idle_cond = uart_rxline_idle_cond_state_machine_idle;
    config.rxidle_config.threshold = CDC_UART_RX_IDLE_BITS;
    return uart_init(TARGET_UART, &config);
}

/* A finite DMA span may write only into currently unowned ring space.
 * USB releases bytes at the tail, so an armed span cannot hit a USB loan. */
static PROBER_DEBUG_RAMFUNC void uart_rx_dma_rearm(void)
{
    if (s_uart_rx_dma_length != 0U || s_uart_rx_dma_fault)
        return;
    const uint32_t produced = s_uart_rx_dma_completed_bytes;
    const uint32_t free_bytes = CDC_UART_RX_DMA_BUFFER_SIZE - (produced - s_uart_rx_consumed_bytes);
    if (free_bytes == 0U)
        return;

    const uint32_t offset = produced & (CDC_UART_RX_DMA_BUFFER_SIZE - 1U);
    const uint32_t to_wrap = CDC_UART_RX_DMA_BUFFER_SIZE - offset;
    const uint32_t length = free_bytes < to_wrap ? free_bytes : to_wrap;
    DMAV2_Type *const dma = TARGET_UART_DMA;
    const uint32_t channel = TARGET_UART_RX_DMA_CHANNEL;
    dma->CHCTRL[channel].DSTADDR = dma_address(s_uart_rx_dma_buffer + offset);
    dma->CHCTRL[channel].TRANSIZE = length;
    s_uart_rx_dma_length = length;
    dma->CHCTRL[channel].CTRL = s_uart_rx_dma_ctrl | DMAV2_CHCTRL_CTRL_ENABLE_MASK;
}

static hpm_stat_t uart_rx_dma_start(void)
{
    dma_channel_config_t config = {0};
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_dma_ready = false;
    s_uart_rx_flush_pending = false;
#endif
    dma_default_channel_config(TARGET_UART_DMA, &config);
    config.priority = DMA_CHANNEL_PRIORITY_HIGH;
    config.src_addr = (uint32_t)&TARGET_UART->RBR;
    config.src_width = DMA_TRANSFER_WIDTH_BYTE;
    config.src_addr_ctrl = DMA_ADDRESS_CONTROL_FIXED;
    config.src_mode = DMA_HANDSHAKE_MODE_HANDSHAKE;
    config.dst_width = DMA_TRANSFER_WIDTH_BYTE;
    config.dst_addr_ctrl = DMA_ADDRESS_CONTROL_INCREMENT;
    config.dst_mode = DMA_HANDSHAKE_MODE_NORMAL;
    config.dst_addr = dma_address(s_uart_rx_dma_buffer);
    config.size_in_byte = CDC_UART_RX_DMA_BUFFER_SIZE;
    config.interrupt_mask = DMA_INTERRUPT_MASK_NONE;

    s_uart_rx_dma_completed_bytes = 0U;
    s_uart_rx_dma_length = 0U;
    s_uart_rx_dma_events = 0U;
    s_uart_rx_seen_dma_events = 0U;
    s_uart_rx_seen_idle_events = s_uart_rx_idle_events;
    s_uart_rx_produced = 0U;
    s_uart_rx_consumed_bytes = 0U;
    s_uart_rx_discard_pending = false;
    s_uart_rx_last_refresh = probex_pal_cycles32_now();
    const hpm_stat_t status = dma_setup_channel(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL, &config, false);
    s_uart_rx_dma_fault = status != status_success;
    if (status == status_success) {
        s_uart_rx_dma_ctrl = TARGET_UART_DMA->CHCTRL[TARGET_UART_RX_DMA_CHANNEL].CTRL;
        uart_rx_dma_rearm();
    }
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_dma_ready = status == status_success;
#endif
    return status;
}

typedef struct {
    uint32_t length;
    uint8_t packets;
} uart_tx_segment_t;

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static uart_tx_segment_t uart_tx_segment(uint32_t packet, uint32_t available)
{
    uart_tx_segment_t segment = {s_uart_tx_packet_lengths[packet], 1U};
    /* Consecutive slots can share a transfer if the first slot has no padding. */
    if (segment.length == CDC_UART_TX_PACKET_BYTES && available >= 2U && packet + 1U < CDC_UART_TX_PACKETS) {
        segment.length += s_uart_tx_packet_lengths[packet + 1U];
        segment.packets = 2U;
    }
    return segment;
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static hpm_stat_t uart_tx_dma_submit(uint32_t packet, uint32_t length, uint32_t next, uint32_t next_length)
{
    if (!s_uart_tx_dma_ready)
        return status_fail;

    uint32_t linked = 0U;
    uint32_t ctrl = s_uart_tx_dma_pong.ctrl;
    if (next_length != 0U) {
        /* Only edit the pong descriptor while the channel is idle. The
         * finite link stops on the second transfer rather than replaying data. */
        s_uart_tx_dma_pong.src_addr = dma_address(s_uart_tx_ring[next]);
        s_uart_tx_dma_pong.trans_size = next_length;
        linked = dma_address(&s_uart_tx_dma_pong);
        ctrl |= DMA_INTERRUPT_MASK_TERMINAL_COUNT;
        __asm__ volatile("fence iorw, iorw" ::: "memory");
    }
    /* Both segments share the SDK-validated byte width, UART request and
     * destination. Only their source, length and link vary between batches. */
    DMAV2_Type *const dma = TARGET_UART_DMA;
    const uint32_t channel = TARGET_UART_TX_DMA_CHANNEL;
    dma->CHCTRL[channel].SRCADDR = dma_address(s_uart_tx_ring[packet]);
    dma->CHCTRL[channel].DSTADDR = s_uart_tx_dma_pong.dst_addr;
    dma->CHCTRL[channel].TRANSIZE = length;
    dma->CHCTRL[channel].LLPOINTER = DMAV2_CHCTRL_LLPOINTER_LLPOINTERL_SET(
        linked >> DMAV2_CHCTRL_LLPOINTER_LLPOINTERL_SHIFT);
    dma->CHCTRL[channel].CHANREQCTRL = s_uart_tx_dma_pong.req_ctrl;
#if defined(HPM_IP_FEATURE_DMAV2_BYTE_ORDER_SWAP) && (HPM_IP_FEATURE_DMAV2_BYTE_ORDER_SWAP == 1)
    dma->CHCTRL[channel].SWAPTABLE = s_uart_tx_dma_pong.swap_table;
#endif
    dma_clear_transfer_status(dma, channel);
    dma->CHCTRL[channel].CTRL = ctrl;
#ifdef PROBEX_SCHED_AUDIT
    if (next_length != 0U) {
        ++s_uart_tx_chain_count;
    }
#endif
    return status_success;
}

#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_CDC_HOTPATH_ILM)
PROBER_DEBUG_RAMFUNC
#endif
static bool uart_rx_produced_bytes(uint32_t *produced)
{
    const uint32_t completed = s_uart_rx_dma_completed_bytes;
    const uint32_t length = s_uart_rx_dma_length;
    const uint32_t remaining = length != 0U
        ? dma_get_remaining_transfer_size(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL) : 0U;
    if (remaining > length ||
        (TARGET_UART_DMA->INTTCSTS & (1UL << TARGET_UART_RX_DMA_CHANNEL)) != 0U ||
        completed != s_uart_rx_dma_completed_bytes || length != s_uart_rx_dma_length)
        return false;
    *produced = completed + length - remaining;
    return true;
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
enum {
    cdc_service_channel = 1U,
    cdc_service_irq = GPTMR_CH_RLD_IRQ_MASK(cdc_service_channel),
    cdc_service_hz = 100000U,
    cdc_service_priority = 2U,
    cdc_service_runway = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 12U,
    usb_prime_runway = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 13U,
    usb_prime_short_runway = (PROBER_BOARD_CPU_CLOCK_HZ / 1000000U) * 10U,
};

static bool cdc_uart_rx_slice(void *state);

static PROBER_DEBUG_RAMFUNC bool cdc_service_has_work(void)
{
    const uint32_t available = s_uart_rx_produced - s_uart_rx_consumed_bytes;
    return s_cdc_service_port_ready &&
           (s_uart_rx_dma_events != s_uart_rx_seen_dma_events ||
            s_uart_rx_idle_events != s_uart_rx_seen_idle_events ||
            probex_pal_cycles32_now() - s_uart_rx_last_refresh >= CDC_UART_RX_FLUSH_CYCLES ||
            (s_uart_rx_loan_length == 0U &&
             (available >= CDC_UART_USB_BATCH_SIZE || (available != 0U && s_uart_rx_flush_pending))));
}

static PROBER_DEBUG_RAMFUNC __attribute__((noinline)) void cdc_service_wake(void)
{
    if (s_cdc_service_active && (HPM_GPTMR1->IRQEN & cdc_service_irq) == 0U)
        gptmr_enable_irq(HPM_GPTMR1, cdc_service_irq);
}

static PROBER_DEBUG_RAMFUNC __attribute__((noinline)) void cdc_service_dispatch(void)
{
    static const probex_slice_task_t tasks[] = {
        { cdc_uart_rx_slice, NULL },
    };
    static size_t next;
    if (!cdc_service_has_work()) {
        gptmr_disable_irq(HPM_GPTMR1, cdc_service_irq);
        /* A higher-priority UART DMA IRQ can report progress while this
         * release is being disabled. Recheck after masking the release. */
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        if (cdc_service_has_work())
            cdc_service_wake();
        return;
    }
    probex_slice_dispatch(tasks, sizeof(tasks) / sizeof(tasks[0]), &next);
}

PROBER_DEBUG_RAMFUNC bool probex_pal_usb_prime_ready(void)
{
    return !s_cdc_service_active ||
           (int32_t)(probex_hpm_sample_deadline - probex_pal_cycles32_now()) > s_usb_prime_runway;
}

PROBEX_DECLARE_ISR_M(IRQn_GPTMR1, cdc_service_isr)
void cdc_service_isr(void)
{
    const uint32_t enabled = HPM_GPTMR1->IRQEN;
    if ((enabled & cdc_service_irq) != 0U && gptmr_check_status(HPM_GPTMR1, cdc_service_irq)) {
        gptmr_clear_status(HPM_GPTMR1, cdc_service_irq);
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        /* The 10 us release can slip across a scan's IRQ-off section.
         * Admit a slice only if the foreground has time before its next scan. */
        if ((int32_t)(probex_hpm_sample_deadline - probex_pal_cycles32_now()) > cdc_service_runway)
            cdc_service_dispatch();
    }
}

bool probex_hpm_cdc_service_start(uint32_t period_us)
{
    clock_add_to_group(clock_gptmr1, 0U);
    const uint32_t clock = clock_get_frequency(clock_gptmr1);
    if (clock < cdc_service_hz || clock % cdc_service_hz != 0U)
        return false;
    gptmr_channel_config_t config;
    gptmr_channel_get_default_config(HPM_GPTMR1, &config);
    config.reload = clock / cdc_service_hz;
    if (gptmr_channel_config(HPM_GPTMR1, cdc_service_channel, &config, false) != status_success)
        return false;
    gptmr_clear_status(HPM_GPTMR1, cdc_service_irq);
    gptmr_channel_reset_count(HPM_GPTMR1, cdc_service_channel);
    s_cdc_service_port_ready = probex_board_cdc_tx_ready(cdc_uart_bridge_is_open());
    /* After a short FGPIO scan, a 13 us reserve can exclude both CDC and
     * Vendor IN for many consecutive samples. Their measured primes fit
     * in 10 us. Keep the larger reserve at the already-qualified periods. */
    s_usb_prime_runway = period_us <= 21U ? usb_prime_short_runway : usb_prime_runway;
    s_cdc_service_active = true;
    intc_m_enable_irq_with_priority(IRQn_GPTMR1, cdc_service_priority);
    gptmr_enable_irq(HPM_GPTMR1, cdc_service_irq);
    gptmr_start_counter(HPM_GPTMR1, cdc_service_channel);
    return true;
}

void probex_hpm_cdc_service_stop(void)
{
    s_cdc_service_active = false;
    gptmr_stop_counter(HPM_GPTMR1, cdc_service_channel);
    gptmr_disable_irq(HPM_GPTMR1, cdc_service_irq);
    gptmr_clear_status(HPM_GPTMR1, cdc_service_irq);
    intc_m_disable_irq(IRQn_GPTMR1);
}
#endif

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static bool uart_tx_dma_complete_locked(void)
{
    if (!s_uart_tx_dma_done && !s_uart_tx_dma_fault) {
        return false;
    }

    const bool done = s_uart_tx_dma_done;
    const bool fault = s_uart_tx_dma_fault;
    s_uart_tx_dma_done = false;
    s_uart_tx_dma_fault = false;

    const bool released = (done || fault) && s_uart_tx_dma_active;
    if (released) {
        if (fault) {
            /* A partial batch may already be on the wire. Quiesce the DMA
             * before giving its slots back, and never replay that prefix. */
            dma_disable_channel(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
            dma_abort_channel(TARGET_UART_DMA, 1UL << TARGET_UART_TX_DMA_CHANNEL);
            dma_clear_transfer_status(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
        } else {
            s_stats.usb_to_uart_bytes += s_uart_tx_dma_length;
        }
        s_uart_tx_retired_bytes += s_uart_tx_dma_length;
        s_uart_tx_tail += s_uart_tx_dma_packets;
    }
    if (done || fault) {
        s_uart_tx_dma_length = 0U;
        s_uart_tx_dma_active = false;
    }
    if (fault)
        ++s_stats.dma_tx_errors;
    return released;
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
PROBER_DEBUG_RAMFUNC
#endif
static bool uart_tx_dma_complete(void)
{
    if (!s_uart_tx_dma_done && !s_uart_tx_dma_fault) {
        return false;
    }
    const uint32_t irq = uart_lock();
    const bool released = uart_tx_dma_complete_locked();
    uart_unlock(irq);
    return released;
}

#if defined(PROBEX_OB_FGPIO_PACED) || defined(PROBEX_HSLINK_CDC_SERVICE_IRQ)
PROBER_DEBUG_RAMFUNC __attribute__((noinline))
#endif
static void uart_tx_dma_start_locked(void)
{
    uint32_t available;
    if (s_uart_tx_dma_active || s_session_reset_requested || !probex_usb_is_configured() ||
        s_line_coding_applied_sequence != s_line_coding_request_sequence) {
        return;
    }

    available = s_uart_tx_head - s_uart_tx_tail;
    if (available == 0U) {
        return;
    }

    const uint32_t packet = s_uart_tx_tail & (CDC_UART_TX_PACKETS - 1U);
    const uart_tx_segment_t ping = uart_tx_segment(packet, available);
    const uint32_t next = (packet + ping.packets) & (CDC_UART_TX_PACKETS - 1U);
    const uart_tx_segment_t pong = available > ping.packets
        ? uart_tx_segment(next, available - ping.packets) : (uart_tx_segment_t){0};

    s_uart_tx_dma_packets = ping.packets + pong.packets;
    s_uart_tx_dma_length = ping.length + pong.length;
    s_uart_tx_dma_done = false;
    s_uart_tx_dma_fault = false;
    s_uart_tx_dma_active = true;
    if (uart_tx_dma_submit(packet, ping.length, next, pong.length) != status_success) {
        s_uart_tx_dma_active = false;
        s_uart_tx_dma_length = 0U;
        ++s_stats.dma_tx_errors;
    }
}

#if defined(PROBEX_OB_FGPIO_PACED) || defined(PROBEX_HSLINK_CDC_SERVICE_IRQ)
PROBER_DEBUG_RAMFUNC
#endif
static void uart_tx_dma_start(void)
{
    if (s_uart_tx_dma_active || s_uart_tx_head == s_uart_tx_tail) {
        return;
    }
    const uint32_t irq = uart_lock();
    uart_tx_dma_start_locked();
    uart_unlock(irq);
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static inline bool uart_tx_irq_service_allowed(void)
{
    /* Short sampling sessions own USB endpoint service in the foreground. */
    return !probex_hpm_sampling_irq_active() && !probex_pal_usb_irq_deferred() &&
           probex_board_cdc_tx_ready(cdc_uart_bridge_is_open());
}
#endif

__attribute__((noinline))
static void uart_discard_rx(void)
{
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_flush_pending = false;
#endif
    /* The session reset holds the UART DMA interrupt lock. */
    uint32_t produced;
    if (s_uart_rx_loan_length == 0U && uart_rx_produced_bytes(&produced)) {
        s_uart_rx_produced = produced;
        s_uart_rx_consumed_bytes = produced;
        s_uart_rx_discard_pending = false;
    }
}

__attribute__((noinline))
static bool uart_session_reset(void)
{
    if (!s_session_reset_requested) {
        return false;
    }

    const uint32_t irq = uart_lock();
    if (s_uart_tx_dma_active) {
        dma_disable_channel(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
        dma_abort_channel(TARGET_UART_DMA, 1UL << TARGET_UART_TX_DMA_CHANNEL);
        dma_clear_transfer_status(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
        s_uart_tx_dma_active = false;
        s_uart_tx_dma_length = 0U;
        s_uart_tx_dma_done = false;
        s_uart_tx_dma_fault = false;
    }
    s_uart_tx_tail = s_uart_tx_head;
    s_uart_tx_retired_bytes = s_uart_tx_enqueued_bytes;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_tx_foreground_resume = false;
#endif
    uart_discard_rx();
    s_session_reset_requested = false;
    uart_unlock(irq);
    return true;
}

__attribute__((noinline))
static void uart_apply_requested_line_coding(void)
{
    struct cdc_line_coding requested;

    if (!probex_usb_is_configured() || s_line_coding_applied_sequence == s_line_coding_request_sequence) {
        return;
    }
    if (s_uart_tx_dma_active || !uart_check_status(TARGET_UART, uart_stat_transmitter_empty)) {
        return;
    }

    const uint32_t irq = uart_lock();
    const uint32_t sequence = s_line_coding_request_sequence;
    requested = s_requested_line_coding;
    uart_unlock(irq);

    intc_m_disable_irq(TARGET_UART_IRQ);
    intc_m_disable_irq(TARGET_UART_DMA_IRQ);
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_dma_ready = false;
#endif
    dma_disable_channel(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL);
    dma_clear_transfer_status(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL);
    /* Keep the published prefix and any USB loan across the baud change.
     * Resume beyond that prefix when the UART is ready at the new rate. */
    s_uart_rx_dma_length = 0U;
    s_uart_rx_dma_completed_bytes = s_uart_rx_produced;

    if (uart_configure(&requested) == status_success) {
        s_active_line_coding = requested;
        s_uart_tx_budget = uart_tx_budget(&requested);
    } else {
        const uint32_t stats_irq = uart_lock();
        ++s_stats.line_coding_errors;
        uart_unlock(stats_irq);
        (void)uart_configure(&s_active_line_coding);
        if (s_line_coding_request_sequence == sequence)
            s_reported_line_coding = s_active_line_coding;
    }

    uart_clear_rxline_idle_flag(TARGET_UART);
    uart_rx_dma_rearm();
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_dma_ready = !s_uart_rx_dma_fault;
#endif
    dma_clear_transfer_status(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
    s_line_coding_applied_sequence = sequence;
    intc_m_enable_irq_with_priority(TARGET_UART_DMA_IRQ, s_uart_dma_polled ? 0U : TARGET_UART_DMA_IRQ_PRIORITY);
    intc_m_enable_irq_with_priority(TARGET_UART_IRQ, CDC_UART_RX_IDLE_PRIORITY);
}

__attribute__((noinline))
static void uart_collect_line_errors(void)
{
#if defined(HPM_IP_FEATURE_UART_RX_LINE_ERROR_DETECT) && (HPM_IP_FEATURE_UART_RX_LINE_ERROR_DETECT == 1)
    if (uart_rx_is_overrun(TARGET_UART)) {
        ++s_stats.uart_rx_overrun_errors;
        uart_clear_rx_overrun_flag(TARGET_UART);
    }
    if (uart_rx_is_framing_error(TARGET_UART)) {
        ++s_stats.uart_rx_framing_errors;
        uart_clear_rx_framing_error_flag(TARGET_UART);
    }
    if (uart_rx_is_parity_error(TARGET_UART)) {
        ++s_stats.uart_rx_parity_errors;
        uart_clear_rx_parity_error_flag(TARGET_UART);
    }
    if (uart_rx_is_break(TARGET_UART)) {
        ++s_stats.uart_rx_break_events;
        uart_clear_rx_break_flag(TARGET_UART);
    }
#else
    uint32_t status = uart_get_status(TARGET_UART);

    if ((status & uart_stat_overrun_error) != 0U) {
        ++s_stats.uart_rx_overrun_errors;
    }
    if ((status & uart_stat_framing_error) != 0U) {
        ++s_stats.uart_rx_framing_errors;
    }
    if ((status & uart_stat_parity_error) != 0U) {
        ++s_stats.uart_rx_parity_errors;
    }
    if ((status & uart_stat_line_break) != 0U) {
        ++s_stats.uart_rx_break_events;
    }
#endif
}

#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_CDC_HOTPATH_ILM)
PROBER_DEBUG_RAMFUNC
#endif
static void uart_rx_release(uint16_t sent)
{
    const uint16_t borrowed = s_uart_rx_loan_length;
    if (sent > borrowed)
        sent = borrowed;
    s_stats.uart_to_usb_bytes += sent;
    s_uart_rx_consumed_bytes += sent;
    s_uart_rx_loan_length = 0U;
}

#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_CDC_HOTPATH_ILM)
PROBER_DEBUG_RAMFUNC
#endif
static bool uart_rx_to_usb(bool sliced)
{
    if (s_uart_rx_dma_fault)
        return false;
    const uint32_t now = probex_pal_cycles32_now();
    const bool flush_due = now - s_uart_rx_last_refresh >= CDC_UART_RX_FLUSH_CYCLES;
    const uint32_t idle_events = s_uart_rx_idle_events;
    const uint32_t dma_events = s_uart_rx_dma_events;
    const bool idle = idle_events != s_uart_rx_seen_idle_events;
    if (idle || flush_due || dma_events != s_uart_rx_seen_dma_events) {
        uint32_t produced;
        if (!uart_rx_produced_bytes(&produced))
            return false;
        s_uart_rx_produced = produced;
        s_uart_rx_seen_idle_events = idle_events;
        s_uart_rx_seen_dma_events = dma_events;
        s_uart_rx_last_refresh = now;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        s_uart_rx_flush_pending |= idle || flush_due;
#endif
    }

    if (s_uart_rx_loan_length == 0U && (s_uart_rx_discard_pending || !probex_usb_is_configured())) {
        const uint32_t irq = uart_lock();
        uart_discard_rx();
        uart_unlock(irq);
    }

    if (s_uart_rx_dma_length == 0U) {
        const uint32_t irq = uart_lock();
        uart_rx_dma_rearm();
        uart_unlock(irq);
    }

    if (s_uart_rx_loan_length != 0U || s_uart_rx_discard_pending || !probex_usb_cdc_tx_ready())
        return false;
    const uint32_t available = s_uart_rx_produced - s_uart_rx_consumed_bytes;
    if (available == 0U)
        return false;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (sliced && available < CDC_UART_USB_BATCH_SIZE && !s_uart_rx_flush_pending)
        return false;
#else
    (void)sliced;
#endif

    const uint32_t offset = s_uart_rx_consumed_bytes & (CDC_UART_RX_DMA_BUFFER_SIZE - 1U);
    const uint32_t to_wrap = CDC_UART_RX_DMA_BUFFER_SIZE - offset;
    uint32_t length = available < to_wrap ? available : to_wrap;
    if (length > CDC_UART_USB_BATCH_SIZE)
        length = CDC_UART_USB_BATCH_SIZE;
    s_uart_rx_loan_length = (uint16_t)length;
    __asm__ volatile("fence iorw, iorw" ::: "memory");
    if (!probex_usb_cdc_submit_borrowed(s_uart_rx_dma_buffer + offset, (uint16_t)length, uart_rx_release)) {
        s_uart_rx_loan_length = 0U;
        return false;
    }
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (length == available)
        s_uart_rx_flush_pending = false;
#endif
    return true;
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
static PROBER_DEBUG_RAMFUNC bool cdc_uart_rx_slice(void *state)
{
    (void)state;
    if (!s_cdc_service_port_ready || !s_uart_rx_dma_ready ||
        s_uart_rx_dma_fault || s_session_reset_requested ||
        s_line_coding_applied_sequence != s_line_coding_request_sequence)
        return false;
    return uart_rx_to_usb(true);
}
#endif

/** Record a UART RX idle notification for the foreground CDC bridge. */
PROBEX_DECLARE_ISR_M(PROBER_BOARD_CDC_UART_IRQ, cdc_uart_rx_idle_isr)
void cdc_uart_rx_idle_isr(void)
{
    if (uart_is_rxline_idle(TARGET_UART)) {
        uart_clear_rxline_idle_flag(TARGET_UART);
        ++s_uart_rx_idle_events;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        cdc_service_wake();
#endif
    }
}

PROBEX_DECLARE_ISR_M(PROBEX_UART_DMA_IRQ, cdc_uart_dma_isr)
void cdc_uart_dma_isr(void)
{
#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_OB_FGPIO_PACED)
    const uint32_t half = HPM_HDMA->INTHALFSTS;
    const uint32_t complete = HPM_HDMA->INTTCSTS;
    const uint32_t errors = HPM_HDMA->INTERRSTS;
    const uint32_t aborted = HPM_HDMA->INTABORTSTS;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    const unsigned observed = s_dma_observer_mask;
    if (((half | complete | errors | aborted) & observed) != 0U) {
        const unsigned ready = ((half & observed) != 0U) | (((complete & observed) != 0U) << 1U);
        s_dma_observer(ready, ((errors | aborted) & observed) != 0U);
    }
#endif
#endif
#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_OB_FGPIO_PACED)
    const uint32_t rx = 1UL << PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL;
    const uint32_t tx = 1UL << PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL;
    const uint32_t uart = rx | tx;
    /* Acknowledge just the observed UART flags. The shared SPI channels own
     * their own status. */
    if ((half & uart) != 0U)
        HPM_HDMA->INTHALFSTS = half & uart;
    if ((complete & uart) != 0U)
        HPM_HDMA->INTTCSTS = complete & uart;
    if ((errors & uart) != 0U)
        HPM_HDMA->INTERRSTS = errors & uart;
    if ((aborted & uart) != 0U)
        HPM_HDMA->INTABORTSTS = aborted & uart;
    if (((errors | aborted) & rx) != 0U)
        s_uart_rx_dma_fault = true;
    if ((complete & rx) != 0U) {
        s_uart_rx_dma_completed_bytes += s_uart_rx_dma_length;
        s_uart_rx_dma_length = 0U;
        uart_rx_dma_rearm();
    }
    if (((half | complete) & rx) != 0U) {
        ++s_uart_rx_dma_events;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        cdc_service_wake();
#endif
    }
    /* Shared IRQ status can include the masked first segment's TC.
     * CHEN drops only after the finite link has finished. */
    const bool tx_done = (complete & tx) != 0U && dma_check_enabled_channel(TARGET_UART_DMA, tx) == 0U;
    if (tx_done) {
        s_uart_tx_dma_done = true;
    }
    if (((errors | aborted) & tx) != 0U)
        s_uart_tx_dma_fault = true;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (tx_done || ((errors | aborted) & tx) != 0U) {
        if (probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT && probex_pal_usb_irq_deferred()) {
            /* The foreground masks this DMA IRQ when editing TX state. While
             * this IRQ is in service, the sampler can preempt but owns no
             * UART state, and the USB IRQ only latches controller events. */
            if (uart_tx_dma_complete_locked()) {
                s_uart_tx_foreground_resume = true;
                if (probex_board_cdc_tx_ready(cdc_uart_bridge_is_open())) {
                    uart_tx_dma_start_locked();
                }
            }
        } else if (uart_tx_irq_service_allowed()) {
            const bool released = uart_tx_dma_complete();
            uart_tx_dma_start();
            if (released) {
                probex_hpm_usb_resume_cdc_out();
            }
        }
    }
#endif
#else
    uint32_t status = dma_check_transfer_status(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL);
    if ((status & (DMA_CHANNEL_STATUS_ERROR | DMA_CHANNEL_STATUS_ABORT)) != 0U)
        s_uart_rx_dma_fault = true;
    if ((status & DMA_CHANNEL_STATUS_TC) != 0U) {
        s_uart_rx_dma_completed_bytes += s_uart_rx_dma_length;
        s_uart_rx_dma_length = 0U;
        uart_rx_dma_rearm();
    }
    if ((status & (DMA_CHANNEL_STATUS_HALF_TC | DMA_CHANNEL_STATUS_TC)) != 0U) {
        ++s_uart_rx_dma_events;
    }
    status = dma_check_transfer_status(TARGET_UART_DMA, TARGET_UART_TX_DMA_CHANNEL);
    if ((status & DMA_CHANNEL_STATUS_TC) != 0U &&
        dma_check_enabled_channel(TARGET_UART_DMA, 1UL << TARGET_UART_TX_DMA_CHANNEL) == 0U) {
        s_uart_tx_dma_done = true;
    }
    if ((status & (DMA_CHANNEL_STATUS_ERROR | DMA_CHANNEL_STATUS_ABORT)) != 0U) {
        s_uart_tx_dma_fault = true;
    }
#endif
}

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
void probex_hpm_dma_observe(unsigned channel, void (*callback)(unsigned events, bool fault))
{
    s_dma_observer = callback;
    s_dma_observer_mask = callback != NULL ? UINT32_C(1) << channel : 0U;
}
#endif

void probex_hpm_cdc_dma_set_polled(bool polled)
{
#ifdef PROBEX_OB_FGPIO_PACED
    /* The finite RX span must rearm before the UART FIFO fills. The DMA
     * handler only acknowledges status and rearms RX at low priority;
     * USB and UART TX work stay in the foreground. */
    if (polled)
        return;
#endif
    if (polled == s_uart_dma_polled)
        return;
    if (polled) {
        s_uart_dma_irq_priority = probex_hpm_mask_irq(TARGET_UART_DMA_IRQ);
    } else {
        intc_set_irq_priority(TARGET_UART_DMA_IRQ, s_uart_dma_irq_priority);
    }
    s_uart_dma_polled = polled;
}

void cdc_uart_bridge_init(void)
{
    s_target_uart = probex_board_cdc_uart();
    s_target_uart->init_pins_and_clock();

    memset(&s_stats, 0, sizeof(s_stats));
    s_active_line_coding.dwDTERate = 115200U;
    s_active_line_coding.bDataBits = 8U;
    s_active_line_coding.bParityType = 0U;
    s_active_line_coding.bCharFormat = 0U;
    s_reported_line_coding = s_active_line_coding;
    s_requested_line_coding = s_active_line_coding;
    s_line_coding_request_sequence = 0U;
    s_line_coding_applied_sequence = 0U;
    s_uart_tx_head = 0U;
    s_uart_tx_enqueued_bytes = 0U;
    s_uart_tx_retired_bytes = 0U;
    s_uart_tx_budget = uart_tx_budget(&s_active_line_coding);
    s_uart_rx_loan_length = 0U;
    s_uart_tx_tail = 0U;
    s_uart_tx_dma_length = 0U;
    s_uart_tx_dma_active = false;
    s_uart_tx_dma_done = false;
    s_uart_tx_dma_fault = false;
    s_uart_rx_dma_fault = false;
    s_uart_rx_idle_events = 0U;
    s_rts = false;
    s_session_reset_requested = false;

    dma_channel_config_t tx = {0};
    dma_default_channel_config(TARGET_UART_DMA, &tx);
    tx.src_width = DMA_TRANSFER_WIDTH_BYTE;
    tx.dst_width = DMA_TRANSFER_WIDTH_BYTE;
    tx.dst_addr = (uint32_t)&TARGET_UART->THR;
    tx.dst_addr_ctrl = DMA_ADDRESS_CONTROL_FIXED;
    tx.dst_mode = DMA_HANDSHAKE_MODE_HANDSHAKE;
    /* The terminal descriptor keeps the same UART request and byte width.
     * Only its source address and exact length change between batches. */
    s_uart_tx_dma_ready = dma_config_linked_descriptor(TARGET_UART_DMA, &s_uart_tx_dma_pong,
                                                      TARGET_UART_TX_DMA_CHANNEL, &tx) == status_success;

    if (uart_configure(&s_active_line_coding) != status_success) {
        ++s_stats.line_coding_errors;
    }

    dmamux_config(TARGET_UART_DMAMUX, TARGET_UART_RX_DMAMUX_CHANNEL, TARGET_UART_RX_DMA_REQUEST, true);
    dmamux_config(TARGET_UART_DMAMUX, TARGET_UART_TX_DMAMUX_CHANNEL, TARGET_UART_TX_DMA_REQUEST, true);

    intc_m_disable_irq(TARGET_UART_IRQ);
    intc_m_disable_irq(TARGET_UART_DMA_IRQ);
    uart_clear_rxline_idle_flag(TARGET_UART);
    if (uart_rx_dma_start() != status_success) {
        s_uart_rx_dma_fault = true;
    }
    intc_m_enable_irq_with_priority(TARGET_UART_DMA_IRQ, TARGET_UART_DMA_IRQ_PRIORITY);
    intc_m_enable_irq_with_priority(TARGET_UART_IRQ, CDC_UART_RX_IDLE_PRIORITY);
}

void cdc_uart_bridge_reset(void)
{
    s_uart_rx_discard_pending = true;
    s_rts = false;
    s_session_reset_requested = true;
}

#ifdef PROBEX_CDC_TX_ZERO_COPY
#if defined(PROBEX_OB_FGPIO_PACED) || defined(PROBEX_HSLINK_CDC_SERVICE_IRQ)
PROBER_DEBUG_RAMFUNC
#endif
uint8_t *cdc_uart_bridge_usb_out_slot(void)
{
    const uint32_t head = s_uart_tx_head;
    if (s_session_reset_requested || !uart_tx_has_space(head, 1U)) {
        return NULL;
    }
    /* USB is the sole producer. Keep the slot invisible to UART DMA
     * until its OUT completion publishes the actual packet length. */
    return s_uart_tx_ring[head & (CDC_UART_TX_PACKETS - 1U)];
}
#endif

#if defined(PROBEX_OB_FGPIO_PACED) || defined(PROBEX_HSLINK_CDC_SERVICE_IRQ)
PROBER_DEBUG_RAMFUNC
#endif
bool cdc_uart_bridge_usb_out(const uint8_t *data, size_t length)
{
    if ((data == NULL) || (length == 0U)) {
        return true;
    }
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    /* Consume inactive OUT packets without replaying them on the next link. */
    if (!probex_board_cdc_tx_ready(cdc_uart_bridge_is_open()))
        return true;
#endif
    if (s_session_reset_requested || length > CDC_UART_TX_PACKET_BYTES) {
        ++s_stats.usb_out_backpressure_events;
        return false;
    }

    const uint32_t head = s_uart_tx_head;
    if (!uart_tx_has_space(head, length)) {
        ++s_stats.usb_out_backpressure_events;
        return false;
    }

    const uint32_t packet = head & (CDC_UART_TX_PACKETS - 1U);
    if (data != s_uart_tx_ring[packet]) {
        return false;
    }
    if (s_session_reset_requested) {
        ++s_stats.usb_out_backpressure_events;
        return false;
    }
    s_uart_tx_packet_lengths[packet] = (uint16_t)length;
    s_uart_tx_enqueued_bytes += (uint32_t)length;
#if defined(PROBEX_SCHED_AUDIT) && defined(PROBEX_HSLINK_CDC_SERVICE_IRQ)
    s_uart_tx_usb_direct_bytes += (uint32_t)length;
#endif
    __asm__ volatile("" ::: "memory");
    s_uart_tx_head = head + 1U;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (uart_tx_irq_service_allowed() ||
        (probex_pal_usb_irq_deferred() && probex_stream_profile() == PROBEX_STREAM_PROFILE_TIMER_PREEMPT)) {
        uart_tx_dma_start();
    }
#endif
    return true;
}

void cdc_uart_bridge_set_line_coding(const struct cdc_line_coding *line_coding)
{
    if (!line_coding_is_valid(line_coding)) {
        ++s_stats.line_coding_errors;
        return;
    }

    const bool pending = s_line_coding_applied_sequence != s_line_coding_request_sequence;
    const struct cdc_line_coding *const current = pending ? &s_requested_line_coding : &s_active_line_coding;
    if (line_coding_equal(current, line_coding))
        return;
    s_requested_line_coding = *line_coding;
    s_reported_line_coding = *line_coding;
    __asm__ volatile("" ::: "memory");
    ++s_line_coding_request_sequence;
}

void cdc_uart_bridge_get_line_coding(struct cdc_line_coding *line_coding)
{
    if (line_coding != NULL) {
        *line_coding = s_reported_line_coding;
    }
}

void cdc_uart_bridge_set_dtr(bool enabled)
{
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    s_dtr = enabled;
    probex_board_cdc_set_dtr(enabled);
#else
    (void)enabled;
#endif
}

bool cdc_uart_bridge_is_open(void)
{
#ifdef PROBEX_CDC_SHARED_TDI_TDO
    return s_dtr && probex_usb_is_configured();
#else
    return probex_usb_is_configured();
#endif
}

void cdc_uart_bridge_set_rts(bool enabled)
{
    s_rts = enabled;
    if (s_target_uart->rts_available) {
        uart_modem_write_rts_pin(TARGET_UART, enabled);
    }
}

void cdc_uart_bridge_get_stats(cdc_uart_bridge_stats_t *stats)
{
    if (stats != NULL) {
        const uint32_t irq = uart_lock();
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        const uint32_t service = probex_hpm_mask_irq(IRQn_GPTMR1);
#endif
        *stats = s_stats;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
        intc_set_irq_priority(IRQn_GPTMR1, service);
#endif
        uart_unlock(irq);
    }
}

#ifdef PROBEX_SCHED_AUDIT
PROBER_DEBUG_RAMFUNC
uint32_t probex_hpm_cdc_tx_completed_bytes(void)
{
    return __atomic_load_n(&s_stats.usb_to_uart_bytes, __ATOMIC_RELAXED);
}
#endif

#ifdef PROBEX_SCHED_AUDIT
uint32_t cdc_uart_tx_chain_count(void)
{
    return s_uart_tx_chain_count;
}
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
uint32_t cdc_uart_tx_direct_bytes(void)
{
    return s_uart_tx_usb_direct_bytes;
}
#endif
#endif

void probex_hpm_cdc_uart_poll_during_transfer(void)
{
    if (!probex_usb_is_configured() || s_session_reset_requested || probex_hpm_sampling_irq_active() ||
        s_line_coding_applied_sequence != s_line_coding_request_sequence ||
        !probex_board_cdc_tx_ready(cdc_uart_bridge_is_open())) {
        return;
    }
    probex_usb_cdc_out_resume(uart_tx_dma_complete());
    uart_tx_dma_start();
    (void)uart_rx_to_usb(false);
}

__attribute__((noinline))
static void uart_cdc_port_not_ready(void)
{
    if (!probex_usb_is_configured())
        (void)uart_rx_to_usb(false);
}

__attribute__((noinline))
static void uart_rx_dma_recover(void)
{
    intc_m_disable_irq(TARGET_UART_DMA_IRQ);
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    s_uart_rx_dma_ready = false;
#endif
    s_uart_rx_dma_fault = false;
    ++s_stats.dma_rx_errors;
    dma_disable_channel(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL);
    dma_clear_transfer_status(TARGET_UART_DMA, TARGET_UART_RX_DMA_CHANNEL);
    if (uart_rx_dma_start() != status_success)
        s_uart_rx_dma_fault = true;
    intc_m_enable_irq_with_priority(TARGET_UART_DMA_IRQ,
                                    s_uart_dma_polled ? 0U : TARGET_UART_DMA_IRQ_PRIORITY);
}

#if defined(PROBEX_HSLINK_CDC_SERVICE_IRQ) || defined(PROBEX_CDC_HOTPATH_ILM)
PROBER_DEBUG_RAMFUNC
#endif
void cdc_uart_bridge_poll(void (*sample_poll)(bool wait))
{
    if (s_uart_dma_polled)
        cdc_uart_dma_isr();
    const bool tx_released = (s_uart_tx_dma_done || s_uart_tx_dma_fault) && uart_tx_dma_complete();
    const bool session_reset = s_session_reset_requested && uart_session_reset();
    if (!probex_hpm_sampling_irq_active())
        sample_poll = NULL;
    if (sample_poll != NULL)
        sample_poll(false);

    if (s_line_coding_applied_sequence != s_line_coding_request_sequence)
        uart_apply_requested_line_coding();
    if (s_uart_rx_dma_fault && s_uart_rx_loan_length == 0U)
        uart_rx_dma_recover();

    bool resume = tx_released || session_reset;
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (s_uart_tx_foreground_resume) {
        const uint32_t irq = uart_lock();
        s_uart_tx_foreground_resume = false;
        uart_unlock(irq);
        resume = true;
    }
#endif
    probex_usb_cdc_out_resume(resume);
    const bool cdc_ready = probex_board_cdc_tx_ready(cdc_uart_bridge_is_open());
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (s_cdc_service_active && s_cdc_service_port_ready != cdc_ready) {
        s_cdc_service_port_ready = cdc_ready;
        if (cdc_ready)
            cdc_service_wake();
    }
#endif
    if (!cdc_ready) {
        uart_cdc_port_not_ready();
        return;
    }
    if (sample_poll != NULL)
        sample_poll(true);

    uart_tx_dma_start();
    if (sample_poll != NULL)
        sample_poll(true);

    uart_collect_line_errors();
#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
    if (s_cdc_service_active) {
        if (probex_pal_cycles32_now() - s_uart_rx_last_refresh >= CDC_UART_RX_FLUSH_CYCLES)
            cdc_service_wake();
        return;
    }
#endif
    if (sample_poll != NULL)
        sample_poll(true);
    (void)uart_rx_to_usb(false);
}
