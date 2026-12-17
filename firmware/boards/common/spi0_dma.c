/* SPDX-License-Identifier: BSD-3-Clause */
#include "spi0_dma.h"

#include "board.h"
#include "hpm_dmav2_drv.h"
#include "hpm_dmamux_drv.h"
#include "hpm_gpio_drv.h"
#include "hpm_gpiom_drv.h"
#include "hpm_spi_drv.h"
#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
#include "board_io.h"
#endif
#include "fgpio/fgpio_internal.h"
#include "probex_layout.h"
#include "probex_pal.h"
#include "probex_usb.h"
#include "probex_watchdog.h"

#define SPI0_RX_CHANNEL 2U
#define SPI0_TX_CHANNEL 3U
#define SPI0_CS_PIN     4U   /* J5.13 */
#define SPI0_CS_GUARD_PERIODS 2U
#define SPI0_CFG_PIN    31U  /* J3.11 */

_Static_assert(SPI0_RX_CHANNEL != PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL &&
               SPI0_RX_CHANNEL != PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL &&
               SPI0_TX_CHANNEL != PROBER_BOARD_CDC_UART_RX_DMA_CHANNEL &&
               SPI0_TX_CHANNEL != PROBER_BOARD_CDC_UART_TX_DMA_CHANNEL,
               "SPI DMA channels must be separate from CDC");

typedef struct {
    SPI_Type *spi;
    clock_name_t clock;
    uint8_t rx, tx, rx_request, tx_request;
    uint8_t port, assign_port, cs, lanes;
    uint16_t cs_pad, pads[5];
    uint32_t mux[5];
} spi_wiring_t;

static const spi_wiring_t s_wiring[] = {
#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
    /* Logical instance 0. TMS is software CS on port A, data is on port B.
     * The TDI/TDO translators only support single-lane SPI. */
    {
        .spi = HPM_SPI2, .clock = clock_spi2,
        .rx = SPI0_RX_CHANNEL, .tx = SPI0_TX_CHANNEL,
        .rx_request = HPM_DMA_SRC_SPI2_RX, .tx_request = HPM_DMA_SRC_SPI2_TX,
        .port = PROBER_JTAG_TMS_PORT, .cs = PROBER_JTAG_TMS_PIN, .lanes = 1U,
        .pads = { PROBER_JTAG_TCK_PAD, PROBER_JTAG_TDI_PAD, PROBER_JTAG_TDO_PAD },
        .mux = { IOC_PB11_FUNC_CTL_SPI2_SCLK | IOC_PAD_FUNC_CTL_LOOP_BACK_MASK,
                 IOC_PB13_FUNC_CTL_SPI2_MOSI, IOC_PB12_FUNC_CTL_SPI2_MISO },
    },
#else
    {
        .spi = HPM_SPI0, .clock = clock_spi0,
        .rx = SPI0_RX_CHANNEL, .tx = SPI0_TX_CHANNEL,
        .rx_request = HPM_DMA_SRC_SPI0_RX, .tx_request = HPM_DMA_SRC_SPI0_TX,
        .port = GPIO_DI_GPIOA, .assign_port = GPIOM_ASSIGN_GPIOA, .cs = SPI0_CS_PIN, .lanes = 2U,
        .cs_pad = IOC_PAD_PA04, .pads = { IOC_PAD_PA05, IOC_PAD_PA07, IOC_PAD_PA06 },
        .mux = { IOC_PA05_FUNC_CTL_SPI0_SCLK, IOC_PA07_FUNC_CTL_SPI0_MOSI, IOC_PA06_FUNC_CTL_SPI0_MISO },
    },
#ifdef PROBEX_EVK_EXTERNAL_QSPI
    {
        .spi = HPM_SPI2, .clock = clock_spi2,
        .rx = 4U, .tx = 5U, .rx_request = HPM_DMA_SRC_SPI2_RX, .tx_request = HPM_DMA_SRC_SPI2_TX,
        .port = GPIO_DI_GPIOB, .assign_port = GPIOM_ASSIGN_GPIOB, .cs = 10U, .lanes = 4U,
        .cs_pad = IOC_PAD_PB10, .pads = { IOC_PAD_PB11, IOC_PAD_PB13, IOC_PAD_PB12, IOC_PAD_PB14, IOC_PAD_PB15 },
        .mux = { IOC_PB11_FUNC_CTL_SPI2_SCLK, IOC_PB13_FUNC_CTL_SPI2_MOSI, IOC_PB12_FUNC_CTL_SPI2_MISO,
                 IOC_PB14_FUNC_CTL_SPI2_DAT2, IOC_PB15_FUNC_CTL_SPI2_DAT3 },
    },
#endif
#endif
};

#define SPI_COUNT (sizeof(s_wiring) / sizeof(s_wiring[0]))

static struct {
    volatile uint32_t clock_hz;
    volatile bool selected;
    uint8_t mode;
    uint32_t cs_guard_cycles;
    uint32_t cycles_per_ms;
    uint32_t cycles_per_byte;
} s_bus[SPI_COUNT];

uint8_t probex_spi_count(void)
{
    return SPI_COUNT;
}

uint16_t probex_spi_rx_limit(void)
{
    /* DMA writes directly into the reply. */
    return PROBER_MAX_WIRE_PAYLOAD;
}

uint8_t probex_spi_lane_mask(uint8_t id)
{
    return s_wiring[id].lanes == 4U ? 0x07U : (s_wiring[id].lanes == 2U ? 0x03U : 0x01U);
}

uint32_t probex_spi_clock_hz(uint8_t id)
{
    return s_bus[id].clock_hz;
}

uint8_t probex_spi_mode(uint8_t id)
{
    return s_bus[id].mode;
}

bool probex_spi_selected(uint8_t id)
{
    return s_bus[id].selected;
}

static inline void spi_select(uint8_t id, bool selected)
{
    gpio_write_pin(HPM_FGPIO, s_wiring[id].port, s_wiring[id].cs, !selected);
    s_bus[id].selected = selected;
}

static void evk_spi_disable_dma(uint8_t id)
{
    spi_disable_tx_dma(s_wiring[id].spi);
    spi_disable_rx_dma(s_wiring[id].spi);
    dma_disable_channel(HPM_HDMA, s_wiring[id].tx);
    dma_disable_channel(HPM_HDMA, s_wiring[id].rx);
}

PROBER_DEBUG_RAMFUNC
void probex_spi_close(uint8_t id)
{
    const uint32_t irq = probex_pal_usb_irq_lock();
    if (s_bus[id].clock_hz != 0U) {
        /* Some targets repurpose the SPI pads as user I/O as soon as CS rises. */
        spi_select(id, false);
        const spi_wiring_t *pins = &s_wiring[id];
#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
        /* Keep CS high until SCLK and MOSI have returned to parked GPIO. */
        probex_board_debug_pins_park();
        for (unsigned i = 0U; i < 3U; ++i)
            HPM_IOC->PAD[pins->pads[i]].FUNC_CTL = IOC_PAD_FUNC_CTL_ALT_SELECT_SET(0);
        hslink_debug_release();
#else
        gpio_set_pin_input(HPM_FGPIO, pins->port, pins->cs);
        HPM_IOC->PAD[pins->cs_pad].PAD_CTL = IOC_PAD_PAD_CTL_HYS_SET(1);
        for (uint8_t pin = 0U; pin <= pins->lanes; ++pin) {
            HPM_IOC->PAD[pins->pads[pin]].FUNC_CTL = 0U; /* ALT0 GPIO input. */
            HPM_IOC->PAD[pins->pads[pin]].PAD_CTL = IOC_PAD_PAD_CTL_HYS_SET(1);
        }
        if (id == 0U)
            gpio_set_pin_input(HPM_FGPIO, GPIO_DI_GPIOA, SPI0_CFG_PIN);
#endif
        evk_spi_disable_dma(id);
        s_wiring[id].spi->CTRL |= spi_reset_all;
        s_bus[id].clock_hz = 0U;
        s_bus[id].mode = 0U;
    }
    probex_pal_usb_irq_unlock(irq);
}

PROBER_DEBUG_RAMFUNC
void probex_spi_close_all(void)
{
    for (uint8_t id = 0U; id < SPI_COUNT; ++id)
        probex_spi_close(id);
}

probex_status_t probex_spi_open(uint8_t id, uint32_t requested_hz, uint8_t mode)
{
    if (requested_hz < PROBEX_SPI_MIN_HZ || requested_hz > PROBEX_SPI_MAX_HZ || mode > 3U)
        return PROBER_STATUS_INVALID_ARGUMENT;

    /* The SPI peripheral clock itself is rated for 80 MHz. Set it at or
     * below the requested wire rate when the SYSCTL divider can reach it. */
    const uint32_t pll_hz = clock_get_frequency(clk_pll1clk0);
    const uint32_t top_div = (pll_hz + requested_hz - 1U) / requested_hz;
    const bool use_pll = top_div >= 1U && top_div <= 256U;
    clock_add_to_group(s_wiring[id].clock, 0U);
    if (clock_set_source_divider(s_wiring[id].clock, use_pll ? clk_src_pll1_clk0 : clk_src_osc24m,
                                 use_pll ? top_div : 1U) != status_success)
        return PROBER_STATUS_IO_FAULT;
    const uint32_t source_hz = clock_get_frequency(s_wiring[id].clock);
    const uint32_t divisor = source_hz <= requested_hz ? 1U :
        2U * ((source_hz + 2U * requested_hz - 1U) / (2U * requested_hz));
    if (source_hz == 0U || source_hz > PROBEX_SPI_MAX_HZ || divisor > 510U)
        return PROBER_STATUS_UNAVAILABLE;
    const uint32_t actual_hz = source_hz / divisor;
    const uint32_t cpu_hz = clock_get_frequency(clock_cpu0);
    const uint64_t guard_cycles = (uint64_t)SPI0_CS_GUARD_PERIODS * cpu_hz;
    const uint32_t cs_guard_cycles = (uint32_t)((guard_cycles + actual_hz - 1U) / actual_hz);

    spi_format_config_t format;
    spi_master_get_default_format_config(&format);
    format.common_config.data_len_in_bits = 8U;
    format.common_config.data_merge = false;
    format.common_config.cpol = mode & 2U ? spi_sclk_high_idle : spi_sclk_low_idle;
    format.common_config.cpha = mode & 1U ? spi_sclk_sampling_even_clk_edges : spi_sclk_sampling_odd_clk_edges;

    uint32_t irq = probex_pal_usb_irq_lock();
    if (probex_usb_protocol_reset_pending()) {
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_CANCELLED;
    }
    if (id == 0U && g_fgpio_debug_owner != fgpio_debug_idle) {
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_RESOURCE_CONFLICT;
    }
    s_wiring[id].spi->CTRL |= spi_reset_all;
    if (spi_poll_reset_complete(s_wiring[id].spi, spi_reset_all, 4096U) != status_success) {
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_IO_FAULT;
    }
    spi_format_init(s_wiring[id].spi, &format);
    spi_master_set_sclk_div(s_wiring[id].spi, divisor == 1U ? 0xffU : (uint8_t)(divisor / 2U - 1U));
    spi_set_rx_fifo_threshold(s_wiring[id].spi, 1U);
    spi_enable_interrupt(s_wiring[id].spi, spi_end_int); /* Polled without a PLIC interrupt. */
    spi_set_tx_fifo_threshold(s_wiring[id].spi, spi_get_tx_fifo_size(s_wiring[id].spi) / 2U);
    dmamux_config(HPM_DMAMUX, DMA_SOC_CHN_TO_DMAMUX_CHN(HPM_HDMA, s_wiring[id].rx),
                  s_wiring[id].rx_request, true);
    dmamux_config(HPM_DMAMUX, DMA_SOC_CHN_TO_DMAMUX_CHN(HPM_HDMA, s_wiring[id].tx),
                  s_wiring[id].tx_request, true);

    const spi_wiring_t *pins = &s_wiring[id];
    if (pins->lanes == 4U) {
        /* The RX channel always reads this SPI data register without chaining. */
        const uint8_t channel = pins->rx;
        HPM_HDMA->CHCTRL[channel].SRCADDR = (uint32_t)&pins->spi->DATA;
        HPM_HDMA->CHCTRL[channel].LLPOINTER = 0U;
        HPM_HDMA->CHCTRL[channel].CHANREQCTRL =
            DMAV2_CHCTRL_CHANREQCTRL_SRCREQSEL_SET(channel) | DMAV2_CHCTRL_CHANREQCTRL_DSTREQSEL_SET(channel);
    }
#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
    probex_pal_usb_irq_unlock(irq);
    /* Acquire with TMS high and let the level translator settle before muxing. */
    if (!hslink_debug_pins_acquire(true)) {
        hslink_debug_release();
        return probex_usb_protocol_reset_pending() ? PROBER_STATUS_CANCELLED : PROBER_STATUS_SAFETY_INTERLOCK;
    }
    irq = probex_pal_usb_irq_lock();
    if (probex_usb_protocol_reset_pending() || !hslink_debug_active()) {
        hslink_debug_release();
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_CANCELLED;
    }
    spi_select(id, false);
    for (unsigned i = 0U; i < 3U; ++i)
        HPM_IOC->PAD[pins->pads[i]].FUNC_CTL = pins->mux[i];
#else
    gpiom_set_pin_controller(HPM_GPIOM, pins->assign_port, pins->cs, gpiom_core0_fast);
    HPM_IOC->PAD[pins->cs_pad].FUNC_CTL = 0U;
    HPM_IOC->PAD[pins->cs_pad].PAD_CTL = PROBER_BOARD_JTAG_TMS_TDI_PAD_CTL_ACTIVE;
    spi_select(id, false);
    gpio_set_pin_output(HPM_FGPIO, pins->port, pins->cs);
    for (uint8_t pin = 0U; pin <= pins->lanes; ++pin) {
        const uint16_t pad = pins->pads[pin];
        const uint8_t gpio = id == 0U ? pad - IOC_PAD_PA00 : pad - IOC_PAD_PB00;
        gpiom_set_pin_controller(HPM_GPIOM, pins->assign_port, gpio, gpiom_core0_fast);
        gpio_set_pin_input(HPM_FGPIO, pins->port, gpio);
        HPM_IOC->PAD[pad].PAD_CTL = pin == 0U ? PROBER_BOARD_JTAG_TCK_PAD_CTL_ACTIVE :
            (PROBER_BOARD_JTAG_TDO_PAD_CTL | IOC_PAD_PAD_CTL_DS_SET(PROBER_BOARD_JTAG_OUTPUT_DRIVE_STRENGTH));
        /* Keep input sampling enabled on the dedicated QSPI pads. */
        const bool force_input = pin == 0U || pins->lanes == 4U;
        HPM_IOC->PAD[pad].FUNC_CTL = pins->mux[pin] | (force_input ? IOC_PAD_FUNC_CTL_LOOP_BACK_MASK : 0U);
    }
    if (id == 0U) {
        gpiom_set_pin_controller(HPM_GPIOM, GPIOM_ASSIGN_GPIOA, SPI0_CFG_PIN, gpiom_core0_fast);
        gpiom_set_pin_controller(HPM_GPIOM, PROBER_BOARD_SPI_DONE_ASSIGN_PORT,
                                 PROBER_BOARD_SPI_DONE_PIN, gpiom_core0_fast);
        gpio_set_pin_input(HPM_FGPIO, GPIO_DI_GPIOA, SPI0_CFG_PIN);
        gpio_set_pin_input(HPM_FGPIO, PROBER_BOARD_SPI_DONE_PORT, PROBER_BOARD_SPI_DONE_PIN);
        HPM_IOC->PAD[IOC_PAD_PA31].FUNC_CTL = IOC_PA31_FUNC_CTL_GPIO_A_31;
        HPM_IOC->PAD[PROBER_BOARD_SPI_DONE_PAD].FUNC_CTL = 0U;
        HPM_IOC->PAD[IOC_PAD_PA31].PAD_CTL = IOC_PAD_PAD_CTL_OD_SET(1);
        HPM_IOC->PAD[PROBER_BOARD_SPI_DONE_PAD].PAD_CTL = IOC_PAD_PAD_CTL_HYS_SET(1);
    }
#endif
    s_bus[id].mode = mode;
    s_bus[id].cs_guard_cycles = cs_guard_cycles;
    s_bus[id].cycles_per_ms = cpu_hz / 1000U;
    /* Round up once so transfer timeout setup only needs a multiply. */
    s_bus[id].cycles_per_byte = ((uint64_t)cpu_hz * 8U + actual_hz - 1U) / actual_hz;
    s_bus[id].clock_hz = actual_hz;
    probex_pal_usb_irq_unlock(irq);
    return PROBER_STATUS_OK;
}

static inline bool spi_start_packed_rx(const spi_wiring_t *pins, const probex_spi_phases_t *phases,
                                       uint8_t *rx, uint16_t length)
{
    SPI_Type *const spi = pins->spi;
    if (spi_is_active(spi))
        return false;

    /* A completed transfer leaves the FIFOs drained. Failed transfers close
     * the bus, and open resets the controller before it can be used again. */
    const uint8_t channel = pins->rx;
    const uint32_t width = DMA_TRANSFER_WIDTH_WORD;
    HPM_HDMA->CHCTRL[channel].DSTADDR = core_local_mem_to_sys_address(BOARD_RUNNING_CORE, (uint32_t)rx);
    HPM_HDMA->CHCTRL[channel].TRANSIZE = length >> width;
    dma_clear_transfer_status(HPM_HDMA, channel);
    HPM_HDMA->CHCTRL[channel].CTRL = DMAV2_CHCTRL_CTRL_SRCWIDTH_SET(width) |
        DMAV2_CHCTRL_CTRL_DSTWIDTH_SET(width) | DMAV2_CHCTRL_CTRL_SRCADDRCTRL_SET(DMA_ADDRESS_CONTROL_FIXED) |
        DMAV2_CHCTRL_CTRL_SRCMODE_SET(DMA_HANDSHAKE_MODE_HANDSHAKE) | DMA_INTERRUPT_MASK_ALL |
        DMAV2_CHCTRL_CTRL_ENABLE_MASK;

    spi->TRANSCTRL = SPI_TRANSCTRL_CMDEN_MASK | SPI_TRANSCTRL_ADDREN_MASK |
        SPI_TRANSCTRL_ADDRFMT_SET(phases->address_lanes != 1U) | SPI_TRANSCTRL_DUALQUAD_SET(spi_quad_io_mode) |
        SPI_TRANSCTRL_TRANSMODE_SET(phases->dummy_clocks == 0U ? spi_trans_read_only : spi_trans_dummy_read) |
        SPI_TRANSCTRL_DUMMYCNT_SET(phases->dummy_clocks == 0U ? 0U : phases->dummy_clocks / 2U - 1U) |
        SPI_TRANSCTRL_RDTRANCNT_SET(length - 1U);
    spi->RD_TRANS_CNT = length - 1U;
    spi_enable_rx_dma(spi);
    spi->ADDR = phases->address;
    spi->CMD = SPI_CMD_CMD_SET(phases->command);
    return true;
}

static bool spi_arm_dma(uint8_t id, bool receive, uint32_t address, uint16_t length)
{
    dma_handshake_config_t dma;
    dma_default_handshake_config(HPM_HDMA, &dma);
    const uint32_t data = (uint32_t)&s_wiring[id].spi->DATA;
    const uint32_t memory = core_local_mem_to_sys_address(BOARD_RUNNING_CORE, address);
    dma.ch_index = receive ? s_wiring[id].rx : s_wiring[id].tx;
    dma.src = receive ? data : memory;
    dma.dst = receive ? memory : data;
    dma.src_fixed = receive;
    dma.dst_fixed = !receive;
    dma.data_width = DMA_TRANSFER_WIDTH_BYTE;
    dma.size_in_byte = length;
    dma.interrupt_mask = DMA_INTERRUPT_MASK_ALL; /* The CDC UART owns the shared HDMA ISR. */
    return dma_setup_handshake(HPM_HDMA, &dma, true) == status_success;
}

static bool spi_start_dma(uint8_t id, bool duplex, const uint8_t *tx, uint16_t tx_length,
                          uint8_t *rx, uint16_t rx_length, const probex_spi_phases_t *phases)
{
    spi_control_config_t control = {0};
    spi_master_get_default_control_config(&control);
    control.common_config.tx_dma_enable = tx_length != 0U;
    control.common_config.rx_dma_enable = rx_length != 0U;
    if (duplex)
        control.common_config.trans_mode = spi_trans_write_read_together;
    else if (tx_length == 0U)
        control.common_config.trans_mode = spi_trans_read_only;
    else if (rx_length != 0U)
        control.common_config.trans_mode = spi_trans_write_read;
    uint8_t command = 0U;
    uint32_t address = 0U;
    if (phases != NULL) {
        command = phases->command;
        address = phases->address;
        control.master_config.cmd_enable = true;
        control.master_config.addr_enable = phases->address_len != 0U;
        control.master_config.addr_phase_fmt = phases->address_lanes != 1U
            ? spi_address_phase_format_dualquad_io_mode : spi_address_phase_format_single_io_mode;
        control.common_config.data_phase_fmt = phases->data_lanes == 4U ? spi_quad_io_mode :
            (phases->data_lanes == 2U ? spi_dual_io_mode : spi_single_io_mode);
        if (phases->dummy_clocks != 0U) {
            control.common_config.trans_mode = rx_length != 0U ? spi_trans_dummy_read : spi_trans_dummy_write;
            control.common_config.dummy_cnt = phases->dummy_clocks / (8U / phases->data_lanes) - 1U;
        }
    }
    return (rx_length == 0U || spi_arm_dma(id, true, (uint32_t)rx, rx_length)) &&
           (tx_length == 0U || spi_arm_dma(id, false, (uint32_t)tx, tx_length)) &&
           spi_setup_dma_transfer(s_wiring[id].spi, &control, phases != NULL ? &command : NULL,
                                  phases != NULL ? &address : NULL,
                                  tx_length ? tx_length : 1U, rx_length ? rx_length : 1U) == status_success;
}

typedef enum {
    SPI_XFER_IDLE = 0,
    SPI_XFER_BEGIN_GUARD,
    SPI_XFER_DMA,
    SPI_XFER_END_GUARD,
    SPI_XFER_DONE,
} spi_xfer_phase_t;

static struct {
    spi_xfer_phase_t phase;
    probex_status_t status;
    uint8_t id;
    bool duplex;
    bool end;
    bool packed_rx;
    bool phased;
    bool tx_done;
    bool rx_done;
    uint32_t format;
    uint32_t bytes;
    uint32_t started;
    uint32_t budget;
    uint32_t guard_due;
    const uint8_t *tx;
    uint8_t *rx;
    uint16_t tx_length;
    uint16_t rx_length;
    probex_spi_phases_t phases;
} s_transfer;

static bool spi_transfer_running(void)
{
    return s_transfer.phase != SPI_XFER_IDLE && s_transfer.phase != SPI_XFER_DONE;
}

static void spi_prepare_format(void)
{
    if (!s_transfer.phased)
        return;
    const spi_wiring_t *const pins = &s_wiring[s_transfer.id];
    s_transfer.format = pins->spi->TRANSFMT;
    uint32_t phased_format = s_transfer.format;
    if (s_transfer.phases.address_len != 0U) {
        phased_format = (phased_format & ~SPI_TRANSFMT_ADDRLEN_MASK) |
            SPI_TRANSFMT_ADDRLEN_SET(s_transfer.phases.address_len - 1U);
    }
    if (s_transfer.rx_length != 0U && pins->lanes == 2U) {
        for (uint8_t pin = 1U; pin <= pins->lanes; ++pin)
            HPM_IOC->PAD[pins->pads[pin]].FUNC_CTL = pins->mux[pin] | IOC_PAD_FUNC_CTL_LOOP_BACK_MASK;
    }
    if (s_transfer.phases.data_lanes == 4U)
        phased_format |= SPI_TRANSFMT_MOSIBIDIR_MASK;
    if (s_transfer.packed_rx)
        phased_format |= SPI_TRANSFMT_DATAMERGE_MASK;
    pins->spi->TRANSFMT = phased_format;
}

static void spi_restore_format(void)
{
    if (!s_transfer.phased)
        return;
    const spi_wiring_t *const pins = &s_wiring[s_transfer.id];
    pins->spi->TRANSFMT = s_transfer.format;
    if (s_transfer.rx_length != 0U && pins->lanes == 2U) {
        for (uint8_t pin = 1U; pin <= pins->lanes; ++pin)
            HPM_IOC->PAD[pins->pads[pin]].FUNC_CTL = pins->mux[pin];
    }
}

static void spi_transfer_complete(probex_status_t status)
{
    const uint8_t id = s_transfer.id;
    if (status == PROBER_STATUS_OK) {
        const uint32_t irq = probex_pal_usb_irq_lock();
        if (s_transfer.packed_rx) {
            spi_disable_rx_dma(s_wiring[id].spi);
            dma_disable_channel(HPM_HDMA, s_wiring[id].rx);
        } else {
            evk_spi_disable_dma(id);
        }
        spi_restore_format();
        __asm__ volatile("fence iorw, iorw" ::: "memory");
        probex_pal_usb_irq_unlock(irq);
    } else {
        probex_spi_close(id);
    }
    s_transfer.status = status;
    s_transfer.phase = SPI_XFER_DONE;
}

static void spi_start_end_guard(void)
{
    /* Start the hold time after observing wire completion, even if an IRQ
     * interrupted this poll before the final SCLK edge. */
    s_transfer.guard_due = probex_mcycle() + s_bus[s_transfer.id].cs_guard_cycles;
    s_transfer.phase = SPI_XFER_END_GUARD;
}

static void spi_transfer_begin_data(void)
{
    if (s_transfer.bytes == 0U) {
        if (s_transfer.end) {
            spi_start_end_guard();
        } else {
            spi_transfer_complete(PROBER_STATUS_OK);
        }
        return;
    }

    const uint32_t irq = probex_pal_usb_irq_lock();
    const uint8_t id = s_transfer.id;
    const spi_wiring_t *const pins = &s_wiring[id];
    if (probex_usb_protocol_reset_pending() || s_bus[id].clock_hz == 0U) {
        probex_pal_usb_irq_unlock(irq);
        spi_transfer_complete(PROBER_STATUS_CANCELLED);
        return;
    }
    spi_clear_interrupt_status(pins->spi, spi_end_int);
    const bool started = s_transfer.packed_rx ?
        spi_start_packed_rx(pins, &s_transfer.phases, s_transfer.rx, s_transfer.rx_length) :
        spi_start_dma(id, s_transfer.duplex, s_transfer.tx, s_transfer.tx_length,
                      s_transfer.rx, s_transfer.rx_length, s_transfer.phased ? &s_transfer.phases : NULL);
    probex_pal_usb_irq_unlock(irq);
    if (!started) {
        spi_transfer_complete(PROBER_STATUS_IO_FAULT);
        return;
    }
    s_transfer.tx_done = s_transfer.tx_length == 0U;
    s_transfer.rx_done = s_transfer.rx_length == 0U;
    s_transfer.phase = SPI_XFER_DMA;
}

static probex_status_t spi_transfer_start_internal(uint8_t id, bool begin, bool end, bool duplex,
                                                   const uint8_t *tx, uint16_t tx_length,
                                                   uint8_t *rx, uint16_t rx_length,
                                                   const probex_spi_phases_t *phases)
{
    if (id >= SPI_COUNT)
        return PROBER_STATUS_INVALID_ARGUMENT;
    if (s_transfer.phase != SPI_XFER_IDLE)
        return PROBER_STATUS_BUSY;
    if (probex_usb_protocol_reset_pending() || s_bus[id].clock_hz == 0U)
        return PROBER_STATUS_CANCELLED;
#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
    if (!hslink_debug_check_voltage()) {
        probex_spi_close(id);
        return PROBER_STATUS_SAFETY_INTERLOCK;
    }
#endif
    if (phases != NULL && s_bus[id].selected)
        return PROBER_STATUS_INVALID_STATE;

    s_transfer.id = id;
    s_transfer.duplex = duplex;
    s_transfer.end = end;
    s_transfer.phased = phases != NULL;
    s_transfer.packed_rx = phases != NULL && phases->data_lanes == 4U && tx_length == 0U && rx_length != 0U &&
        (((uintptr_t)rx | rx_length) & 3U) == 0U;
    s_transfer.format = 0U;
    s_transfer.bytes = duplex ? tx_length : (uint32_t)tx_length + rx_length;
    s_transfer.started = probex_mcycle();
    s_transfer.budget = s_transfer.bytes * s_bus[id].cycles_per_byte + 10U * s_bus[id].cycles_per_ms;
    s_transfer.tx = tx;
    s_transfer.rx = rx;
    s_transfer.tx_length = tx_length;
    s_transfer.rx_length = rx_length;
    if (phases != NULL)
        s_transfer.phases = *phases;
    spi_prepare_format();
    if (begin) {
        spi_select(id, true);
        s_transfer.guard_due = probex_mcycle() + s_bus[id].cs_guard_cycles;
        s_transfer.phase = SPI_XFER_BEGIN_GUARD;
    } else {
        spi_transfer_begin_data();
    }
    if (s_transfer.phase == SPI_XFER_DONE && s_transfer.status != PROBER_STATUS_OK) {
        /* A rejected start has no caller waiting to reap it. */
        s_transfer.phase = SPI_XFER_IDLE;
        return s_transfer.status;
    }
    return PROBER_STATUS_OK;
}

probex_status_t probex_spi_transfer_start(uint8_t id, bool begin, bool end, bool duplex,
                                         const uint8_t *tx, uint16_t tx_length,
                                         uint8_t *rx, uint16_t rx_length)
{
    return spi_transfer_start_internal(id, begin, end, duplex, tx, tx_length, rx, rx_length, NULL);
}

void probex_spi_poll(void)
{
    if (!spi_transfer_running())
        return;

    const uint32_t now = probex_mcycle();
    if (now - s_transfer.started >= s_transfer.budget) {
        spi_transfer_complete(PROBER_STATUS_TIMEOUT);
        return;
    }
    if (probex_usb_protocol_reset_pending() || s_bus[s_transfer.id].clock_hz == 0U) {
        spi_transfer_complete(PROBER_STATUS_CANCELLED);
        return;
    }

#ifdef PROBEX_HSLINK_EXTERNAL_SPI2
    if (!hslink_debug_check_voltage()) {
        spi_transfer_complete(PROBER_STATUS_SAFETY_INTERLOCK);
        return;
    }
#endif
    switch (s_transfer.phase) {
    case SPI_XFER_BEGIN_GUARD:
        if ((int32_t)(now - s_transfer.guard_due) >= 0)
            spi_transfer_begin_data();
        break;
    case SPI_XFER_DMA: {
        const uint8_t id = s_transfer.id;
        const uint32_t tx_status = s_transfer.tx_done ? 0U : dma_check_transfer_status(HPM_HDMA, s_wiring[id].tx);
        const uint32_t rx_status = s_transfer.rx_done ? 0U : dma_check_transfer_status(HPM_HDMA, s_wiring[id].rx);
        if ((tx_status | rx_status) & (DMA_CHANNEL_STATUS_ERROR | DMA_CHANNEL_STATUS_ABORT)) {
            spi_transfer_complete(PROBER_STATUS_IO_FAULT);
            break;
        }
        s_transfer.tx_done |= (tx_status & DMA_CHANNEL_STATUS_TC) != 0U;
        s_transfer.rx_done |= (rx_status & DMA_CHANNEL_STATUS_TC) != 0U;
        if (s_transfer.tx_done && s_transfer.rx_done &&
            (spi_get_interrupt_status(s_wiring[id].spi) & spi_end_int) && !spi_is_active(s_wiring[id].spi)) {
            if (s_transfer.end) {
                spi_start_end_guard();
            } else {
                spi_transfer_complete(PROBER_STATUS_OK);
            }
        }
        break;
    }
    case SPI_XFER_END_GUARD:
        if ((int32_t)(now - s_transfer.guard_due) >= 0) {
            spi_select(s_transfer.id, false);
            spi_transfer_complete(PROBER_STATUS_OK);
        }
        break;
    default:
        break;
    }
}

bool probex_spi_transfer_done(probex_status_t *status)
{
    if (s_transfer.phase != SPI_XFER_DONE)
        return false;
    if (status != NULL)
        *status = s_transfer.status;
    return true;
}

void probex_spi_transfer_reap(void)
{
    if (s_transfer.phase == SPI_XFER_DONE)
        s_transfer.phase = SPI_XFER_IDLE;
}

void probex_spi_transfer_cancel(void)
{
    if (s_transfer.phase == SPI_XFER_IDLE)
        return;
    const uint8_t id = s_transfer.id;
    const bool running = spi_transfer_running();
    s_transfer.phase = SPI_XFER_IDLE;
    if (running)
        probex_spi_close(id);
}

static bool spi_valid_phases(uint8_t id, const probex_spi_phases_t *phases, uint16_t length)
{
    if (id >= SPI_COUNT || phases->address_len > PROBEX_SPI_MAX_ADDRESS_BYTES ||
        (phases->address_len == 0U && phases->address_lanes != 1U) ||
        phases->data_lanes > s_wiring[id].lanes ||
        (phases->data_lanes != 1U && phases->data_lanes != 2U && phases->data_lanes != 4U) ||
        (phases->address_lanes != 1U && phases->address_lanes != phases->data_lanes) ||
        length == 0U)
        return false;
    const uint8_t clocks_per_unit = 8U / phases->data_lanes;
    return phases->dummy_clocks % clocks_per_unit == 0U &&
           phases->dummy_clocks / clocks_per_unit <= PROBEX_SPI_MAX_DUMMY_UNITS;
}

PROBER_DEBUG_RAMFUNC
probex_status_t probex_spi_read_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                            uint8_t *rx, uint16_t rx_length)
{
    if (phases == NULL || phases->address_len == 0U || !spi_valid_phases(id, phases, rx_length))
        return PROBER_STATUS_INVALID_ARGUMENT;
    return spi_transfer_start_internal(id, true, true, false, NULL, 0U, rx, rx_length, phases);
}

probex_status_t probex_spi_write_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                             const uint8_t *tx, uint16_t tx_length)
{
    if (phases == NULL || !spi_valid_phases(id, phases, tx_length))
        return PROBER_STATUS_INVALID_ARGUMENT;
    return spi_transfer_start_internal(id, true, true, false, tx, tx_length, NULL, 0U, phases);
}

probex_status_t probex_spi_aux(uint8_t id, bool change, uint8_t drive, uint8_t *done)
{
#ifdef PROBEX_SPI_NO_CONFIG_IO
    (void)id;
    (void)change;
    (void)drive;
    (void)done;
    return PROBER_STATUS_UNAVAILABLE;
#else
    if (id != 0U)
        return PROBER_STATUS_UNAVAILABLE;
    const uint32_t irq = probex_pal_usb_irq_lock();
    if (probex_usb_protocol_reset_pending() || s_bus[id].clock_hz == 0U) {
        probex_pal_usb_irq_unlock(irq);
        return PROBER_STATUS_CANCELLED;
    }
    if (change) {
        if (drive != 0U) {
            gpio_set_pin_input(HPM_FGPIO, GPIO_DI_GPIOA, SPI0_CFG_PIN);
        } else {
            gpio_write_pin(HPM_FGPIO, GPIO_DO_GPIOA, SPI0_CFG_PIN, 0U);
            gpio_set_pin_output(HPM_FGPIO, GPIO_DO_GPIOA, SPI0_CFG_PIN);
        }
    }
    *done = gpio_read_pin(HPM_FGPIO, PROBER_BOARD_SPI_DONE_PORT, PROBER_BOARD_SPI_DONE_PIN);
    probex_pal_usb_irq_unlock(irq);
    return PROBER_STATUS_OK;
#endif
}
