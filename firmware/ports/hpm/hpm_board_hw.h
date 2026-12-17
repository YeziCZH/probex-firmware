/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_HPM_BOARD_HW_H
#define PROBEX_HPM_BOARD_HW_H

#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "board_hal.h"
#include "hpm_dmav2_drv.h"
#include "probex_layout.h"

#define PROBEX_UART_DMA_IRQ IRQn_HDMA

/** Clear one PLIC source priority within a short global-MIE window.
 * @param[in] irq PLIC source to mask.
 * @return Previous source priority for intc_set_irq_priority().
 */
uint32_t probex_hpm_mask_irq(uint32_t irq);
bool probex_hpm_sampling_irq_active(void);
void probex_hpm_set_sampling_irq_active(bool active);
/** Request bounded foreground USB service for a short-period sample stream.
 * @param[in] deferred Whether to use the USB IRQ event latch. Disabling this
 * drains pending foreground completions before the IRQ resumes direct service.
 */
void probex_hpm_usb_set_deferred(bool deferred);
#ifdef PROBEX_SCHED_AUDIT
/** Snapshot the UART TX DMA completion counter from a read-only audit.
 * @return Bytes accounted by completed DMA batches.
 */
uint32_t probex_hpm_cdc_tx_completed_bytes(void);
#endif
/** Poll a CDC data batch while a foreground debug request owns the transport. */
void probex_hpm_cdc_uart_poll_during_transfer(void);
/** Start the HSLink Pro CDC service timer for a foreground sample stream.
 * @param[in] period_us Period between samples, in microseconds.
 * @return Whether the timer started.
 */
bool probex_hpm_cdc_service_start(uint32_t period_us);
/** Stop the HSLink Pro CDC service timer. */
void probex_hpm_cdc_service_stop(void);
/** Switch UART DMA completion service between the IRQ and foreground.
 * @param[in] polled True while foreground owns DMA status handling.
 */
void probex_hpm_cdc_dma_set_polled(bool polled);
#if defined(PROBEX_HSLINK_WCH) && defined(PROBEX_ENABLE_ARM_STRICT_DUMP) && PROBEX_ENABLE_ARM
/** Issue one prepared posted SWD AP read without retry.
 * @param[in] lane AP register address bits A[3:2] in the selected bank.
 * @param[out] word Previous posted AP result.
 * @return True after the wire response and parity pass.
 */
bool probex_hpm_swd_timed_word(unsigned lane, uint32_t *word);
#ifdef PROBEX_ENABLE_ARM_PACED_RTT
/** Run one bounded 30 MHz SWD transaction for a paced RTT slot.
 * @param[in] request Four-bit APnDP, RnW and register address field.
 * @param[in,out] word Data to write or buffer for the read result.
 * @return True when ACK and parity pass.
 */
bool probex_hpm_swd_timed_transfer(unsigned request, uint32_t *word);
#endif
#endif

#ifdef PROBEX_HSLINK_CDC_SERVICE_IRQ
/** Route DMA events on one additional channel to a board service.
 * @param[in] channel DMA channel index.
 * @param[in] callback Receives the half/full event bits and the fault state.
 */
void probex_hpm_dma_observe(unsigned channel, void (*callback)(unsigned events, bool fault));
/** Recycle pending CDC OUT data when the TX DMA frees ring space. */
void probex_hpm_usb_resume_cdc_out(void);
extern volatile uint32_t probex_hpm_sample_deadline;
#endif

typedef struct probex_board_pin_assignment {
    const char *soc_pad_name;
    const char *signal_name;
    const char *connector_name;
    uint16_t connector_pin;
    uint16_t reserved;
} probex_board_pin_assignment_t;

typedef struct probex_board_uart {
    const char *instance_name;
    UART_Type *base;
    DMA_Type *dma;
    DMAMUX_Type *dmamux;
    void (*init_pins_and_clock)(void);

    clock_name_t clock_name;
    uint32_t uart_irq;
    uint32_t dma_irq;

    probex_board_pin_assignment_t tx;
    probex_board_pin_assignment_t rx;

    bool rts_available;
    uint8_t dma_irq_priority;
    uint8_t rx_dma_channel;
    uint8_t tx_dma_channel;
    uint8_t rx_dmamux_channel;
    uint8_t tx_dmamux_channel;
    uint8_t rx_dma_request;
    uint8_t tx_dma_request;
    hpm_stat_t (*set_baud_clock)(uint32_t baudrate);
} probex_board_uart_t;

typedef enum probex_board_pin_direction {
    PROBER_BOARD_PIN_INPUT = 0,
    PROBER_BOARD_PIN_OUTPUT,
    PROBER_BOARD_PIN_RESERVED,
} probex_board_pin_direction_t;

typedef struct probex_board_gpio_assignment {
    const char *soc_pad_name;
    const char *native_signal_name;
    probex_board_pin_direction_t direction;
    uint8_t gpio_port;
    uint8_t gpio_pin;
    uint8_t reserved[2];
} probex_board_gpio_assignment_t;

typedef struct probex_board_jtag {
    const char *pad_group_name;
    const char *gpio_controller_name;
    GPIO_Type *gpio;
    probex_board_gpio_assignment_t tck;
    probex_board_gpio_assignment_t tms;
    probex_board_gpio_assignment_t tdi;
    probex_board_gpio_assignment_t tdo;
    probex_board_gpio_assignment_t trst;
    bool trst_implemented;
    bool requires_external_isolation;
    uint8_t reserved[2];
} probex_board_jtag_t;

#if UINTPTR_MAX == UINT32_MAX
PROBER_LAYOUT_ASSERT_SIZE(probex_board_pin_assignment_t, 16U);
PROBER_LAYOUT_ASSERT_ALIGN(probex_board_pin_assignment_t, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_pin_assignment_t, connector_pin, 12U);
PROBER_LAYOUT_ASSERT_NO_TAIL_PADDING(probex_board_pin_assignment_t, reserved);

PROBER_LAYOUT_ASSERT_SIZE(probex_board_uart_t, 76U);
PROBER_LAYOUT_ASSERT_ALIGN(probex_board_uart_t, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_uart_t, instance_name, 0U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_uart_t, clock_name, 20U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_uart_t, tx, 32U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_uart_t, rts_available, 64U);
PROBER_LAYOUT_ASSERT_NO_TAIL_PADDING(probex_board_uart_t, set_baud_clock);

PROBER_LAYOUT_ASSERT_SIZE(probex_board_gpio_assignment_t, 16U);
PROBER_LAYOUT_ASSERT_ALIGN(probex_board_gpio_assignment_t, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_gpio_assignment_t, direction, 8U);
PROBER_LAYOUT_ASSERT_NO_TAIL_PADDING(probex_board_gpio_assignment_t, reserved);

PROBER_LAYOUT_ASSERT_SIZE(probex_board_jtag_t, 96U);
PROBER_LAYOUT_ASSERT_ALIGN(probex_board_jtag_t, 4U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_jtag_t, tck, 12U);
PROBER_LAYOUT_ASSERT_OFFSET(probex_board_jtag_t, trst_implemented, 92U);
PROBER_LAYOUT_ASSERT_NO_TAIL_PADDING(probex_board_jtag_t, reserved);
#endif

const probex_board_uart_t *probex_board_cdc_uart(void);
const probex_board_jtag_t *probex_board_jtag(void);

#endif /* PROBEX_HPM_BOARD_HW_H */
