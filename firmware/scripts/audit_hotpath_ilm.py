#!/usr/bin/env python3
# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
"""Fail a ProbeX OB release when a measured hot path falls back into XIP."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

# The timer ISR changed name in the OB ancestry; accept either spelling while
# requiring that at least one is linked.
HOT_ANY = (
    ("paced_timer0_irq", "jtag_paced_isr"),
)

HOT = (
    "paced_timer_event",
    "jtag_paced_stop",
    "probex_ob_dmi_30",
    "probex_board_cjtag_d25_dmi_25mhz",
    "jtag_paced_poll",
    "paced_capture_set",
    "paced_cjtag_scan",
    "jtag_sample_slice_begin",
    "jtag_paced_stream_ready",
    "jtag_paced_stream_take",
    "probex_hpm_paced_jtag_active",
    "probex_hpm_paced_jtag_voltage_safe",
    "capture_paced_set",
    "capture_paced_window",
    "finish_paced_window",
    "sample_read_words",
    "debug_dmi_sample_contiguous",
    "riscv_dtm_dmi_pipeline_sample_batch",
    "riscv_debug_sample_regions_sba",
)

COLD = (
    "riscv_debug_fence_i",
)

XIP_START = 0x80000000


def _candidate_nm(value: str | None) -> list[str]:
    candidates: list[str] = []
    if value:
        candidates.append(value)

    candidates.extend(
        (
            os.environ.get("PROBEX_NM", ""),
            "riscv32-unknown-elf-nm",
            "riscv32-elf-nm",
            "nm",
        )
    )

    for variable in ("GNU_ROM_TOOLCHAIN_PATH", "RTT_RISCV_TOOLCHAIN"):
        root = os.environ.get(variable)
        if not root:
            continue
        candidates.extend(
            (
                str(Path(root) / "bin" / "riscv32-unknown-elf-nm"),
                str(Path(root) / "bin" / "riscv32-elf-nm"),
            )
        )

    return [candidate for candidate in candidates if candidate]


def find_nm(explicit: str | None) -> str:
    for candidate in _candidate_nm(explicit):
        if shutil.which(candidate):
            return candidate
        if Path(candidate).is_file():
            return candidate
    raise RuntimeError("cannot find a RISC-V nm; set PROBEX_NM or pass --nm")


def symbols(nm: str, elf: Path) -> dict[str, int]:
    output = subprocess.check_output([nm, "-n", str(elf)], text=True)
    table: dict[str, int] = {}
    for line in output.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        try:
            address = int(parts[0], 16)
        except ValueError:
            continue
        # Keep definitions and weak definitions; absolute symbols are useful
        # for the linker-generated ILM end marker.
        if parts[1].lower() in {"a", "t", "w", "?"}:
            table[parts[2]] = address
    return table


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--nm", help="path to the RISC-V nm executable")
    parser.add_argument(
        "--max-ilm-end",
        type=lambda value: int(value, 0),
        help="optional upper bound for __scan_ilm_end (for example 0x1fc00)",
    )
    args = parser.parse_args()

    nm = find_nm(args.nm)
    table = symbols(nm, args.elf)
    failures: list[str] = []
    missing: list[str] = []

    print(f"ELF: {args.elf}")
    print(f"nm:  {nm}")
    print("HOT symbols (must be below 0x80000000):")
    for choices in HOT_ANY:
        found = [(name, table[name]) for name in choices if name in table]
        if not found:
            missing.extend(choices)
            print(f"  MISSING  {' / '.join(choices)}")
            continue
        name, address = found[0]
        in_ilm = address < XIP_START
        print(f"  {'ILM' if in_ilm else 'XIP':7} 0x{address:08x} {name}")
        if not in_ilm:
            failures.append(name)

    for name in HOT:
        address = table.get(name)
        if address is None:
            missing.append(name)
            print(f"  MISSING  {name}")
            continue
        in_ilm = address < XIP_START
        print(f"  {'ILM' if in_ilm else 'XIP':7} 0x{address:08x} {name}")
        if not in_ilm:
            failures.append(name)

    print("COLD samples (must remain in XIP for the limited-ILM OB build):")
    for name in COLD:
        address = table.get(name)
        if address is None:
            missing.append(name)
            print(f"  MISSING  {name}")
            continue
        in_xip = address >= XIP_START
        print(f"  {'XIP' if in_xip else 'ILM':7} 0x{address:08x} {name}")
        if not in_xip:
            failures.append(name)

    if args.max_ilm_end is not None:
        address = table.get("__scan_ilm_end")
        if address is None:
            missing.append("__scan_ilm_end")
            print("  MISSING  __scan_ilm_end")
        else:
            print(
                f"ILM end: 0x{address:08x} "
                f"(limit 0x{args.max_ilm_end:08x})"
            )
            if address > args.max_ilm_end:
                failures.append("__scan_ilm_end")

    if missing or failures:
        print(
            f"FAIL missing={missing} placement={failures}",
            file=sys.stderr,
        )
        return 1
    print("PASS: every required hot path symbol is in ILM/RAM")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
