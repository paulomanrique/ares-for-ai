#!/usr/bin/env python3
import argparse
import struct
from pathlib import Path


ROM_SIZE = 0x4000
ENTRY_POINT = 0x00000200
DATA_TABLE = 0x00000300


def put_ascii(rom: bytearray, offset: int, size: int, text: str) -> None:
    data = text.encode("ascii")
    if len(data) > size:
        raise ValueError(f"{text!r} does not fit in {size} bytes")
    rom[offset : offset + size] = data.ljust(size, b" ")


def write_header(rom: bytearray) -> None:
    put_ascii(rom, 0x100, 16, "SEGA 32X TEST")
    put_ascii(rom, 0x120, 48, "ARES 32X PROBE")
    put_ascii(rom, 0x150, 48, "ARES 32X PROBE")
    put_ascii(rom, 0x180, 14, "GM PROBE-00")
    struct.pack_into(">H", rom, 0x18E, 0x0000)
    put_ascii(rom, 0x190, 16, "J6")
    struct.pack_into(">II", rom, 0x1A0, 0x00000000, ROM_SIZE - 1)
    struct.pack_into(">II", rom, 0x1A8, 0x00FF0000, 0x00FFFFFF)
    put_ascii(rom, 0x1F0, 16, "U")


def build_rom() -> bytes:
    rom = bytearray(ROM_SIZE)

    # 68000 vector table: stack pointer and reset vector.
    struct.pack_into(">II", rom, 0x000, 0x00FFFFFC, ENTRY_POINT)

    write_header(rom)

    # Minimal 68000 loop: NOP; BRA -4. The 32X core still boots its SH-2 ROM,
    # which is enough for MCP register/breakpoint plumbing tests.
    rom[ENTRY_POINT : ENTRY_POINT + 4] = bytes.fromhex("4e7160fc")

    # Fixed table for byte-for-byte memory exposure checks.
    table = b"ARES-FOR-AI-32X\0VECTOR\0DATA\0"
    rom[DATA_TABLE : DATA_TABLE + len(table)] = table
    struct.pack_into(">II", rom, DATA_TABLE + 0x40, ENTRY_POINT, DATA_TABLE)

    return bytes(rom)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate the deterministic ares-for-ai 32X test ROM.")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(build_rom())
    print(f"wrote {args.output} ({ROM_SIZE} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
