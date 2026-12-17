/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
/** @file port.h @brief Board hooks for the standalone UF2 loader. */
/** @defgroup probex_uf2 UF2 bootloader port
 * @brief Board hooks and the ProbeX software reset handoff.
 */
/** @addtogroup probex_uf2
 * @{ */
#ifndef UF2_BOOT_PORT_H
#define UF2_BOOT_PORT_H

#include <stdbool.h>

/** Sample the OTA input after board GPIO initialization.
 * @return true when the board's debounced OTA input selects the loader.
 */
bool uf2_boot_ota_requested(void);
/** Configure the board's USB controller and PHY for the loader. */
void uf2_boot_init_usb(void);
/** Schedule the application reboot after the last completed UF2 write. */
void uf2_boot_schedule_reboot(void);

#endif
/** @} */
