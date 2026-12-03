#!/usr/bin/env python3
"""Compare old/new portable ROM Lab builds around raster boundaries.

Uses newly generated test cartridges, not commercial ROMs.
Run: python3 tools/romlab/test_cpu_hdma_raster.py OLD_ROMLAB NEW_ROMLAB
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def make_rom(htime):
    rom = bytearray([0xff]) * 0x8000
    header = 0x7fc0
    rom[header:header + 32] = bytes(32)
    rom[header:header + 21] = b"RASTER CPU HDMA TEST ".ljust(21)
    rom[header + 21:header + 28] = bytes([0x20, 0, 5, 0, 1, 0x33, 0])
    rom[header + 28:header + 32] = bytes([0xcb, 0xed, 0x34, 0x12])
    code = bytearray([0x78])  # SEI

    def reg(address, value):
        code.extend((0xa9, value, 0x8d, address & 255, address >> 8))

    reg(0x2100, 0x0f)
    # Direct HDMA: CGADD, CGDATA (two writes), BG1 horizontal scroll.
    for channel, mode, port, table in (
        (0, 0, 0x21, 0x8200),
        (1, 2, 0x22, 0x8400),
        (2, 2, 0x0d, 0x8600),
    ):
        start = 0x4300 + channel * 16
        for i, value in enumerate((mode, port, table & 255, table >> 8, 0)):
            reg(start + i, value)
    reg(0x420c, 7)
    reg(0x4207, htime & 255)
    reg(0x4208, htime >> 8)
    reg(0x4200, 0x10)
    # CLI; poll $4212, store to WRAM, increment counter, loop.
    code.extend((0x58, 0xad, 0x12, 0x42, 0x85, 0x00, 0xe6, 0x02, 0x80, 0xf7))
    rom[:len(code)] = code
    # IRQ: acknowledge $4211, sample $4212, increment WRAM counter, RTI.
    rom[0x100:0x10d] = bytes(
        (0x48, 0xad, 0x11, 0x42, 0xad, 0x12, 0x42,
         0x85, 0x03, 0xe6, 0x01, 0x68, 0x40))
    for vector in (0x7ffa, 0x7ffc, 0x7ffe):
        rom[vector:vector + 2] = (0x8100 if vector == 0x7ffe else 0x8000).to_bytes(2, "little")
    for channel, base, width in ((0, 0x200, 1), (1, 0x400, 2), (2, 0x600, 2)):
        table = bytearray()
        for lines in (127, 97):
            table.append(0x80 | lines)
            for i in range(lines):
                table.extend(((i + channel * 3) & 255,) if width == 1 else
                             ((i * 7) & 255, (i * 3) & 0x7f))
        table.append(0)
        rom[base:base + len(table)] = table
    return rom


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("old", type=Path)
    parser.add_argument("new", type=Path)
    args = parser.parse_args()
    old, new = args.old.resolve(), args.new.resolve()
    clocks = (252, 253, 270, 271, 272, 273, 274, 275, 276, 277)
    with tempfile.TemporaryDirectory(prefix="snes-raster-ab-") as tmp:
        root = Path(tmp)
        for htime in clocks:
            rom = root / f"h{htime}.sfc"
            rom.write_bytes(make_rom(htime))
            traces = [root / f"{name}{htime}.jsonl" for name in ("old", "new")]
            for executable, trace in zip((old, new), traces):
                subprocess.run([str(executable), "run", "--rom", str(rom),
                                "--frames", "8", "--trace", str(trace)],
                               stdout=subprocess.DEVNULL, check=True)
            print(f"HTIME {htime}", flush=True)
            subprocess.run([str(new), "diff", *map(str, traces)], check=True)
    print(f"Raster CPU/HDMA A/B: {len(clocks) * 8} matching frame checkpoints")


if __name__ == "__main__":
    main()
