// SPDX-License-Identifier: BSD-3-Clause
#include "cdc_uart_bridge.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "probex_usb.h"
#include <string.h>

static struct cdc_line_coding coding = {115200, 0, 0, 8};
static cdc_uart_bridge_stats_t stats;
static volatile bool open;
static uint8_t tx[PROBEX_USB_OUT_PACKET_BYTES], rx[64];
static volatile unsigned pending;
static unsigned pos, received;

void cdc_uart_bridge_init(void)
{
    uart_init(uart0, coding.dwDTERate);
    uart_set_translate_crlf(uart0, false);
    gpio_set_function(0, GPIO_FUNC_UART);
    gpio_set_function(1, GPIO_FUNC_UART);
}

void cdc_uart_bridge_set_line_coding(const struct cdc_line_coding *c)
{
    if (c->dwDTERate < 300 || c->dwDTERate > 3000000 || c->bDataBits < 5 ||
        c->bDataBits > 8 || (c->bCharFormat != 0 && c->bCharFormat != 2) || c->bParityType > 2) {
        ++stats.line_coding_errors;
        return;
    }
    coding = *c;
    uart_set_baudrate(uart0, c->dwDTERate);
    uart_set_format(uart0, c->bDataBits, c->bCharFormat ? 2 : 1,
                    c->bParityType == 1 ? UART_PARITY_ODD :
                    c->bParityType == 2 ? UART_PARITY_EVEN : UART_PARITY_NONE);
}

void cdc_uart_bridge_get_line_coding(struct cdc_line_coding *out) { *out = coding; }
void cdc_uart_bridge_set_dtr(bool enabled) { open = enabled; }
void cdc_uart_bridge_set_rts(bool enabled) { (void)enabled; }
bool cdc_uart_bridge_is_open(void) { return open; }
void cdc_uart_bridge_get_stats(cdc_uart_bridge_stats_t *out) { *out = stats; }

void cdc_uart_bridge_reset(void)
{
    open = false;
    pending = received = 0;
}

bool cdc_uart_bridge_usb_out(const uint8_t *data, size_t len)
{
    if (pending || len > sizeof(tx)) {
        ++stats.usb_out_backpressure_events;
        return false;
    }
    memcpy(tx, data, len);
    pos = 0;
    pending = len;
    return true;
}

void cdc_uart_bridge_poll(void (*sample_poll)(bool))
{
    /* Keep the vendor OUT/IN IRQ unmasked when the UART is idle. */
    if (!pending && !received && !uart_is_readable(uart0)) {
        probex_usb_cdc_out_resume(false);
        if (sample_poll) sample_poll(false);
        return;
    }
    /* Serialize packet handoff with USB callbacks. Never wait for FIFO space. */
    uint32_t irq = save_and_disable_interrupts();
    bool had_tx = pending != 0;
    while (pending && uart_is_writable(uart0)) {
        uart_get_hw(uart0)->dr = tx[pos++];
        --pending;
        ++stats.usb_to_uart_bytes;
    }
    bool freed = had_tx && !pending;
    restore_interrupts(irq);
    probex_usb_cdc_out_resume(freed);
    if (sample_poll) sample_poll(false);

    irq = save_and_disable_interrupts();
    for (unsigned i = 0; i < 32 && uart_is_readable(uart0); ++i) {
        uint32_t data = uart_get_hw(uart0)->dr;
        if (data & UART_UARTDR_OE_BITS) ++stats.uart_rx_overrun_errors;
        if (!open || received == sizeof(rx)) ++stats.uart_rx_dropped_bytes;
        else rx[received++] = (uint8_t)data;
    }
    if (!open) received = 0;
    if (received && probex_usb_cdc_submit(rx, received)) {
        stats.uart_to_usb_bytes += received;
        received = 0;
    }
    restore_interrupts(irq);
}
