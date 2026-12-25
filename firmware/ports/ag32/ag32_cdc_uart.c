/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Polled ring-buffer CDC-ACM <-> AG32 UART0 bridge.
 */
#include "cdc_uart_bridge.h"

#include "probex_pal.h"
#include "probex_usb.h"
#include "system.h"
#include "uart.h"

#include <string.h>

#define AG32_CDC_UART_DEV   UART0
#define AG32_CDC_UART_MASK  APB_MASK_UART0
#define AG32_CDC_BUF_SIZE   256U

static struct cdc_line_coding s_coding = { 115200U, 0U, 0U, 8U };
static cdc_uart_bridge_stats_t s_stats;
static volatile bool s_open;

static uint8_t  s_tx_buf[AG32_CDC_BUF_SIZE];
static uint32_t s_tx_head;
static uint32_t s_tx_len;
static uint8_t  s_rx_buf[64U];
static uint32_t s_rx_len;

static void apply_uart_config(const struct cdc_line_coding *cfg)
{
    UART_LCR_DataBitsTypeDef db = UART_LCR_DATABITS_8;
    if (cfg->bDataBits == 5U) {
        db = UART_LCR_DATABITS_5;
    } else if (cfg->bDataBits == 6U) {
        db = UART_LCR_DATABITS_6;
    } else if (cfg->bDataBits == 7U) {
        db = UART_LCR_DATABITS_7;
    }
    UART_LCR_StopBitsTypeDef sb = (cfg->bCharFormat == 2U) ? UART_LCR_STOPBITS_2 : UART_LCR_STOPBITS_1;
    UART_LCR_ParityTypeDef par = UART_LCR_PARITY_NONE;
    if (cfg->bParityType == 1U) {
        par = UART_LCR_PARITY_ODD;
    } else if (cfg->bParityType == 2U) {
        par = UART_LCR_PARITY_EVEN;
    }
    UART_Init(AG32_CDC_UART_DEV, cfg->dwDTERate, db, sb, par, UART_LCR_FIFO_16);
}

void cdc_uart_bridge_init(void)
{
    SYS_EnableAPBClock(AG32_CDC_UART_MASK);
    memset(&s_stats, 0, sizeof(s_stats));
    s_open    = false;
    s_tx_head = 0U;
    s_tx_len  = 0U;
    s_rx_len  = 0U;
    apply_uart_config(&s_coding);
}

void cdc_uart_bridge_set_line_coding(const struct cdc_line_coding *coding)
{
    if (coding == NULL || coding->dwDTERate < 300U || coding->dwDTERate > 3000000U ||
        coding->bDataBits < 5U || coding->bDataBits > 8U ||
        (coding->bCharFormat != 0U && coding->bCharFormat != 2U) || coding->bParityType > 2U) {
        ++s_stats.line_coding_errors;
        return;
    }
    s_coding = *coding;
    apply_uart_config(&s_coding);
}

void cdc_uart_bridge_get_line_coding(struct cdc_line_coding *out)
{
    if (out != NULL) {
        *out = s_coding;
    }
}

void cdc_uart_bridge_set_dtr(bool enabled)
{
    s_open = enabled;
}

void cdc_uart_bridge_set_rts(bool enabled)
{
    (void)enabled;
}

bool cdc_uart_bridge_is_open(void)
{
    return s_open;
}

void cdc_uart_bridge_get_stats(cdc_uart_bridge_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

void cdc_uart_bridge_reset(void)
{
    const uint32_t irq = probex_pal_irq_lock();
    s_open    = false;
    s_tx_head = 0U;
    s_tx_len  = 0U;
    s_rx_len  = 0U;
    probex_pal_irq_unlock(irq);
}

bool cdc_uart_bridge_usb_out(const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0U) {
        return true;
    }
    if (s_tx_len != 0U || len > sizeof(s_tx_buf)) {
        ++s_stats.usb_out_backpressure_events;
        return false;
    }
    memcpy(s_tx_buf, data, len);
    s_tx_head = 0U;
    s_tx_len  = (uint32_t)len;
    return true;
}

void cdc_uart_bridge_poll(void (*sample_poll)(bool))
{
    if (s_tx_len == 0U && s_rx_len == 0U && UART_IsRxFifoEmpty(AG32_CDC_UART_DEV)) {
        probex_usb_cdc_out_resume(false);
        if (sample_poll != NULL) {
            sample_poll(false);
        }
        return;
    }

    uint32_t irq = probex_pal_irq_lock();
    const bool had_tx = (s_tx_len != 0U);
    while (s_tx_len > 0U && !UART_IsTxFifoFull(AG32_CDC_UART_DEV)) {
        AG32_CDC_UART_DEV->DR = s_tx_buf[s_tx_head++];
        --s_tx_len;
        ++s_stats.usb_to_uart_bytes;
    }
    const bool freed = had_tx && (s_tx_len == 0U);
    probex_pal_irq_unlock(irq);

    probex_usb_cdc_out_resume(freed);
    if (sample_poll != NULL) {
        sample_poll(false);
    }

    irq = probex_pal_irq_lock();
    for (uint32_t i = 0U; i < 32U && !UART_IsRxFifoEmpty(AG32_CDC_UART_DEV); ++i) {
        const uint8_t ch = (uint8_t)(AG32_CDC_UART_DEV->DR & 0xFFU);
        if (!s_open || s_rx_len >= sizeof(s_rx_buf)) {
            ++s_stats.uart_rx_dropped_bytes;
        } else {
            s_rx_buf[s_rx_len++] = ch;
        }
    }
    if (!s_open) {
        s_rx_len = 0U;
    }
    if (s_rx_len > 0U && probex_usb_cdc_submit(s_rx_buf, s_rx_len)) {
        s_stats.uart_to_usb_bytes += s_rx_len;
        s_rx_len = 0U;
    }
    probex_pal_irq_unlock(irq);
}
