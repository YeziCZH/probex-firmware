# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
"""Place the SDK's XIP binary at the start of the boot region."""

from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:3])
nor_config_offset, boot_region_size = (int(value, 0) for value in sys.argv[3:])
data = source.read_bytes()

# The SDK binary begins at the NOR configuration section, its first load address.
if int.from_bytes(data[:4], "little") >> 16 != 0xFCF9:
    sys.exit("Expected the HPM NOR configuration at the start of the SDK binary")
if len(data) + nor_config_offset > boot_region_size:
    sys.exit(f"TinyUF2 image overlaps the application at flash offset 0x{boot_region_size:x}")

output.write_bytes(b"\xff" * nor_config_offset + data)
