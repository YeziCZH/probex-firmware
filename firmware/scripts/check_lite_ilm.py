# SPDX-License-Identifier: BSD-3-Clause
"""Check Lite scan images and references in the final linked ELF."""
import bisect
import collections
from pathlib import Path
import re
import subprocess
import sys


def dump(*args):
    return subprocess.check_output([sys.argv[1], *args, sys.argv[2]], text=True).splitlines()


functions = collections.defaultdict(list)
xip = set()
for line in dump('-t'):
    fields = line.split()
    if len(fields) >= 6 and fields[2] == 'F':
        addr, section, name = int(fields[0], 16), fields[3], fields[-1]
        functions[section].append((addr, name))
        if addr >= 0x80000000:
            xip.add(name)

sections = {}
for line in dump('-h'):
    fields = line.split()
    if fields and fields[0].isdigit():
        sections[fields[1]] = tuple(int(x, 16) for x in fields[2:6])
# J103 lacks a complete SPI bus. Check the public tunnel, not the SPI
# peripherals used by the MCU for its own Flash.
if any(name == 'tunnel_spi_handle' for symbols in functions.values() for _, name in symbols):
    sys.exit("akaLink Lite must not expose the external SPI tunnel on J103")

bases = {name: vma for name, (_, vma, _, _) in sections.items()}

# Registration code can itself be in Flash. Check callback destinations
# independently of relocations originating in resident sections.
resident = {name for _, name in functions['.fast']}
required = set("""
    vendor_in_callback vendor_out_callback jtag_fgpio_execute jtag_timed_bits
    hslink_timed_dmi jtag_dmi_data jtag_dmi_status jtag_dmi_burst
    jtag_paced_poll jtag_paced_stream_ready jtag_paced_stream_take
    cjtag_dmi_scan_status cjtag_dmi_scan_data shift_scheduled
    probex_board_cjtag_d25_shift_scheduled hslink_cjtag_timed_bits_locked
    swd_wire_phase swd_scheduled hslink_swd_read_words_scheduled
    hslink_swd_batch_read_ack hslink_swd_batch_read_data probex_swd_mem_ap_burst
    fgpio_rvswd_clock_short_frame probex_wch_rvswd_run probex_wch_sdi_frame
""".split())
if required - resident:
    sys.exit(f"Missing ILM callbacks: {sorted(required - resident)}")

edges = set()
for section, symbols in functions.items():
    if section not in ('.vectors', '.fast') and not section.startswith('.scan_'):
        continue
    symbols.sort()
    for line in dump('-r', '-j', section):
        fields = line.split()
        if len(fields) != 3 or not fields[1].startswith('R_RISCV_'):
            continue
        target = fields[2].split('+')[0]
        if target not in xip or fields[1] == 'R_RISCV_NONE':
            continue
        addr = int(fields[0], 16) + bases[section]
        index = bisect.bisect_right(symbols, (addr, '~')) - 1
        caller = 'table' if fields[1] == 'R_RISCV_32' else symbols[index][1]
        edges.add((caller, target))

# Keep the review at caller/callee granularity. A new caller of a cold routine
# must be reviewed even if another caller already uses it during setup.
allowed = set()
for line in Path(__file__).with_name("lite_ilm_boundaries.txt").read_text().splitlines():
    if line and not line.startswith("#"):
        caller, *targets = line.split()
        allowed.update((caller, target) for target in targets)
if not edges or not any(c == 'table' for c, _ in edges):
    sys.exit("Missing Lite relocation records (link with --emit-relocs)")
for caller, target in sorted(edges - allowed):
    print(f"Unexpected XIP reference: {caller} -> {target}")
if edges - allowed:
    sys.exit(1)

images = {s for s in functions if s.startswith('.scan_')}
if len(images) != 28 or len({bases[s] for s in images}) != 1:
    sys.exit("Expected 27 rate images and one SDI image sharing a slot")
for section in images:
    for _, name in functions[section]:
        if name.startswith('hslink_'):
            mhz = int(re.search(r'_(\d+)', name)[1])
            protocol = 'swd' if name.startswith('hslink_swd_') else 'jtag'
            expected = f'.scan_arm_{protocol}_{(180 + mhz - 1) // mhz}'
        elif name == 'fgpio_sdi_frame':
            expected = '.scan_wch_sdi'
        else:
            prefix = 'cjtag' if name.startswith('shift_') else 'wch_rvswd'
            expected = f'.scan_{prefix}_{name.split("_")[-1]}'
        if section != expected:
            sys.exit(f"{name} in {section}, expected {expected}")

# Check the actual load bytes, including every rate image.
elf = Path(sys.argv[2])
binary = elf.with_suffix('.bin').read_bytes()
data = elf.read_bytes()
base = bases.get('.nor_cfg_option', bases['.start'])
end = 0
fast_end = bases['.fast'] + sections['.fast'][0]
for name in images | {'.fast', '.vectors', '.data', '.text', '.start'}:
    size, vma, lma, offset = sections[name]
    start = lma - base
    if binary[start:start + size] != data[offset:offset + size]:
        sys.exit(f"BIN load mismatch in {name}")
    if name in images:
        if vma < fast_end or vma % 32:
            sys.exit(f"Misaligned or overlapping scan slot in {name}")
        end = max(end, vma + size)
if end > 0x1fc00:
    sys.exit("Less than 1 KiB ILM reserve")
print(f"Lite ILM verified: {len(images)} images, {0x20000-end} bytes free, "
      f"{len(edges)} reviewed XIP references")
