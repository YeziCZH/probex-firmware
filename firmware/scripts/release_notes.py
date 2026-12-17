#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Render the board guide only when it covers the exact bundled images."""
import argparse
from pathlib import Path
import re
from zipfile import ZipFile

TEMPLATE = Path(__file__).resolve().parents[2] / ".github/RELEASE_NOTES.md"


def render(bundle, source):
    template = TEMPLATE.read_text(encoding="utf-8")
    listed = re.findall(r"`((?:images|boot)/[^`]+)`", template)
    with ZipFile(bundle) as archive:
        files = [n for n in archive.namelist() if n.endswith((".uf2", ".bin"))]
    if not files or sorted(files) != sorted(listed):
        raise ValueError(f"Release guide and bundle disagree: {set(files) ^ set(listed)}")
    return template.replace("@BUNDLE@", bundle.stem).replace("@SOURCE@", source)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("source", help="GitHub blob URL for the release commit")
    args = parser.parse_args()
    print(render(args.bundle, args.source), end="")
