#!/usr/bin/env python3

"""Separate optional RX baseband images from the packed SPI image."""

import argparse
from pathlib import Path
import re
import struct
import zlib


UNUSED_TAG = b"PFSR"
# Keep HackRF USB mode and Flash Utility in SPI flash so recovery and USB mode
# always work without an SD card. All other internal M4 basebands move to SD.
FLASH_KEEP_TAGS = {b"HRF1", b"PFUT"}
TERMINATOR = bytes(8)
MAX_SD_IMAGE_SIZE = 40960


def check_unused_tag(firmware_source):
    # Both run_image references and external app header tags must be checked.
    # The tag declaration in spi_image.hpp is intentionally kept.
    reference = re.compile(
        r"\b(?:image_tag_fskrx|PFSR)\b|'P'\s*,\s*'F'\s*,\s*'S'\s*,\s*'R'"
    )
    for directory in ("application", "common"):
        for path in (firmware_source / directory).rglob("*"):
            if path.suffix.lower() not in (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"):
                continue
            source = path.read_text(encoding="utf-8", errors="replace")
            if path == firmware_source / "common" / "spi_image.hpp":
                source = re.sub(r"^constexpr image_tag_t image_tag_fskrx[^;]*;\s*$", "", source, flags=re.MULTILINE)
            if reference.search(source):
                raise ValueError(f"PFSR is referenced by {path}; it cannot be removed")


def parse_chunks(data):
    chunks = {}
    offset = 0
    while offset + len(TERMINATOR) <= len(data):
        tag, length = struct.unpack_from("<4sI", data, offset)
        if tag == bytes(4):
            if length != 0 or offset + len(TERMINATOR) != len(data):
                raise ValueError("invalid baseband image terminator")
            return chunks
        if re.fullmatch(rb"[A-Z0-9]{4}", tag) is None:
            raise ValueError(f"invalid baseband image tag {tag!r} at {offset}")
        if tag in chunks:
            raise ValueError(f"duplicate baseband image tag {tag!r}")
        end = offset + 12 + length
        if length == 0 or length % 4 != 0 or end > len(data):
            raise ValueError(f"invalid baseband chunk length for {tag!r}: {length}")
        compressed_size, = struct.unpack_from("<I", data, offset + 8)
        if not 0 < compressed_size <= length:
            raise ValueError(f"invalid compressed payload length for {tag!r}: {compressed_size}")
        chunks[tag] = data[offset:end]
        offset = end
    raise ValueError("missing baseband image terminator")


def write_if_changed(path, data):
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def split(firmware_build, mode):
    firmware_source = Path(__file__).resolve().parent.parent
    check_unused_tag(firmware_source)
    baseband = firmware_build / "baseband"
    chunks = parse_chunks((baseband / "baseband.img").read_bytes())
    excluded = {UNUSED_TAG}
    sd_images = {}
    sd_tags = sorted(tag for tag in chunks if tag not in excluded and tag not in FLASH_KEEP_TAGS)
    header = [
        "#pragma once",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "",
        "struct SDBasebandEntry {",
        "    char tag[4];",
        "    uint32_t size;",
        "    uint32_t crc32;",
        "};",
        "",
    ]
    sd_root = firmware_build / "sdcard" / "BASEBAND"
    header_path = firmware_build / "sd_rx_images.hpp"

    if mode == "sd":
        missing_keep = FLASH_KEEP_TAGS - set(chunks)
        if missing_keep:
            names = ", ".join(sorted(t.decode("ascii") for t in missing_keep))
            raise ValueError(f"missing required flash baseband chunk(s): {names}")
        excluded.update(sd_tags)
        manifest_rows = []
        for tag in sd_tags:
            name = tag.decode("ascii")
            image = (baseband / f"{name}.bin").read_bytes()
            if not 0 < len(image) <= MAX_SD_IMAGE_SIZE or len(image) % 4 != 0:
                raise ValueError(f"invalid SD baseband image size for {name}: {len(image)}")
            crc = zlib.crc32(image) & 0xFFFFFFFF
            sd_images[name] = image
            manifest_rows.append(
                f"    {{{{'{name[0]}', '{name[1]}', '{name[2]}', '{name[3]}'}}, {len(image)}u, 0x{crc:08X}u}},"
            )
            header.extend((
                f"#define SD_RX_{name}_SIZE {len(image)}u",
                f"#define SD_RX_{name}_CRC 0x{crc:08X}u",
            ))
        header.extend((
            "",
            "inline constexpr SDBasebandEntry sd_baseband_manifest[] = {",
            *manifest_rows,
            "};",
            "inline constexpr size_t sd_baseband_manifest_count = sizeof(sd_baseband_manifest) / sizeof(sd_baseband_manifest[0]);",
        ))

    # Validate every input before publishing any output.
    packed = b"".join(chunk for tag, chunk in chunks.items() if tag not in excluded)
    write_if_changed(firmware_build / "packed_baseband.img", packed + TERMINATOR)

    if mode == "sd":
        if sd_root.is_dir():
            for existing in sd_root.glob("*.bin"):
                if existing.stem not in sd_images:
                    existing.unlink()
        for name, image in sd_images.items():
            write_if_changed(sd_root / f"{name}.bin", image)
        write_if_changed(header_path, ("\n".join(header) + "\n").encode("ascii"))
    else:
        # Remove only the files generated by this script when switching modes.
        header_path.unlink(missing_ok=True)
        if sd_root.is_dir():
            for existing in sd_root.glob("*.bin"):
                existing.unlink()
            if not any(sd_root.iterdir()):
                sd_root.rmdir()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware_build", type=Path)
    parser.add_argument("mode", choices=("embedded", "sd"))
    args = parser.parse_args()
    try:
        split(args.firmware_build, args.mode)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
