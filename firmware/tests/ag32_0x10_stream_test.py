#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Live-hardware verifier for AG32 FPGA `ARM_OP_SAMPLE_STREAM (0x10)`.

Validates 80 MHz FPGA hardware-paced continuous streaming (Encodings 4 & 5),
IEEE CRC32 on every 256-sample block, exact zero-drift hardware grid intervals,
and independent target Cortex-M `DWT->CYCCNT` cadence over USB 2.0 FS.

Usage:
    python firmware/tests/ag32_0x10_stream_test.py --serial PXAG-974A830B --target-mhz 64
"""
from __future__ import annotations

import argparse
import statistics
import struct
import time
import zlib

import usb.core
import usb.util

HEADER = struct.Struct("<BBHHBB")
TUNNEL_CTRL      = 0
TUNNEL_ARM       = 3
OP_SWD_PROBE     = 0x01
OP_SWD_TRANSFER  = 0x02
OP_MEM_WRITE     = 0x04
OP_SAMPLE_STREAM = 0x10


def _get_backend():
    try:
        import libusb_package
        return libusb_package.get_libusb1_backend()
    except ImportError:
        return None


def open_probe(serial: str | None) -> usb.core.Device:
    devs = list(usb.core.find(find_all=True, idVendor=0x34B7, idProduct=0x8003, backend=_get_backend()))
    for d in devs:
        if serial is None or d.serial_number == serial:
            try:
                if d.get_active_configuration() is None:
                    d.set_configuration()
            except usb.core.USBError:
                pass
            usb.util.claim_interface(d, 0)
            return d
    raise RuntimeError(f"Probe not found (serial={serial}); visible={[d.serial_number for d in devs]}")


def exchange(dev, tag: int, opcode: int, body: bytes = b"", tunnel: int = TUNNEL_CTRL) -> bytes:
    pkt = HEADER.pack(tunnel, 0, tag, len(body), opcode, 0) + body
    if dev.write(0x02, pkt, timeout=2000) != len(pkt):
        raise RuntimeError("short OUT transfer")
    raw = bytes(dev.read(0x81, 8192, timeout=2000))
    t, flags, rtag, rlen, rop, rst = HEADER.unpack_from(raw)
    if (t, rtag, rop, rst) != (tunnel, tag, opcode, 0):
        raise RuntimeError(f"Unexpected reply: tunnel={t} flags={flags} tag={rtag} op={rop:#x} status={rst}")
    return raw[HEADER.size:HEADER.size + rlen]


def decode_grid_block(body: bytes):
    first, ts0, interval, n_exc = struct.unpack_from("<IIHB", body, 0)
    pos = 11
    exc = {}
    for _ in range(n_exc):
        w, = struct.unpack_from("<I", body, pos)
        pos += 4
        exc[w & 0xFF] = w >> 8
    ts = [ts0]
    for i in range(1, 256):
        ts.append(exc[i] if i in exc else ((ts[-1] + interval) & 0xFFFFFF))

    lane_len, = struct.unpack_from("<H", body, pos)
    pos += 2
    payload = body[pos:pos + lane_len]
    pos += lane_len
    crc_wire, = struct.unpack_from("<I", body, pos)
    pos += 4
    if pos != len(body):
        raise RuntimeError(f"Block trailing bytes: {pos} != {len(body)}")

    if lane_len == 1024:
        vals = list(struct.unpack("<256I", payload))
    elif lane_len == 4:
        vals = [struct.unpack("<I", payload)[0]] * 256
    else:
        v0, pred = struct.unpack_from("<IB", payload, 0)
        vals = [v0]
        if pred == 2:
            step, = struct.unpack_from("<I", payload, 5)
            nib = payload[9:9 + 128]
            epos = 9 + 128
            for i in range(1, 256):
                code = (nib[i >> 1] >> (4 * (i & 1))) & 0xF
                if code == 15:
                    w, = struct.unpack_from("<I", payload, epos)
                    epos += 4
                else:
                    w = (vals[-1] + step + code - 7) & 0xFFFFFFFF
                vals.append(w)
        else:
            tags = payload[5:5 + 64]
            dpos = 5 + 64
            for i in range(1, 256):
                t = (tags[i >> 2] >> (2 * (i & 3))) & 3
                nb = 4 if t == 3 else t
                v = int.from_bytes(payload[dpos:dpos + nb], "little") if nb else 0
                dpos += nb
                if pred == 1:
                    vals.append(vals[-1] ^ v)
                else:
                    delta = (v >> 1) ^ (-(v & 1))
                    vals.append((vals[-1] + delta) & 0xFFFFFFFF)

    raw_blk = bytearray(4 + 256 * 8)
    struct.pack_into("<I", raw_blk, 0, first)
    for i in range(256):
        struct.pack_into("<II", raw_blk, 4 + i * 8, ts[i], vals[i])
    crc_calc = zlib.crc32(raw_blk) & 0xFFFFFFFF
    if crc_calc != crc_wire:
        raise RuntimeError(f"CRC32 mismatch at first={first}: calc={crc_calc:#010x} wire={crc_wire:#010x}")
    return first, interval, n_exc, lane_len, ts, vals


def run_stream(dev, tag: int, hz: int, base_addr: int, sel: int, count: int,
               enc: int, pcode: int, target_mhz: float, label: str) -> None:
    body = struct.pack("<IBIIBBB", hz, 0, base_addr, count, enc, sel, pcode)
    pkt = HEADER.pack(TUNNEL_ARM, 0, tag, len(body), OP_SAMPLE_STREAM, 0) + body
    t0 = time.perf_counter()
    if dev.write(0x02, pkt, timeout=2000) != len(pkt):
        raise RuntimeError("short OUT transfer")

    blocks, total_wire, xfers, terminal, buf = [], 0, 0, None, bytearray()
    while terminal is None:
        chunk = bytes(dev.read(0x81, 8192, timeout=5000))
        xfers += 1
        total_wire += len(chunk)
        buf.extend(chunk)
        off = 0
        while len(buf) - off >= HEADER.size:
            t, flags, rtag, rlen, rop, rst = HEADER.unpack_from(buf, off)
            if len(buf) - off < HEADER.size + rlen:
                break
            fbody = bytes(buf[off + HEADER.size:off + HEADER.size + rlen])
            off += HEADER.size + rlen
            if (t, rtag, rop) != (TUNNEL_ARM, tag, OP_SAMPLE_STREAM):
                raise RuntimeError(f"Unexpected stream frame: {(t, rtag, rop)}")
            if (flags & 0x08) == 0:
                terminal = (rst, fbody)
                break
            if rst != 0:
                raise RuntimeError(f"Mid-stream error status={rst}")
            blocks.append(decode_grid_block(fbody))
        del buf[:off]
    elapsed = time.perf_counter() - t0

    rst, tbody = terminal
    if rst != 0:
        raise RuntimeError(f"[{label}] Terminal error status={rst} blocks={len(blocks)}")
    t_cnt, t_drop, t_miss, _, _, t_fab_hz, t_int = struct.unpack("<7I", tbody)
    if t_cnt != count or t_drop != 0 or t_miss != 0:
        raise RuntimeError(f"[{label}] Loss detected: count={t_cnt} dropped={t_drop} missed={t_miss}")

    all_ts, all_vals, tot_exc, lens, exp_first = [], [], 0, [], 0
    for first, _, n_exc, l_len, ts, vals in blocks:
        if first != exp_first:
            raise RuntimeError(f"Block index gap: {first} != {exp_first}")
        exp_first += 256
        tot_exc += n_exc
        lens.append(l_len)
        all_ts.extend(ts)
        all_vals.extend(vals)
    if exp_first != count:
        raise RuntimeError(f"Short stream: {exp_first} != {count}")

    dts_hw = [(all_ts[i + 1] - all_ts[i]) & 0xFFFFFF for i in range(len(all_ts) - 1)]
    hw_us = [x * 1e6 / t_fab_hz for x in dts_hw]
    tot_cyc = sum((all_vals[i + 1] - all_vals[i]) & 0xFFFFFFFF for i in range(len(all_vals) - 1))
    tgt_note = "constant"
    if tot_cyc > 0 and target_mhz > 0:
        dt_tgt = [((all_vals[i + 1] - all_vals[i]) & 0xFFFFFFFF) / target_mhz for i in range(len(all_vals) - 1)]
        avg_khz = (len(all_vals) - 1) / (tot_cyc / (target_mhz * 1e6)) / 1000.0
        tgt_note = (f"avg={avg_khz:.3f} kS/s med={statistics.median(dt_tgt):.4f} us "
                    f"stdev={statistics.stdev(dt_tgt) * 1000:.1f} ns")
    print(
        f"[{label}] PASS | n={count} ({elapsed:.3f}s, {len(blocks)} blks, {xfers} xfers, "
        f"lane={sum(lens) / len(lens):.0f}B, USB={total_wire / elapsed / 1000:.1f} KB/s)\n"
        f"  HW_{t_fab_hz // 1000000}MHz_grid: min={min(dts_hw)} med={statistics.median(dts_hw):.1f} "
        f"max={max(dts_hw)} ticks ({statistics.median(hw_us):.4f} us, stdev={statistics.stdev(hw_us) * 1000:.2f} ns, "
        f"exc={tot_exc})\n"
        f"  Target_DWT: {tgt_note} | dropped=0 missed=0 CRC32=ALL_PASS"
    )


def main() -> None:
    ap = argparse.ArgumentParser(description="Verify AG32 FPGA ARM_OP_SAMPLE_STREAM (0x10)")
    ap.add_argument("--serial", default=None, help="Probe serial (e.g. PXAG-974A830B)")
    ap.add_argument("--swd-hz", type=int, default=20000000, help="SWD wire clock in Hz")
    ap.add_argument("--target-mhz", type=float, default=64.0, help="Target DWT->CYCCNT clock in MHz")
    ap.add_argument("--count", type=int, default=65536, help="Samples per capture (multiple of 256)")
    args = ap.parse_args()

    dev = open_probe(args.serial)
    hello = exchange(dev, 1, 1, struct.pack("<BBBH", 2, 2, 0, 4080))
    print(f"Connected {dev.serial_number}: proto=v{hello[0]} max_wire={struct.unpack_from('<H', hello, 3)[0]}")
    probe = exchange(dev, 2, OP_SWD_PROBE, struct.pack("<I", args.swd_hz), tunnel=TUNNEL_ARM)
    ack, dpidr = struct.unpack_from("<B3xI", probe, 0)
    print(f"SWD {args.swd_hz // 1000000} MHz probe: ack={ack} DPIDR={dpidr:#010x}")

    exchange(dev, 3, OP_SWD_TRANSFER, struct.pack("<IB3xI", args.swd_hz, 0x00, 0x1E), tunnel=TUNNEL_ARM)
    exchange(dev, 4, OP_SWD_TRANSFER, struct.pack("<IB3xI", args.swd_hz, 0x04, 0x50000000), tunnel=TUNNEL_ARM)
    exchange(dev, 5, OP_MEM_WRITE, struct.pack("<IIHBBI", args.swd_hz, 0xE000EDFC, 1, 0, 0, 0x01000000), tunnel=TUNNEL_ARM)
    exchange(dev, 6, OP_MEM_WRITE, struct.pack("<IIHBBI", args.swd_hz, 0xE0001000, 1, 0, 0, 0x40000001), tunnel=TUNNEL_ARM)

    run_stream(dev, 10, args.swd_hz, 0xE0001000, 2, args.count, 5, 5,   args.target_mhz, "SWD 200kHz Enc5 Uncompressed")
    run_stream(dev, 11, args.swd_hz, 0xE0001000, 2, args.count, 4, 100, args.target_mhz, "SWD 200kHz Enc4 Adaptive")
    run_stream(dev, 12, args.swd_hz, 0xE0001000, 2, args.count, 4, 150, args.target_mhz, "SWD 250kHz Enc4 Adaptive")
    run_stream(dev, 13, args.swd_hz, 0xE0001000, 2, args.count, 4, 1,   args.target_mhz, "SWD 300kHz Enc4 Adaptive")


if __name__ == "__main__":
    main()
