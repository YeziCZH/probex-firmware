# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
"""Check the generated UF2 blocks against the linked application partition."""

from pathlib import Path
from struct import unpack_from
import sys

image, binary = (Path(path).read_bytes() for path in sys.argv[1:3])
start, capacity, family = (int(value, 0) for value in sys.argv[3:])
payload_size = 256
block_size = 512
block_count = (len(binary) + payload_size - 1) // payload_size
if not block_count or len(image) != block_count * block_size:
    sys.exit("UF2 block count does not match the linked application")
if block_count * payload_size > capacity:
    sys.exit("UF2 payload exceeds the application partition")

for block_no in range(block_count):
    payload_offset = block_no * payload_size
    block = image[block_no * block_size:(block_no + 1) * block_size]
    expected = (0x0A324655, 0x9E5D5157, 0x2000, start + payload_offset,
                payload_size, block_no, block_count, family)
    if unpack_from("<8I", block) != expected or unpack_from("<I", block, 508) != (0x0AB16F30,):
        sys.exit(f"Invalid UF2 header or destination at block {block_no}")
    payload = binary[payload_offset:payload_offset + payload_size]
    if block[32:32 + payload_size] != payload.ljust(payload_size, b"\0"):
        sys.exit(f"UF2 payload differs from the linked binary at block {block_no}")
