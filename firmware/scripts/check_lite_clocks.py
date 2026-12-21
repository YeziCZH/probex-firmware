#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Check probex-cli probe-info JSON against the HSLink Pro or akaLink Lite FGPIO profile."""

import json
import sys


def check(caps, akalink=False):
    jtag = [100, 500, 1000, 2000, 5000, 10000, 15000, 20000, 30000]
    if akalink:
        jtag = sorted(jtag + [3000, 4000, 8000, 12000, 18000])
    cjtag = [100, 125, 200, 250, 300, 400, 500, 600, 700, 750, 800, 900,
             1000, 2000, 3000, 4000, 5000, 6000, 8000, 9000, 10000, 12000,
             15000, 18000, 20000, 25000, 30000]
    swd = [100, 500, 1000, 2000, 3000, 4000, 8000, 10000, 12000, 15000, 18000, 20000, 30000]
    sdi = [100, 500, 1000, 2000, 5000, 6000, 9000]
    rvswd = [100, 500, 1000, 2000, 5000, 10000, 15000, 20000]
    tables = {
        "frequencies_hz": jtag,
        "cjtag_frequencies_hz": cjtag,
        "arm_jtag.frequencies_hz": jtag,
        "arm_swd.frequencies_hz": swd,
        "wch_sdi.reference_clocks_hz": sdi,
        "wch_rvswd.clocks_hz": rvswd,
    }
    for path, rates in tables.items():
        actual = caps
        for field in path.split("."):
            actual = actual.get(field) if isinstance(actual, dict) else None
        if actual != [rate * 1000 for rate in rates]:
            raise SystemExit(f"{path} mismatch, got {actual!r}, expected {rates} kHz")
    print("All six Lite FGPIO clock tables match.")


if __name__ == "__main__":
    info = json.load(sys.stdin)
    if info.get("query_errors"):
        raise SystemExit(str(info["query_errors"]))
    check(info["capabilities"], info.get("firmware", {}).get("profile_id") == 6)
