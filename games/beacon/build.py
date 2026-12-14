#!/usr/bin/env python3
"""Build the authored Beacon ROML payload and normal 8 KiB C64 CRT."""

from __future__ import annotations

import argparse
import pathlib
import shutil
import struct
import subprocess
import tempfile


ROOT = pathlib.Path(__file__).resolve().parent
SOURCE = ROOT / "src" / "beacon.s"
LINKER_CONFIG = ROOT / "ld65.cfg"
ROM_BASE = 0x8000
ROM_BYTES = 8192


def require_tool(name: str) -> str:
    path = shutil.which(name)
    if path is None:
        raise SystemExit(f"required cc65 tool not found in PATH: {name}")
    return path


def make_crt(rom: bytes) -> bytes:
    if len(rom) != ROM_BYTES:
        raise ValueError(f"linked ROM must be {ROM_BYTES} bytes, got {len(rom)}")

    # VICE CRT v1 container: 64-byte header followed by a single 8 KiB ROM CHIP.
    name = b"BEACON"
    header = (
        b"C64 CARTRIDGE   "
        + struct.pack(">IHHBB", 0x40, 0x0100, 0, 0, 1)
        + bytes(6)
        + name.ljust(32, b"\0")
    )
    chip = (
        b"CHIP"
        + struct.pack(">IHHHH", 16 + len(rom), 0, 0, ROM_BASE, len(rom))
        + rom
    )
    return header + chip


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=pathlib.Path, help="output .crt path")
    args = parser.parse_args()

    ca65 = require_tool("ca65")
    ld65 = require_tool("ld65")
    args.output.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="admiral64-beacon-") as work:
        workdir = pathlib.Path(work)
        obj = workdir / "beacon.o"
        rom = workdir / "beacon.bin"
        subprocess.run(
            [ca65, "--cpu", "6502", "-o", str(obj), str(SOURCE)],
            check=True,
        )
        subprocess.run(
            [ld65, "-C", str(LINKER_CONFIG), "-o", str(rom), str(obj)],
            check=True,
        )
        payload = rom.read_bytes()
        if payload[4:9] != bytes((0xC3, 0xC2, 0xCD, 0x38, 0x30)):
            raise SystemExit("linked ROM is missing the C64 CBM80 autostart signature")
        for vector_offset in (0, 2):
            vector = int.from_bytes(payload[vector_offset : vector_offset + 2], "little")
            if not ROM_BASE <= vector < ROM_BASE + ROM_BYTES:
                raise SystemExit(f"cartridge vector ${vector:04X} is outside ROML")
        args.output.write_bytes(make_crt(payload))


if __name__ == "__main__":
    main()
