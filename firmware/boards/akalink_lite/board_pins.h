/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef PROBEX_AKALINK_LITE_BOARD_PINS_H
#define PROBEX_AKALINK_LITE_BOARD_PINS_H

#include <stdbool.h>
#include "../hslink_pro_v121/scan_clocks.h"

/* CDC target UART: UART2 on PA08/PA09, shared with target JTAG TDI/TDO. */
#define PROBER_BOARD_CDC_UART_INSTANCE_NAME      "UART2"
#define PROBER_BOARD_CDC_UART_BASE               HPM_UART2
#define PROBER_BOARD_CDC_UART_CLOCK              clock_uart2
#define PROBER_BOARD_CDC_UART_IRQ                IRQn_UART2
#define PROBER_BOARD_CDC_UART_TX_PAD             IOC_PAD_PA08
#define PROBER_BOARD_CDC_UART_TX_FUNC            IOC_PA08_FUNC_CTL_UART2_TXD
#define PROBER_BOARD_CDC_UART_TX_PAD_NAME        "PA08"
#define PROBER_BOARD_CDC_UART_TX_SIGNAL_NAME     "TDI_TXD"
#define PROBER_BOARD_CDC_UART_TX_CONNECTOR_NAME  "J103"
#define PROBER_BOARD_CDC_UART_TX_CONNECTOR_PIN   5U
#define PROBER_BOARD_CDC_UART_RX_PAD             IOC_PAD_PA09
#define PROBER_BOARD_CDC_UART_RX_FUNC            IOC_PA09_FUNC_CTL_UART2_RXD
#define PROBER_BOARD_CDC_UART_RX_PAD_NAME        "PA09"
#define PROBER_BOARD_CDC_UART_RX_SIGNAL_NAME     "TDO_RXD"
#define PROBER_BOARD_CDC_UART_RX_CONNECTOR_NAME  "J103"
#define PROBER_BOARD_CDC_UART_RX_CONNECTOR_PIN   13U
#define PROBER_BOARD_CDC_UART_RTS_AVAILABLE      0

#define PROBER_BOARD_CDC_UART_DMA_CONTROLLER     HPM_HDMA
#define PROBER_BOARD_CDC_UART_DMA_IRQ            IRQn_HDMA
#define PROBER_BOARD_CDC_UART_DMAMUX_CONTROLLER  HPM_DMAMUX
#define PROBER_BOARD_CDC_UART_DMA_IRQ_PRIORITY   3U
#define PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL     0U
#define PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL     1U
#define PROBER_BOARD_CDC_UART_RX_DMAMUX_CHANNEL  \
    DMA_SOC_CHN_TO_DMAMUX_CHN(PROBER_BOARD_CDC_UART_DMA_CONTROLLER, \
                              PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL)
#define PROBER_BOARD_CDC_UART_TX_DMAMUX_CHANNEL  \
    DMA_SOC_CHN_TO_DMAMUX_CHN(PROBER_BOARD_CDC_UART_DMA_CONTROLLER, \
                              PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL)
#define PROBER_BOARD_CDC_UART_RX_DMA_REQUEST     HPM_DMA_SRC_UART2_RX
#define PROBER_BOARD_CDC_UART_TX_DMA_REQUEST     HPM_DMA_SRC_UART2_TX

#if (PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL == PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL)
#error "CDC UART RX and TX require distinct DMA channels"
#endif

/*
 * akaLink Lite target connector J103 is driven through SN74LVC1T45
 * level translators. The A side is fixed at +3V3, the B side follows the
 * target VTref on J103 pin 1.
 *
 * J103 target header connections through the SN74LVC1T45 translators:
 *   pin 1  VTref -> translator B-side supply and PB10 divider (ADC0.2)
 *   pin 5  O_JTDI <- U110 <- PA08 (TDI, also UART2 TXD)
 *   pin 7  O_JTMS <-> U111 <-> PA28 (TMS/SWDIO), DIR from PA30
 *   pin 9  O_JTCK <- U112 <- PA27 (TCK)
 *   pin 13 O_JTDO -> U113 -> PA09 (TDO, also UART2 RXD)
 *   pin 15 O_SRST <- Q104 <- PA26 (high asserts target reset)
 * J102 (PA04-PA07, MCU RESETN) is the probe's own programming header and is
 * not the target interface.
 */
#define PROBER_BOARD_JTAG_PAD_GROUP_NAME         "akaLink Lite target GPIO"
#define PROBER_BOARD_JTAG_REQUIRES_ISOLATION     0
#define PROBER_BOARD_JTAG_MAX_CLOCK_HZ           HSLINK_JTAG_MAX_HZ
#define PROBER_BOARD_CPU_CLOCK_HZ                360000000U

#define PROBER_JTAG_GPIO_CTRL                    HPM_FGPIO
#define PROBER_JTAG_GPIO_CTRL_NAME               "FGPIO/core0_fast"
#define PROBER_JTAG_GPIOM_CONTROLLER             gpiom_core0_fast

#define PROBER_JTAG_TDO_PAD                      IOC_PAD_PA09
#define PROBER_JTAG_TDO_PAD_NAME                 "PA09"
#define PROBER_JTAG_TDO_NATIVE_SIGNAL_NAME       "O_JTDO"
#define PROBER_JTAG_TDO_PORT                     GPIO_DI_GPIOA
#define PROBER_JTAG_TDO_PIN                      9U

#define PROBER_JTAG_TDI_PAD                      IOC_PAD_PA08
#define PROBER_JTAG_TDI_PAD_NAME                 "PA08"
#define PROBER_JTAG_TDI_NATIVE_SIGNAL_NAME       "O_JTDI"
#define PROBER_JTAG_TDI_PORT                     GPIO_DO_GPIOA
#define PROBER_JTAG_TDI_PIN                      8U

#define PROBER_JTAG_TCK_PAD                      IOC_PAD_PA27
#define PROBER_JTAG_TCK_PAD_NAME                 "PA27"
#define PROBER_JTAG_TCK_NATIVE_SIGNAL_NAME       "O_JTCK"
#define PROBER_JTAG_TCK_PORT                     GPIO_DO_GPIOA
#define PROBER_JTAG_TCK_PIN                      27U

#define PROBER_JTAG_TMS_PAD                      IOC_PAD_PA28
#define PROBER_JTAG_TMS_PAD_NAME                 "PA28"
#define PROBER_JTAG_TMS_NATIVE_SIGNAL_NAME       "O_JTMS/SWDIO"
#define PROBER_JTAG_TMS_PORT                     GPIO_DO_GPIOA
#define PROBER_JTAG_TMS_PIN                      28U

#define PROBER_JTAG_TRST_PAD                     IOC_PAD_PA31
#define PROBER_JTAG_TRST_PAD_NAME                "PA31"
#define PROBER_JTAG_TRST_NATIVE_SIGNAL_NAME      "JTRST(NC)"
#define PROBER_JTAG_TRST_PORT                    GPIO_DO_GPIOA
#define PROBER_JTAG_TRST_PIN                     31U

/* IEEE 1149.7 OScan1 cJTAG across JTCK=PA27 and TMSC=PA28. */
#define PROBER_BOARD_CJTAG_TCKC_PORT             PROBER_JTAG_TCK_PORT
#define PROBER_BOARD_CJTAG_TCKC_PIN              PROBER_JTAG_TCK_PIN
#define PROBER_BOARD_CJTAG_TMSC_PORT             PROBER_JTAG_TMS_PORT
#define PROBER_BOARD_CJTAG_TMSC_PIN              PROBER_JTAG_TMS_PIN
#define PROBER_BOARD_CJTAG_MAX_CLOCK_HZ HSLINK_CJTAG_MAX_HZ
#define PROBER_BOARD_CJTAG_FREQUENCY_BITMAP_WORD0 HSLINK_CJTAG_CLOCK_BITMAP
#define PROBER_BOARD_CJTAG_TMSC_DIR_MASK (1U << HSLINK_SWDIO_DIR_PIN)
#define PROBER_BOARD_CJTAG_TMSC_DRIVE hslink_swdio_drive
#define PROBER_BOARD_CJTAG_DMI_BURST hslink_dmi_burst
#define PROBER_BOARD_CJTAG_PACED_WORD_SCAN hslink_cjtag_paced_word_locked
#define PROBEX_PACED_SLOT_BYTES 3072U
#include "../hslink_pro_v121/board_io.h"
#include "../hslink_pro_v121/scan.h"

#endif
