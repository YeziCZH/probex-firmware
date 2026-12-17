/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef PROBEX_EVK_SPI0_DMA_H
#define PROBEX_EVK_SPI0_DMA_H

#include "probex_protocol.h"

#define PROBEX_SPI_MIN_HZ 50000U
#define PROBEX_SPI_MAX_HZ 80000000U
#define PROBEX_SPI_MAX_ADDRESS_BYTES 4U
#define PROBEX_SPI_MAX_DUMMY_UNITS 4U

typedef struct {
    uint32_t address;
    uint8_t command;
    uint8_t address_lanes;
    uint8_t data_lanes;
    uint8_t address_len;
    uint8_t dummy_clocks;
} probex_spi_phases_t;

uint8_t probex_spi_count(void);
/** Maximum receive size supported by the shared SPI transfer engine.
 * @return Maximum bytes per transfer before applying the host's response limit.
 */
uint16_t probex_spi_rx_limit(void);
uint8_t probex_spi_lane_mask(uint8_t id);
void probex_spi_close_all(void);
probex_status_t probex_spi_open(uint8_t id, uint32_t requested_hz, uint8_t mode);
void probex_spi_close(uint8_t id);
uint32_t probex_spi_clock_hz(uint8_t id);
uint8_t probex_spi_mode(uint8_t id);
bool probex_spi_selected(uint8_t id);
/** Start a non-blocking SPI transfer. Buffers remain owned until the result is reaped.
 * @return PROBER_STATUS_OK if completion must be reaped. A rejected start leaves no new transfer to reap.
 */
probex_status_t probex_spi_transfer_start(uint8_t id, bool begin, bool end, bool duplex,
                                         const uint8_t *tx, uint16_t tx_length,
                                         uint8_t *rx, uint16_t rx_length);
probex_status_t probex_spi_read_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                            uint8_t *rx, uint16_t rx_length);
probex_status_t probex_spi_write_phased_start(uint8_t id, const probex_spi_phases_t *phases,
                                             const uint8_t *tx, uint16_t tx_length);
/** Advance the active transfer by one bounded state-machine step. */
void probex_spi_poll(void);
/** Report whether the active transfer has a terminal result.
 * @param[out] status Terminal transfer status.
 * @return True when the transfer is complete and must be reaped.
 */
bool probex_spi_transfer_done(probex_status_t *status);
/** Release a completed transfer result. */
void probex_spi_transfer_reap(void);
/** Abort and release the active transfer. */
void probex_spi_transfer_cancel(void);
probex_status_t probex_spi_aux(uint8_t id, bool change, uint8_t drive, uint8_t *done);

#endif
