#!/usr/bin/env bash
# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 BUILD_DIR OUTPUT_DIR" >&2
    exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PROBEX_FIRMWARE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

python3 - "$@" <<'PY'
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile

build, output = map(Path, sys.argv[1:3])
header = (build / "generated/probex_build_info.h").read_text()
defines = dict(re.findall(r'^#define PROBER_FIRMWARE_(\w+) "([^"]+)"$', header, re.M))
numeric = dict(re.findall(r'^#define PROBER_FIRMWARE_(\w+)\s+([0-9]+)U$', header, re.M))
debug_scan_backend = defines.get("DEBUG_SCAN_BACKEND")
if debug_scan_backend != "fgpio":
    sys.exit("Release packaging requires an FGPIO debug build.")
jtag_max_hz = int(numeric.get("JTAG_MAX_HZ", "0"))
cjtag_max_hz = int(numeric.get("CJTAG_MAX_HZ", "0"))
if defines["PROFILE"] == "probex-ob":
    if jtag_max_hz != 30_000_000:
        sys.exit(f"ProbeX OB release must advertise 30 MHz JTAG, got {jtag_max_hz} Hz")
    if cjtag_max_hz != 25_000_000:
        sys.exit(f"ProbeX OB release must retain the 25 MHz cJTAG ceiling, got {cjtag_max_hz} Hz")
name = f'probex-{defines["VERSION"]}-{defines["PROFILE"]}-{defines["TOOLCHAIN"]}'
artifacts = build / "output"
stem = "probex"
image = (artifacts / f"{stem}.bin").read_bytes()
build_type = defines.get("BUILD_TYPE", "flash_xip")
if build_type == "flash_uf2":
    name += "-uf2"
    image_offset = int(defines["UF2_ADDRESS"], 0) - 0x80000000
    if image[:4] != struct.pack("<I", 0x0A4D5048):
        sys.exit("The image does not start with the HPM TinyUF2 application signature")
elif build_type == "flash_xip":
    image_offset = 0x400
    boot_header = 0x1000 - image_offset
    if image[boot_header:boot_header + 1] != b"\xbf":
        sys.exit("The image has no HPM Boot ROM header at XPI0 offset 0x1000")
    app_offset, app_size = struct.unpack_from("<II", image, boot_header + 16)
    app_end = boot_header + app_offset + app_size
    # The HPM linker may leave a small alignment gap after the application
    # span.  It is still part of the flash image and must be covered by the
    # Boot ROM app size.
    if app_end > len(image) or len(image) - app_end > 7:
        sys.exit("The HPM Boot ROM application span disagrees with the binary")
    if app_end != len(image):
        image = bytearray(image)
        struct.pack_into("<I", image, boot_header + 20, len(image) - (boot_header + app_offset))
        image = bytes(image)
else:
    sys.exit(f"Unsupported build type: {build_type}")

hotpath_audit = None
if defines["PROFILE"] == "probex-ob":
    firmware = Path(os.environ.get("PROBEX_FIRMWARE_DIR", Path.cwd()))
    audit_script = firmware / "scripts/audit_hotpath_ilm.py"
    if not audit_script.is_file():
        sys.exit(f"ProbeX OB release is missing {audit_script}")
    audit = subprocess.run(
        [
            sys.executable,
            str(audit_script),
            str(artifacts / f"{stem}.elf"),
            "--max-ilm-end",
            "0x1fc00",
        ],
        capture_output=True,
        text=True,
    )
    hotpath_audit = audit.stdout + audit.stderr
    if audit.returncode != 0:
        sys.stderr.write(hotpath_audit)
        sys.exit("ProbeX OB hot-path ILM audit failed; refusing to package the release")

stack = []
for report in (build / "CMakeFiles/app.dir").rglob("*.su"):
    for line in report.read_text().splitlines():
        where, size, kind = line.split("\t")
        stack.append((int(size), where, kind))
if not stack:
    sys.exit("Missing application stack usage reports. Build the Release first")
stack.sort(reverse=True)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory() as temp:
    package = Path(temp) / name
    package.mkdir()
    firmware = Path(os.environ["PROBEX_FIRMWARE_DIR"])
    sdk = Path(os.environ["HPM_SDK_BASE"])
    shutil.copyfile(firmware.parent / "LICENSE", package / "LICENSE")
    shutil.copyfile(sdk / "LICENSE", package / "LICENSE-HPM-SDK")
    shutil.copyfile(sdk / "middleware/cherryusb/LICENSE", package / "LICENSE-CherryUSB")
    (package / f"{name}.bin").write_bytes(image)
    offsets = {f"{name}.bin": image_offset}
    if build_type == "flash_uf2":
        shutil.copyfile(artifacts / f"{stem}.uf2", package / f"{name}.uf2")
        offsets[f"{name}.uf2"] = image_offset
    else:
        (package / f"{name}-xpi0.bin").write_bytes(b"\xff" * image_offset + image)
        offsets[f"{name}-xpi0.bin"] = 0
    for suffix in ("elf", "map"):
        shutil.copyfile(artifacts / f"{stem}.{suffix}", package / f"{name}.{suffix}")
    (package / "stack-usage.tsv").write_text(
        "bytes\tfunction\tclassification\n" + "".join(f"{size}\t{where}\t{kind}\n" for size, where, kind in stack)
    )
    if hotpath_audit is not None:
        (package / "hotpath-ilm-audit.txt").write_text(hotpath_audit)

    manifest = {
        "version": defines["VERSION"],
        "git_sha": defines["GIT_SHA"],
        "build_utc": defines["BUILD_UTC"],
        "profile": defines["PROFILE"],
        "toolchain": defines["TOOLCHAIN"],
        "build_type": build_type,
        "debug_scan_backend": debug_scan_backend,
        "jtag_max_hz": jtag_max_hz,
        "cjtag_max_hz": cjtag_max_hz,
        "xpi0_offsets": offsets,
        "largest_application_stack_frame_bytes": stack[0][0],
        "files": {p.name: {"bytes": p.stat().st_size, "sha256": digest(p)} for p in sorted(package.iterdir())},
    }
    if defines["PROFILE"] == "probex-ob":
        manifest["formal_performance_ceiling"] = {
            "jtag_hz": jtag_max_hz,
            "cjtag_hz": cjtag_max_hz,
            "paced_sampling": {
                "period_us": 5,
                "samples_per_frame": 480,
                "samples_per_run": 2_000_000,
                "runs": 2,
            },
            "hotpath_ilm_audit": "hotpath-ilm-audit.txt",
        }
    (package / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (package / "SHA256SUMS").write_text("".join(f"{digest(p)}  {p.name}\n" for p in sorted(package.iterdir())))
    archive = output / f"{name}.tar.gz"
    with tarfile.open(archive, "w:gz") as tar:
        tar.add(package, arcname=name)
print(archive)
PY
