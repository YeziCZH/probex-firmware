#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Check the HPM5300 XIP/UF2 capture entry points and pre-copy dependencies."""
import re
import subprocess
import sys

HOT = {
    "trv_handle_stop_snapshot", "trv_handle_readv", "riscv_debug_stop_snapshot",
    "riscv_debug_readv", "rd_capture_registers", "rd_capture_command",
}
STARTUP = {"c_startup", "l1c_ic_enable", "l1c_dc_enable", "l1c_dc_invalidate_all"}


def verify(tool, elf):
    def dump(*args):
        return subprocess.check_output([tool, *args, elf], text=True).splitlines()

    fast = next(line.split() for line in dump("-h") if " .fast " in line)
    size, start, load = (int(x, 16) for x in fast[2:5])
    if not (0 < start < start + size <= 0x20000 and load >= 0x80000000):
        raise ValueError("unexpected .fast execution or load address")

    symbols = {}
    for line in dump("-t"):
        fields = line.split()
        if len(fields) >= 6 and fields[2] == "F":
            symbols[fields[-1]] = int(fields[0], 16)
    # Without a foreground poller, deferred SPI replies never complete.
    if "probex_spi_transfer_done" in symbols and "probex_spi_poll" not in symbols:
        raise ValueError("SPI transfer engine linked without probex_spi_poll")
    hot = HOT | {name for name in symbols if name.startswith((
        "__riscv_save_", "__riscv_restore_", "capture_spans", "execute_walk",
        "probex_usb_stop_reply", "probex_usb_latency_mark"))}
    # Both EVKs use GPTMR1 for RISC-V JTAG while GPTMR0 serves Arm.
    if "evk_board_common_init" in symbols:
        for irq in ("paced_timer0_irq", "paced_timer1_irq"):
            if not 0 <= symbols.get(irq, -1) < start:
                raise ValueError(f"{irq} missing from ILM vectors")
        hot.update(("lite_paced_dmi_25", "lite_paced_dmi_30", "lite_paced_dmi_slow",
                    "paced_timer_event", "jtag_paced_stream_ready", "jtag_paced_stream_take"))
    # Lite issues one APACC per timer interrupt. An XIP miss in either
    # wrapper can overrun the 5 us slot even with the scan kernel in ILM.
    if "arm_jtag_timer_read" in symbols and "hslink_debug_check_voltage" in symbols:
        hot.update(("arm_jtag_timer_read", "probex_arm_jtag_scan", "hslink_debug_check_voltage"))
    for name in hot:
        if not start <= symbols.get(name, -1) < start + size:
            raise ValueError(f"{name} missing or outside .fast")

    # Startup runs before .fast has been copied. Follow direct calls and
    # tail calls, including AUIPC/JALR pairs resolved by objdump.
    pending = list(STARTUP)
    seen = set()
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        if symbols[name] < 0x80000000:
            raise ValueError(f"startup uses relocated function {name}")
        for line in dump("-d", f"--disassemble={name}"):
            dest = re.search(r"\b(?:j|jal|jalr|jr)\s.*?([0-9a-f]+) <([^+>]+)", line)
            if dest:
                address = int(dest[1], 16)
                if address < 0x80000000:
                    raise ValueError(f"pre-copy call from {name} to {dest[2]}")
                if dest[2] in symbols:
                    pending.append(dest[2])
    print(f"DM ILM verified, {len(hot)} hot symbols and {len(seen)} startup functions")


if __name__ == "__main__":
    verify(*sys.argv[1:])
