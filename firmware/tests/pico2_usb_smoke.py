#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Run against one idle ProbeX Pico 2. HELLO starts a fresh debug session."""
import struct
import usb.core
import usb.util

HEADER = struct.Struct("<BBHHBB")


def control(dev, tag, opcode, body=b"", status=0):
    packet = HEADER.pack(0, 0, tag, len(body), opcode, 0) + body
    if dev.write(0x02, packet, timeout=1500) != len(packet):
        raise RuntimeError("short OUT transfer")
    reply = bytes(dev.read(0x81, 8192, timeout=1500))
    expected = (0, 5 if status else 1, tag, len(reply) - HEADER.size, opcode, status)
    if HEADER.unpack_from(reply) != expected:
        raise RuntimeError(f"unexpected response for tag {tag}: {reply.hex()}")
    return reply[HEADER.size:]


def smoke(dev):
    hello = control(dev, 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))
    if len(hello) != 13 or hello[0] != 2 or int.from_bytes(hello[9:], "little") != 1000000:
        raise RuntimeError("unexpected protocol version or timer")
    # GET_FIRMWARE_INFO takes no arguments. Intentionally invalid requests
    # must receive LENGTH_MISMATCH even without a terminating OUT short packet.
    for tag, size in enumerate((64, 128, 129), 2):
        control(dev, tag, 0x0B, bytes(size - HEADER.size), status=9)
    info = control(dev, 5, 0x0B)
    if info[:2] != bytes([1, 7]) or len(info) != 5 + sum(info[2:5]):
        raise RuntimeError("unexpected Pico 2 firmware profile")
    print(dev.serial_number, info[5:5 + info[2]].decode(), "USB smoke passed")


if __name__ == "__main__":
    probes = [d for d in usb.core.find(find_all=True, idVendor=0x34B7, idProduct=0x8003)
              if d.product == "ProbeX Pico 2" and (d.serial_number or "").startswith("PXP2-")]
    if len(probes) != 1:
        raise SystemExit(f"Expected one ProbeX Pico 2, found {len(probes)}")
    device = probes[0]
    try:
        usb.util.claim_interface(device, 0)
        smoke(device)
    finally:
        usb.util.dispose_resources(device)
