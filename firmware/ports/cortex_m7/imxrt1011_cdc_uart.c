/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "cdc_uart_bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board_hal.h"
#include "imxrt1011_regs.h"
#include "probex_pal.h"
#include "probex_usb.h"

/* LPUART1 root clock on i.MX RT1011 (24 MHz OSC when CSCDR1.UART_CLK_SEL=1). */
#define LPUART_ROOT_CLK_HZ        24000000UL
#define LPUART_BAUD_OSR_DEFAULT   15UL /* 16x oversampling */
#define LPUART_STAT_TDRE          (1UL << 23)
#define LPUART_STAT_RDRF          (1UL << 21)
#define LPUART_STAT_IDLE          (1UL << 20)
#define LPUART_STAT_OR            (1UL << 19)
#define LPUART_STAT_FE            (1UL << 17)
#define LPUART_STAT_PF            (1UL << 16)
#define LPUART_CTRL_TE            (1UL << 19)
#define LPUART_CTRL_RE            (1UL << 18)

#define UART_TX_RING_SIZE         1024U
#define UART_RX_RING_SIZE         1024U

static uint8_t s_tx_ring[UART_TX_RING_SIZE];
static uint8_t s_rx_ring[UART_RX_RING_SIZE];
static uint16_t s_tx_head;
static uint16_t s_tx_tail;
static uint16_t s_rx_head;
static uint16_t s_rx_tail;
static bool s_dtr;
static bool s_rts;
static cdc_uart_bridge_stats_t s_stats;

static struct cdc_line_coding s_line_coding = {
    .dwDTERate = 115200U,
    .bCharFormat = 0U,
    .bParityType = 0U,
    .bDataBits = 8U,
};

static inline uint16_t ring_used(uint16_t head, uint16_t tail, uint16_t cap)
{
    return (uint16_t)((head >= tail) ? (head - tail) : (cap - tail + head));
}

static void lpuart_apply_line_coding(const struct cdc_line_coding *lc)
{
    if ((lc == NULL) || (lc->dwDTERate == 0U) ||
        (lc->bDataBits < 7U) || (lc->bDataBits > 8U) ||
        (lc->bCharFormat > 2U) || (lc->bParityType > 2U)) {
        ++s_stats.line_coding_errors;
        return;
    }

    const uint32_t ctrl = IMXRT_LPUART1_CTRL;
    IMXRT_LPUART1_CTRL = ctrl & ~(LPUART_CTRL_TE | LPUART_CTRL_RE);

    uint32_t sbr = (LPUART_ROOT_CLK_HZ + (lc->dwDTERate * 8U)) / (lc->dwDTERate * 16U);
    if (sbr == 0U) {
        sbr = 1U;
    } else if (sbr > 0x1FFFU) {
        sbr = 0x1FFFU;
    }

    uint32_t baud = (LPUART_BAUD_OSR_DEFAULT << 24) | (sbr & 0x1FFFU);
    if (lc->bCharFormat == 2U) {
        baud |= (1UL << 13); /* SBNS = 2 stop bits */
    }
    IMXRT_LPUART1_BAUD = baud;

    uint32_t next_ctrl = LPUART_CTRL_TE | LPUART_CTRL_RE;
    if (lc->bParityType != 0U) {
        next_ctrl |= (1UL << 1); /* PE */
        if (lc->bParityType == 1U) {
            next_ctrl |= (1UL << 0); /* PT = odd */
        }
        if (lc->bDataBits == 8U) {
            next_ctrl |= (1UL << 4); /* M = 9-bit data + parity */
        }
    }
    IMXRT_LPUART1_CTRL = next_ctrl;
    s_line_coding = *lc;
}

static void lpuart_drain_hw_rx(void)
{
    const uint32_t stat = IMXRT_LPUART1_STAT;
    if ((stat & LPUART_STAT_OR) != 0U) {
        ++s_stats.uart_rx_overrun_errors;
        IMXRT_LPUART1_STAT = LPUART_STAT_OR;
    }
    if ((stat & LPUART_STAT_FE) != 0U) {
        ++s_stats.uart_rx_framing_errors;
        IMXRT_LPUART1_STAT = LPUART_STAT_FE;
    }
    if ((stat & LPUART_STAT_PF) != 0U) {
        ++s_stats.uart_rx_parity_errors;
        IMXRT_LPUART1_STAT = LPUART_STAT_PF;
    }

    while ((IMXRT_LPUART1_STAT & LPUART_STAT_RDRF) != 0U) {
        const uint8_t ch = (uint8_t)IMXRT_LPUART1_DATA;
        const uint16_t next_head = (uint16_t)((s_rx_head + 1U) % UART_RX_RING_SIZE);
        if (next_head == s_rx_tail) {
            ++s_stats.uart_rx_dropped_bytes;
        } else {
            s_rx_ring[s_rx_head] = ch;
            s_rx_head = next_head;
        }
    }
}

void cdc_uart_bridge_init(void)
{
    /* Ungate LPUART1 (CCM_CCGR5 CG12) on 24 MHz OSC. */
    IMXRT_CCM_CCGR5 |= (3UL << 24);
    IMXRT_CCM_CSCDR1 |= (1UL << 6); /* UART_CLK_SEL = OSC_24M */
    IMXRT_LPUART1_WATER = 0U;
    s_tx_head = s_tx_tail = 0U;
    s_rx_head = s_rx_tail = 0U;
    s_stats = (cdc_uart_bridge_stats_t){0};
    lpuart_apply_line_coding(&s_line_coding);
}

void cdc_uart_bridge_poll(void (*sample_poll)(bool wait))
{
    (void)sample_poll;
    lpuart_drain_hw_rx();

    while ((s_tx_tail != s_tx_head) && ((IMXRT_LPUART1_STAT & LPUART_STAT_TDRE) != 0U)) {
        IMXRT_LPUART1_DATA = s_tx_ring[s_tx_tail];
        s_tx_tail = (uint16_t)((s_tx_tail + 1U) % UART_TX_RING_SIZE);
        ++s_stats.usb_to_uart_bytes;
    }
    probex_usb_cdc_out_resume(true);

    /* A USB reset can clear both cursors from the ISR. Keep submission and
     * the corresponding cursor advance in the same critical section. */
    const uint32_t irq = probex_pal_irq_lock();
    if (s_rx_tail != s_rx_head && probex_usb_cdc_tx_ready() && probex_board_cdc_tx_ready(s_dtr)) {
        const size_t end = s_rx_head > s_rx_tail ? s_rx_head : UART_RX_RING_SIZE;
        const size_t available = end - s_rx_tail;
        const size_t count = available < 256U ? available : 256U;
        if (probex_usb_cdc_submit(&s_rx_ring[s_rx_tail], count)) {
            s_rx_tail = (uint16_t)((s_rx_tail + count) % UART_RX_RING_SIZE);
            s_stats.uart_to_usb_bytes += (uint32_t)count;
        }
    }
    probex_pal_irq_unlock(irq);
}

bool cdc_uart_bridge_usb_out(const uint8_t *data, size_t length)
{
    if ((data == NULL) || (length == 0U)) {
        return true;
    }
    const uint16_t free_bytes = (uint16_t)(UART_TX_RING_SIZE - 1U - ring_used(s_tx_head, s_tx_tail, UART_TX_RING_SIZE));
    if (length > free_bytes) {
        ++s_stats.usb_out_backpressure_events;
        return false;
    }
    for (size_t i = 0U; i < length; ++i) {
        s_tx_ring[s_tx_head] = data[i];
        s_tx_head = (uint16_t)((s_tx_head + 1U) % UART_TX_RING_SIZE);
    }
    return true;
}

void cdc_uart_bridge_set_line_coding(const struct cdc_line_coding *line_coding)
{
    lpuart_apply_line_coding(line_coding);
}

void cdc_uart_bridge_get_line_coding(struct cdc_line_coding *line_coding)
{
    if (line_coding != NULL) {
        *line_coding = s_line_coding;
    }
}

void cdc_uart_bridge_set_dtr(bool enabled)
{
    s_dtr = enabled;
}

bool cdc_uart_bridge_is_open(void)
{
    return s_dtr;
}

void cdc_uart_bridge_set_rts(bool enabled)
{
    s_rts = enabled;
}

void cdc_uart_bridge_reset(void)
{
    s_tx_head = s_tx_tail = 0U;
    s_rx_head = s_rx_tail = 0U;
    (void)s_rts;
}

void cdc_uart_bridge_get_stats(cdc_uart_bridge_stats_t *stats)
{
    if (stats != NULL) {
        *stats = s_stats;
    }
}
