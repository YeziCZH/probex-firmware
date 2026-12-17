/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "uf2.h"
int __real_uf2_write_block(uint32_t block_no, uint8_t *data, WriteState *state);

int __wrap_uf2_write_block(uint32_t block_no, uint8_t *data, WriteState *state)
{
    if (state->aborted)
        return -1;

    const UF2_Block *block = (const UF2_Block *)data;
    const uint32_t app_end = BOARD_FLASH_BASE_ADDRESS + BOARD_FLASH_SIZE;
    const uint32_t sector_size = 4096U;
    if (block->magicStart0 == UF2_MAGIC_START0 && block->magicStart1 == UF2_MAGIC_START1 &&
        block->magicEnd == UF2_MAGIC_END && (block->flags & UF2_FLAG_FAMILYID) != 0U &&
        block->familyID == BOARD_UF2_FAMILY_ID) {
        /* The SDK's page cache accepts one write within a single sector. */
        if (block->targetAddr < BOARD_FLASH_APP_START || block->targetAddr >= app_end ||
            block->payloadSize == 0U || block->payloadSize > sizeof(block->data) ||
            block->payloadSize > app_end - block->targetAddr ||
            block->payloadSize > sector_size - (block->targetAddr % sector_size)) {
            state->aborted = true;
            return -1;
        }
    }
    return __real_uf2_write_block(block_no, data, state);
}
