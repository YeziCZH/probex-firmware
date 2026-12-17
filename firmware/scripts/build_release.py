#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Build ProbeX Release images and publish one verified ZIP."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import zipfile

FIRMWARE = Path(__file__).resolve().parents[1]
EVKS = ("hpm5300evk", "hpm5301evklite")
UF2 = ("hslink_pro_v121", "probex_ob", "akalink_lite")
DEFAULTS = (*UF2, *EVKS, *(f"{t}-uf2" for t in EVKS))
BOOT_FOR = {
    "probex_ob": "boot-probex_ob",
    "akalink_lite": "boot-akalink_lite",
    **{f"{t}-uf2": f"boot-{t}" for t in EVKS},
}
TARGETS = (*DEFAULTS, *dict.fromkeys(BOOT_FOR.values()))


def build_plan(targets):
    plan = dict.fromkeys(targets)
    for target in targets:
        if target in BOOT_FOR:
            plan[BOOT_FOR[target]] = None
    return list(plan)


def build(target, work, output, jobs, images_only):
    source = FIRMWARE
    directory = work / target
    board = target.removesuffix("-uf2")
    boot = target.startswith("boot-")
    if boot:
        board = target.removeprefix("boot-")
        source /= "uf2_boot"
        options = [f"-DUF2_BOOT_BOARD={board}"]
    else:
        mode = "flash_uf2" if board in UF2 or target.endswith("-uf2") else "flash_xip"
        options = [f"-DHPM_BUILD_TYPE={mode}"]
        options.append(f"-DPROBEX_BOARD={board}")
        if version := os.environ.get("PROBEX_RELEASE_VERSION"):
            options.append(f"-DPROBEX_VERSION={version}")

    print(f"==> {target}", flush=True)
    subprocess.run(["cmake", "-S", source, "-B", directory, "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DTOOLCHAIN=nds-gcc", *options], check=True)
    subprocess.run(["cmake", "--build", directory, "--parallel", str(jobs)], check=True)
    if boot:
        image = directory / "output" / f"{board}_bootloader.bin"
        output.write(image, f"boot/{image.name}")
        return

    packages = directory / "packages"
    subprocess.run(["bash", FIRMWARE / "scripts/package_release.sh", directory, packages], check=True)
    archive, = packages.glob("*.tar.gz")
    if not images_only:
        output.write(archive, f"packages/{archive.name}", compress_type=zipfile.ZIP_STORED)
    suffix = ".uf2" if mode == "flash_uf2" else "-xpi0.bin"
    with tarfile.open(archive) as package:
        image, = [m for m in package if m.isfile() and m.name.endswith(suffix)]
        output.writestr(f"images/{target}{suffix}", package.extractfile(image).read())


def add_licenses(output, targets):
    sdk = Path(os.environ["HPM_SDK_BASE"])
    output.write(FIRMWARE.parent / "LICENSE", "LICENSE")
    output.write(sdk / "LICENSE", "licenses/HPM-SDK.txt")
    if any(not t.startswith("boot-") for t in targets):
        output.write(sdk / "middleware/cherryusb/LICENSE", "licenses/CherryUSB.txt")
    if any(t.startswith("boot-") for t in targets):
        output.write(sdk / "middleware/tinyusb/LICENSE", "licenses/TinyUSB.txt")
        for source in ("ghostfat.c", "msc.c", "usb_descriptors.c"):
            path = sdk / "samples/tinyuf2/src" / source
            header, end, _ = path.read_bytes().partition(b"*/")
            if not end or b"MIT License" not in header or b"Copyright" not in header:
                raise ValueError(f"Check the license header in {path}")
            output.writestr(f"licenses/TinyUF2-{source}.txt", header + end + b"\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("targets", nargs="*", help="UF2 apps include matching TinyUF2 loaders except HSLink. Default: " + " ".join(DEFAULTS))
    parser.add_argument("--images-only", action="store_true",
                        help="omit application archives containing local build paths")
    parser.add_argument("--list", action="store_true", help="list all supported targets")
    parser.add_argument("-j", "--jobs", type=int, default=8)
    parser.add_argument("-o", "--output", type=Path, default=FIRMWARE / "dist/probex-firmware.zip")
    args = parser.parse_args()
    if args.list:
        print(*TARGETS, sep="\n")
        return
    targets = args.targets or DEFAULTS
    for target in targets:
        if target not in TARGETS:
            parser.error(f"unknown target {target!r}, see --list")
    if len(set(targets)) != len(targets) or args.jobs < 1:
        parser.error("targets must be unique and jobs must be positive")
    dest = args.output
    if dest.suffix.lower() != ".zip":
        parser.error("output must end in .zip")
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        work = Path(temp).resolve()
        bundle = work / "release.zip"
        with zipfile.ZipFile(bundle, "w", zipfile.ZIP_DEFLATED) as output:
            plan = build_plan(targets)
            add_licenses(output, plan)
            for target in plan:
                build(target, work, output, args.jobs, args.images_only)
        with zipfile.ZipFile(bundle, "a") as output:
            sums = [f"{hashlib.sha256(output.read(n)).hexdigest()}  {n}\n" for n in output.namelist()]
            output.writestr("SHA256SUMS", "".join(sums))
        bundle.replace(dest)
    print(dest)


if __name__ == "__main__":
    main()
