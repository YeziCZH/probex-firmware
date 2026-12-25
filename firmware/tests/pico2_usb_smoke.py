#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Run against one idle ProbeX Pico 2. HELLO starts a fresh debug session."""
import argparse
import random
import struct
import time

import usb.core
import usb.util

SCAN_MHZ = (*range(1, 13), 15, 20, 25, 30)
HEADER = struct.Struct("<BBHHBB")


def request(dev, tag, opcode, body=b"", status=0, tunnel=0):
    packet = HEADER.pack(tunnel, 0, tag, len(body), opcode, 0) + body
    if dev.write(0x02, packet, timeout=1500) != len(packet):
        raise RuntimeError("short OUT transfer")
    reply = bytes(dev.read(0x81, 8192, timeout=1500))
    expected = (tunnel, 5 if status else 1, tag, len(reply) - HEADER.size, opcode, status)
    if HEADER.unpack_from(reply) != expected:
        raise RuntimeError(f"unexpected response for tag {tag}: {reply.hex()}")
    return reply[HEADER.size:]


def smoke(dev):
    hello = request(dev, 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))
    if len(hello) != 13 or hello[0] != 2 or int.from_bytes(hello[9:], "little") != 1000000:
        raise RuntimeError("unexpected protocol version or timer")
    # GET_FIRMWARE_INFO takes no arguments. Intentionally invalid requests
    # must receive LENGTH_MISMATCH even without a terminating OUT short packet.
    for tag, size in enumerate((64, 128, 129), 2):
        request(dev, tag, 0x0B, bytes(size - HEADER.size), status=9)
    # Queue two full-length malformed GET_FIRMWARE_INFO requests before
    # reading either reply. Both must be rejected in order, without losing
    # the next valid header at a packet or ring boundary.
    for tag in (0x101, 0x102):
        packet = HEADER.pack(0, 0, tag, 8180, 0x0B, 0) + bytes(8180)
        if dev.write(0x02, packet, timeout=1500) != len(packet):
            raise RuntimeError("short queued OUT transfer")
    for tag in (0x101, 0x102):
        if bytes(dev.read(0x81, 8192, timeout=1500)) != HEADER.pack(0, 5, tag, 0, 0x0B, 9):
            raise RuntimeError(f"unexpected queued reply for tag {tag}")
    info = request(dev, 5, 0x0B)
    if info[:2] != bytes([1, 7]) or len(info) != 5 + sum(info[2:5]):
        raise RuntimeError("unexpected Pico 2 firmware profile")
    # GET_NATIVE_DEBUG_CAPS works without a target. Check all four RV32
    # transports and all native, run-control and DM inspection actions.
    caps = request(dev, 0x103, 0x2A)
    if len(caps) != 12 or caps[0] != 1:
        raise RuntimeError(f"unexpected native debug capability reply: {caps.hex()}")
    rv_links, rv_actions = struct.unpack_from("<B5xI", caps, 2)
    if (rv_links & 0x33) != 0x33 or (rv_actions & 0xFFFF) != 0xFFFF:
        raise RuntimeError(f"missing Pico 2 RV32 debug capabilities: {caps.hex()}")
    print(dev.serial_number, info[5:5 + info[2]].decode(), "USB smoke passed")


def swd_target(dev):
    """Read the same target's DPIDR across both SWD sampling phases."""
    rates = (100000, 500000, *(mhz * 1000000 for mhz in SCAN_MHZ))
    expected = None
    tag = 6
    try:
        # Exercise both directions across the phase and synchronizer boundaries.
        for hz in rates + rates[::-1]:
            reply = request(dev, tag, 1, struct.pack("<I", hz), tunnel=3)
            tag += 1
            ack, dpidr = struct.unpack("<B3xI", reply)
            if ack != 1 or not dpidr & 1 or dpidr == 0xFFFFFFFF or expected not in (None, dpidr):
                raise RuntimeError(f"SWD at {hz} Hz returned ACK {ack}, DPIDR {dpidr:#010x}")
            expected = dpidr
        print(f"SWD DPIDR {expected:#010x} passed {len(rates)} rates in both directions")
    finally:
        request(dev, tag + 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


def f103_jtag(dev):
    """Check the two-TAP STM32F103ZE chain and an AP read across all rates."""
    rates = (100000, 500000, *(mhz * 1000000 for mhz in SCAN_MHZ))
    tag = 6
    try:
        for hz in rates + rates[::-1]:
            # The Cortex-M3 DAP is followed by a 5-bit boundary-scan TAP.
            ident = request(dev, tag, 6, struct.pack("<IB3x", hz, 5), tunnel=3)
            tag += 1
            body = struct.pack("<IIHBB", hz, 0xE000ED00, 1, 0, 0)
            cpuid = request(dev, tag, 3, body, tunnel=3)
            tag += 1
            if ident != struct.pack("<I", 0x3BA00477) or cpuid != struct.pack("<I", 0x411FC231):
                raise RuntimeError(f"unexpected STM32F103ZE response at {hz} Hz")
        print(f"JTAG IDCODE and CPUID passed {len(rates)} rates in both directions")
    finally:
        request(dev, tag + 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


def waveform(dev, mode, mhz):
    """Generate repeatable bursts for an external logic analyzer."""
    hz = mhz * 1000000
    tag = 7
    try:
        if mode in ("jtag", "cjtag"):
            request(dev, 6, 0x21, struct.pack("<II", 2 if mode == "cjtag" else 1, hz))
            # OScan1 cycles through all four TDI/TMS pairs. JTAG holds TMS high.
            pattern = 0xE4 if mode == "cjtag" else 0xEE
            packet = struct.pack("<BH", 0, 8192) + bytes([pattern]) * 2048
            tunnel, opcode, bits = (5 if mode == "cjtag" else 2), 2, 8192
        else:
            # Eight 64-bit SWJ_OUT records, no target attached.
            record = struct.pack("<BBBQ", 1, 9, 64, 0xAAAAAAAAAAAAAAAA)
            packet = struct.pack("<IBBH", hz, 3, 0, 8) + record * 8
            tunnel, opcode, bits = 3, 11, 512
        start = time.monotonic()
        while time.monotonic() - start < 2:
            reply = request(dev, tag, opcode, packet, tunnel=tunnel)
            tag += 1
            if mode in ("cjtag", "jtag") and (len(reply) != 1026 or reply[:2] != b"\x00\x20"):
                raise RuntimeError("incomplete JTAG scan")
            if mode == "swd" and reply[:4] != b"\x08\x00\xff\xff":
                raise RuntimeError(f"SWJ sequence failed: {reply.hex()}")
        elapsed = time.monotonic() - start
        print(f"{mode} {mhz} MHz, {tag - 7} bursts, "
              f"{(tag - 7) * bits / elapsed / 1e6:.3f} Mbit/s including USB round trips")
    finally:
        request(dev, tag + 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


def wch_unconnected(dev):
    """No target. Check exact clocks, failed discovery and cleanup after every attempt."""
    caps = request(dev, 6, 0x20)
    sub_khz = (100, 125, 200, 250, 300, 400, 500, 600, 700, 750, 800, 900)
    tag = 7
    for kind, name, rates in ((5, "SDI", range(1, 11)),
                              (6, "RVSWD", (1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 15, 18, 20, 25, 30))):
        entry = struct.unpack_from("<BBxx5I", caps, 4 + (kind - 1) * 24)
        mask = 1 + sum(1 << mhz for mhz in rates)
        if entry != (kind, 1, max(rates) * 1000000, mask, 0, 0, 0x1FFE0):
            raise RuntimeError(f"unexpected {name} capabilities {entry}")
        clocks = [khz * 1000 for khz in sub_khz] + [mhz * 1000000 for mhz in rates]
        for hz in clocks + [0, 123456, 31000000]:
            # A disconnected line must never pass CPBR or DMSTATUS discovery.
            expected = 8 if hz in clocks else 2
            reply = request(dev, tag, 0x21, struct.pack("<II", kind, hz), status=expected)
            tag += 1
            if len(reply) != 12 or reply[0] or any(reply[8:]):
                raise RuntimeError(f"{name} still configured after failure at {hz} Hz")
        print(f"{name} passed {len(clocks)} no-target checks and 3 invalid rates")


def wch_batch(dev, sdi=False):
    """Check raw DMSTATUS batches with an attached target."""
    if sdi:
        name, kind, opcode, hz = "SDI", 5, 0x40, 4000000
    else:
        name, kind, opcode, hz = "RVSWD", 6, 0x3F, 30000000
    try:
        request(dev, 6, 0x21, struct.pack("<II", kind, hz))
        # Reject invalid requests before any register access.
        request(dev, 7, opcode, struct.pack("<BBH", 0x11, 0, 0), status=2, tunnel=1)
        request(dev, 8, opcode, struct.pack("<BBH", 0x11, 1, 1), status=9, tunnel=1)
        for tag, count in enumerate((1, 16, 256, 2042, 2044), 9):
            body = struct.pack("<BBH", 0x11, 0, count)
            result = request(dev, tag, opcode, body, tunnel=1)
            done, *values = struct.unpack(f"<H{count}I", result)
            if done != count or any(value & 15 != 2 for value in values):
                raise RuntimeError(f"invalid {name} DMSTATUS batch, {done}/{count}")
        print(f"{name} DMSTATUS batch checks passed")
    finally:
        request(dev, 14, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


def oscan1(dev):
    """Exercise entry, escape, re-entry and partial FIFO groups with no target."""
    tag = 6
    try:
        for hz in (100000, 500000, *(mhz * 1000000 for mhz in SCAN_MHZ)):
            config = request(dev, tag, 0x21, struct.pack("<II", 2, hz))
            tag += 1
            if config[0] != 2 or int.from_bytes(config[8:], "little") != hz:
                raise RuntimeError(f"cJTAG configuration mismatch at {hz} Hz")
            for op, body in ((4, bytes([10])), (5, struct.pack("<H", 9)), (6, struct.pack("<H", 2))):
                request(dev, tag, op, body, tunnel=5)
                tag += 1
            for bits in (1, 7, 8, 9, 15, 16, 17, 31, 32, 33, 41, 63, 64, 65, 32703, 32704):
                packet = struct.pack("<BH", 0, bits) + bytes([0xE4]) * ((bits + 3) // 4)
                reply = request(dev, tag, 2, packet, tunnel=5)
                tag += 1
                if len(reply) != 2 + (bits + 7) // 8 or reply[:2] != struct.pack("<H", bits):
                    raise RuntimeError(f"incomplete OScan1 scan at {hz} Hz, {bits} bits")
                if bits % 8 and reply[-1] >> (bits % 8):
                    raise RuntimeError("nonzero TDO padding")
            print(f"{hz} Hz: OScan1 commands and response lengths passed")
    finally:
        request(dev, tag + 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


def loopback(dev):
    """TDI connected to TDO, no target attached. Verify every returned bit."""
    rng = random.Random(2350)
    tag = 6
    sizes = (1, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 8192, 32703, 32704)
    vectors = []
    for bits in sizes:
        symbols = rng.randbytes((bits + 3) // 4)
        expected = bytearray((bits + 7) // 8)
        for bit in range(bits):
            tdi = (symbols[bit // 4] >> (2 * (bit % 4))) & 1
            expected[bit // 8] |= tdi << (bit % 8)
        vectors.append((struct.pack("<BH", 0, bits) + symbols, struct.pack("<H", bits) + expected))
    try:
        for hz in (100000, 500000, *(mhz * 1000000 for mhz in SCAN_MHZ)):
            config = request(dev, tag, 0x21, struct.pack("<II", 1, hz))
            tag += 1
            if config[0] != 1 or int.from_bytes(config[8:], "little") != hz:
                raise RuntimeError(f"JTAG configuration mismatch at {hz} Hz")
            for packet, expected in vectors:
                data = request(dev, tag, 2, packet, tunnel=2)
                tag += 1
                if data != expected:
                    bits = int.from_bytes(expected[:2], "little")
                    raise RuntimeError(f"TDI/TDO mismatch at {hz} Hz, {bits} bits")
            print(f"{hz} Hz: {sum(sizes)} JTAG loopback bits passed")
    finally:
        request(dev, tag + 1, 1, struct.pack("<BBBH", 2, 2, 0, 8180))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    tests = parser.add_mutually_exclusive_group()
    tests.add_argument("--wave", choices=["swd", "jtag", "cjtag"], help="two seconds of clock bursts, no target")
    parser.add_argument("--mhz", type=int, choices=SCAN_MHZ, default=10)
    tests.add_argument("--loopback", action="store_true",
                        help="requires GP2 wired to GP5 with no target connected")
    tests.add_argument("--oscan1", action="store_true", help="cJTAG command checks without a target")
    tests.add_argument("--f103-jtag", action="store_true",
                       help="check STM32F103ZE JTAG IDCODE and CPUID at all rates")
    tests.add_argument("--swd-target", action="store_true",
                       help="read DPIDR from an attached SWD target at 100 kHz through 30 MHz and back")
    tests.add_argument("--sdi-batch", action="store_true",
                       help="read DMSTATUS batches from a 4 MHz SDI target")
    tests.add_argument("--rvswd-batch", action="store_true",
                       help="read DMSTATUS batches from a 30 MHz RVSWD target")
    tests.add_argument("--wch-unconnected", action="store_true",
                       help="attempt SDI and RVSWD discovery, requires disconnected target")
    args = parser.parse_args()
    probes = [d for d in usb.core.find(find_all=True, idVendor=0x34B7, idProduct=0x8003)
              if d.product == "ProbeX Pico 2" and (d.serial_number or "").startswith("PXP2-")]
    if len(probes) != 1:
        raise SystemExit(f"Expected one ProbeX Pico 2, found {len(probes)}")
    device = probes[0]
    try:
        usb.util.claim_interface(device, 0)
        smoke(device)
        if args.loopback:
            loopback(device)
        elif args.f103_jtag:
            f103_jtag(device)
        elif args.swd_target:
            swd_target(device)
        elif args.rvswd_batch or args.sdi_batch:
            wch_batch(device, args.sdi_batch)
        elif args.wch_unconnected:
            wch_unconnected(device)
        elif args.oscan1:
            oscan1(device)
        elif args.wave:
            waveform(device, args.wave, args.mhz)
    finally:
        usb.util.dispose_resources(device)
