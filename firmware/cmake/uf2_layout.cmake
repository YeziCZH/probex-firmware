# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
set(probex_uf2_flash_base 0x80000000)
set(probex_uf2_family 0x0A4D5048)

# Flash offsets used by the current TinyUF2 and CherryUF2 loaders.
set(probex_uf2_offset_akalink_lite 0x20000)
set(probex_uf2_offset_probex_ob 0x20000)
set(probex_uf2_offset_hslink_pro_v121 0x20000)
set(probex_uf2_offset_hpm5301evklite 0x20000)
set(probex_uf2_offset_hpm5300evk 0x20000)

# Keep the existing ProbeX linker budget on top of the CherryUF2 layout.
set(probex_uf2_capacity_hslink_pro_v121 0xBC000) # 752 KiB
