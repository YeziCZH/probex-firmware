#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Check the assembled Pico 2 scan loops without a target or logic analyzer."""

import json
from pathlib import Path
import subprocess
import sys


def trace(program, words, override=None):
    """Trace clock edges, pin drive and IN timing with a non-stalling FIFO."""
    code = [int(i["hex"], 16) for i in program["instructions"]]
    assert len(code) <= 32 and program["sideset"]["size"] == 1
    top, bottom = program["wrap"], program["wrapTarget"]
    if override:
        top, bottom = (program["publicLabels"][name] for name in override)
    registers = [0] * 5  # PINS, X, Y, NULL, PINDIRS
    if program["name"] == "jtag":
        registers[4] = 3
    t = pc = cursor = 0
    high = program["name"].startswith("wch")
    rises, falls, samples, drive = [], [], [], []
    for _ in range(4096):
        ins = code[pc]
        op, arg, n = ins >> 13, (ins >> 5) & 7, ins & 31
        clk = bool(ins & 0x1000)
        if clk != high:
            (rises if clk else falls).append(t)
            if clk:
                drive.append(registers[0] if registers[4] else None)
            high = clk
        pc = bottom if pc == top else pc + 1
        if op == 0:  # JMP
            if arg in (2, 4):
                reg = arg // 2
                take = registers[reg] != 0
                registers[reg] = (registers[reg] - 1) & 0xffffffff
            else:
                assert arg in (0, 1, 3)
                take = not arg or not registers[(arg + 1) // 2]
            if take:
                pc = n
        elif op == 2:  # IN PINS, 1
            assert (arg, n) == (0, 1)
            samples.append(t)
        elif op == 3:  # OUT with right-shift and 32-bit autopull
            width = n or 32
            word, bit = divmod(cursor, 32)
            registers[arg] = (words[word] >> bit) & ((1 << width) - 1)
            cursor += min(width, 32 - bit)
        elif op == 7:
            registers[arg] = n
        else:
            assert op == 4 or ins & 0xe0ff == 0xa042  # PUSH/PULL or NOP
        t += 1 + ((ins >> 8) & 15)
        if pc == 0:
            assert cursor == 32 * len(words)
            return rises, falls, samples, drive
    raise AssertionError("scan did not return to header")


def check_scan(program, period, delay, override=None):
    oscan = program["name"].startswith("oscan1")
    slots = 3 if oscan else 1
    for count in (1, 2, 15, 16, 17, 41, 48, 49, 64, 257):
        words = [(count - 1) << 16 | (count & 15)] + [0xe14b8d36] * ((count + 15) // 16)
        rises, _, samples, drive = trace(program, words, override)
        assert len(rises) == slots * count
        assert all(b - a == period for a, b in zip(rises, rises[1:]))
        assert samples == [r + delay for r in rises[slots-1::slots]]
        for i in range(count):
            pair = words[1 + i // 16] >> (2 * (i % 16))
            if oscan:
                assert drive[i*3:i*3+3] == [pair & 1, (pair >> 1) & 1, None]
            else:
                assert drive[i] == pair & 3


def check_swd(program, delay, override=None):
    for count in range(1, 65):
        for output in (False, True):
            header = (count - 1) << 16 | ((count & 31) << 1) | output
            words = [header] + [0xe14b8d36] * ((count + 31) // 32)
            rises, _, samples, drive = trace(program, words, override)
            assert len(rises) == count
            assert all(b - a == 4 for a, b in zip(rises, rises[1:]))
            assert samples == [r + delay for r in rises]
            assert drive == [((words[1] >> (i % 32)) & 1) if output else None for i in range(count)]


def check_rv(program, period, delay):
    for write, handoff in ((False, 1), (False, None), (True, 1)):
        for narrow in (False, True):
            # Six phases, with the three-word payload straddling two autopulls.
            phases = [[1, 0, 1, 1, 0, 1, 0, int(write), int(write)], [None]*3,
                      [0, handoff], [0, 1]*16 + [0] if write else [None]*33,
                      [None]*3, [1, 1, 0]]
            words, expected, offsets = [], [], []
            for i, slots in enumerate(phases):
                short = narrow and (i == 4 or (i == 3 and not write))
                wait = [0, 5, 5, 5, 29, 0][i]
                v = len(slots) | (wait << 6) | (short << 13)
                for j, value in enumerate(slots):
                    if value is not None:
                        v |= (value | 2) << (11 if j == 0 else 12 + 2*j)
                    offsets.append(delay * (2 if short else 1))
                expected.extend(slots)
                words.extend((v >> (32*k)) & 0xffffffff for k in range(3 if i == 3 else 1))
            rises, falls, samples, drive = trace(program, words + [0])
            assert len(rises) == len(falls) == len(samples) == 53
            assert drive == expected
            assert samples == [r + d for r, d in zip(rises, offsets)]
            for i in range(1, 53):
                if i in (9, 12, 14, 47, 50):
                    if i != 50:
                        assert rises[i] - falls[i] >= period * (45 if i == 47 else 9)
                else:
                    assert rises[i] - rises[i-1] == period, (i, rises[i] - rises[i-1], narrow, write)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        raise SystemExit("usage: python3 pico2_pio_sampling_test.py /path/to/pioasm (assertions required)")
    source = Path(__file__).resolve().parents[1] / "boards/pico2/scan.pio"
    data = subprocess.check_output([sys.argv[1], "-o", "json", source])
    programs = {p["name"]: p for p in json.loads(data)["programs"]}
    check_swd(programs["swd"], 0, ("count", "early"))
    check_swd(programs["swd"], 1)
    check_scan(programs["jtag"], 4, 1)
    check_scan(programs["jtag"], 5, 2, ("count", "late"))
    check_scan(programs["oscan1"], 4, 0, ("release", "early"))
    check_scan(programs["oscan1"], 4, 1)
    check_scan(programs["oscan1_late"], 5, 2)
    check_rv(programs["wch_rvswd_early"], 4, 0)
    check_rv(programs["wch_rvswd"], 4, 1)
    check_rv(programs["wch_rvswd_late"], 5, 2)
    print("SWD, JTAG, OScan1 and RVSWD sampling, clock periods and direction checks passed")
