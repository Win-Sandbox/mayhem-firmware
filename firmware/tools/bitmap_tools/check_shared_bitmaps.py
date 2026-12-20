#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check that shared monochrome icons have one source and one linked copy."""

import argparse
import collections
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def check_sources():
    firmware = Path(__file__).resolve().parents[2]
    generator = Path(__file__).with_name("make_bitmap.py").resolve()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(
            [sys.executable, str(generator), str(firmware / "graphics")],
            cwd=tmp,
            check=True,
        )
        generated = (Path(tmp) / "bitmap.hpp").read_text(encoding="utf-8")
    if generated != (firmware / "application/bitmap.hpp").read_text(encoding="utf-8"):
        sys.exit("Regenerate application/bitmap.hpp from firmware/graphics")

    pattern = re.compile(
        r"inline constexpr uint8_t bitmap_(\w+)_data\[\] = \{([^}]*)\};\s+"
        r"inline constexpr Bitmap bitmap_\1\{\s+\{(\d+), (\d+)\},"
        r"\s+bitmap_\1_data\};"
    )
    seen = {}
    for name, data, width, height in pattern.findall(generated):
        pixels = bytes(int(v, 16) for v in re.findall(r"0x[0-9A-Fa-f]{2}", data))
        if len(pixels) * 8 != int(width) * int(height):
            sys.exit(f"Incorrect pixel count for {name}")
        key = (width, height, pixels)
        if key in seen:
            sys.exit(f"{name} duplicates {seen[key]}. Use the existing bitmap.")
        seen[key] = name
    if not seen or len(seen) != len(list((firmware / "graphics").glob("*.png"))):
        sys.exit("Every shared icon needs inline constexpr pixel and Bitmap definitions")
    print(f"{len(seen)} distinct icons match the generated header")


def check_elf(elf, nm):
    output = subprocess.check_output([nm, "-C", "-S", str(elf)], text=True)
    sizes = collections.defaultdict(list)
    for line in output.splitlines():
        match = re.fullmatch(r"[0-9A-Fa-f]+ ([0-9A-Fa-f]+) \w ui::(bitmap_\w+)", line)
        if match:
            sizes[match[2]].append(int(match[1], 16))
    if not sizes:
        sys.exit("No bitmap symbols found. Supply the unstripped application ELF.")
    copies = [name for name, entries in sizes.items() if len(entries) > 1]
    if copies:
        sys.exit("Multiple linked copies of " + ", ".join(sorted(copies)))
    size = sum(entries[0] for entries in sizes.values())
    print(f"{len(sizes)} unique linked bitmap symbols, {size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", type=Path, help="Optional unstripped application.elf")
    parser.add_argument("--nm", default="arm-none-eabi-nm")
    args = parser.parse_args()
    check_sources()
    if args.elf:
        check_elf(args.elf, args.nm)
