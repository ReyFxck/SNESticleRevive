#!/usr/bin/env python3
"""Compare old/new portable ROM Lab builds around raster boundaries.

Uses newly generated test cartridges, not commercial ROMs.
Run: python3 tools/romlab/test_cpu_hdma_raster.py OLD_ROMLAB NEW_ROMLAB
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def make_rom(htime, multi=False, registers=False):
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
    channels = [
        (0, 0, 0x21, 0x8200),
        (1, 2, 0x22, 0x8400),
        (2, 2, 0x0d, 0x8600),
    ]
    if multi:
        channels += [(3, 3, 0x21, 0x8800), (4, 7, 0x21, 0x8c00),
                     (5, 3, 0x0f, 0x9000)]
    if registers:
        channels += [(6, 3, 0x1b, 0x9400), (7, 4, 0x26, 0x9800)]
    for channel, mode, port, table in channels:
        start = 0x4300 + channel * 16
        for i, value in enumerate((mode, port, table & 255, table >> 8, 0)):
            reg(start + i, value)
    reg(0x420c, 0xff if registers else (0x3f if multi else 7))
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
    tables = [(0, 0x200, 1), (1, 0x400, 2), (2, 0x600, 2)]
    if multi:
        tables += [(3, 0x800, 4), (4, 0xc00, 4), (5, 0x1000, 4)]
    if registers:
        tables += [(6, 0x1400, 4), (7, 0x1800, 4)]
    for channel, base, width in tables:
        table = bytearray()
        for lines in (127, 97):
            table.append(0x80 | lines)
            for i in range(lines):
                values = ((i + channel * 3) & 255,) if width == 1 else (
                    (i * 7) & 255, (i * 3) & 0x7f)
                if width == 4:
                    values += ((i * 5 + channel) & 255, (i * 11) & 0x7f)
                table.extend(values)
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
        for htime, multi, registers in [(h, m, r) for m, r in ((False, False), (True, False), (True, True)) for h in clocks]:
            rom = root / f"h{htime}.sfc"
            rom.write_bytes(make_rom(htime, multi, registers))
            traces = [root / f"{name}{htime}.jsonl" for name in ("old", "new")]
            for executable, trace in zip((old, new), traces):
                subprocess.run([str(executable), "run", "--rom", str(rom),
                                "--frames", "8", "--trace", str(trace)],
                               stdout=subprocess.DEVNULL, check=True)
            print(f"HTIME {htime} multi={multi} registers={registers}", flush=True)
            subprocess.run([str(new), "diff", *map(str, traces)], check=True)
    print(f"Raster CPU/HDMA A/B: {len(clocks) * 24} matching frame checkpoints")


if __name__ == "__main__":
    main()
