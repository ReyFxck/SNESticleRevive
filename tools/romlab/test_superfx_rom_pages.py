#!/usr/bin/env python3
"""Exercise borrowed CPU ROM pages across repeated GSU GO transitions."""
import argparse
import json
from pathlib import Path
import re
import statistics
import subprocess
import tempfile
import zlib
from test_superfx_bus import make_rom


def fixture(title, irregular=False, busy=False):
    rom, _ = make_rom(title)
    # Distinct bytes in each half of the physical image and across page edges.
    rom.extend(bytes([0x69]) * (0x4000 if irregular else 0x8000))
    rom[0x2004] = 0x76
    rom[0x4004] = 0x87
    rom[0x8004] = 0x98
    addresses = (0x00a004, 0x80a004, 0x402004, 0xc02004,
                 0x00c004, 0x018004, 0x408004, 0xc08004)
    values = (0x76, 0x76, 0x76, 0x76, 0x87, 0x98, 0x98, 0x98)
    code = bytearray()
    expected = bytearray(0x8000)
    destination = 0x100
    def reg(addr, value):
        code.extend((0xa9, value, 0x8d, addr & 255, addr >> 8))
    def load(addr):
        code.extend((0xaf, addr & 255, (addr >> 8) & 255, addr >> 16))
    def store(addr):
        code.extend((0x8f, addr & 255, (addr >> 8) & 255, addr >> 16))
    def result(value):
        nonlocal destination
        store(0x700000 + destination)
        expected[destination] = value
        destination += 1

    for start in ("r15", "mirror", "sfr"):
        # Admit each read page, then check that ROM writes remain ignored.
        for addr, value in zip(addresses, values):
            load(addr); result(value)
            code.extend((0xa9, 0x11)); store(addr)
            load(addr); result(value)
        reg(0x303a, 0x18)
        reg(0x3034, 0)
        if start == "sfr":
            # Resume from the PC left by the previous STOP.
            reg(0x3030, 0x20)
        else:
            reg(0x301e, 0)
            if start == "mirror":
                code.extend((0xa9, 0x90))
                store(0x80301f)
            else:
                reg(0x301f, 0x90)
        for i, addr in enumerate(addresses):
            load(addr); store(0x7e2000 + i)
        code.extend((0xad, 0x30, 0x30, 0x29, 0x20, 0xd0, 0xf9))
        reg(0x303a, 0)
        for i in range(len(addresses)):
            load(0x7e2000 + i); result(4)
        for addr, value in zip(addresses, values):
            load(addr); result(value)

    # ROM DMA must see the same data from a previously admitted page.
    reg(0x2100, 0x80)
    reg(0x2115, 0x80)
    reg(0x2116, 0x20)
    reg(0x2117, 0)
    for addr, value in enumerate((1, 0x18, 4, 0xa0, 0, 2, 0), 0x4300):
        reg(addr, value)
    reg(0x420b, 1)
    # Jump back to ROM: exercise CPU instruction reads as well as data.
    code.extend((0x5c, 0, 0xe0, 0))
    rom[0x6000:0x6008] = bytes([0xaf, 4, 0xa0, 0, 0x80, 0xfa, 0xdb, 0xdb] if busy
                                else [0xaf, 4, 0xa0, 0, 0x8f, 0, 0x02, 0x70])
    rom[0x6008] = 0xdb
    if not busy:
        expected[0x200] = 0x76
    # Copy the longer test program from ROM to WRAM with 16-bit X.
    # LDA.l $00:E100,X; STA.l $7E:0000,X; INX; CPX #len; BNE loop.
    rom[0x6100:0x6100 + len(code)] = code
    boot = bytes([0x78, 0x18, 0xfb, 0xc2, 0x10, 0xa2, 0, 0,
                  0xbf, 0, 0xe1, 0, 0x9f, 0, 0, 0x7e, 0xe8,
                  0xe0, len(code) & 255, len(code) >> 8, 0xd0, 0xf2,
                  0x5c, 0, 0, 0x7e])
    rom[:len(boot)] = boot
    rom[0x1000:0x1000 + 3075] = (bytes([1]) * 1536 + bytes([0, 1]) +
                                     bytes([1]) * 1536 + bytes([0]))
    vram = bytearray(0x10000)
    vram[0x40:0x42] = rom[0x2004:0x2006]
    return rom, zlib.crc32(expected), zlib.crc32(vram)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--bench", action="store_true")
    p.add_argument("--require-map", action="store_true")
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        path, trace, sram = (root / x for x in ("pages.sfc", "trace.jsonl", "zero.srm"))
        def run(exe, frames):
            sram.write_bytes(bytes(0x8000))
            proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(path),
                                  "--frames", str(frames), "--sram", str(sram),
                                  "--trace", str(trace), "--quiet"], check=True,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            rows = [json.loads(x) for x in trace.read_text().splitlines()
                    if '"type":"frame"' in x]
            return rows, proc.stdout + proc.stderr
        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            for irregular in (False, True):
                rom, expected, vram = fixture(title, irregular)
                path.write_bytes(rom)
                previous = None
                for exe in (args.before, args.after):
                    rows, logs = run(exe, 120)
                    assert int(rows[-1]["sram"], 16) == expected, (exe, title, irregular, rows[-1]["sram"], hex(expected))
                    assert int(rows[-1]["vram"], 16) == vram, (exe, title, irregular, rows[-1]["vram"], hex(vram))
                    state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                    if previous is not None:
                        assert state == previous, (title, irregular)
                        if args.require_map:
                            matches = re.findall(r"\[snes-gsu-rom-map\] admitted/revoked/live=(\d+)/(\d+)/(\d+)", logs)
                            assert matches, logs
                            if not irregular:
                                assert any(int(a) > 0 and int(b) > 0 for a,b,c in matches), matches
                            else:
                                assert all(int(a) == 0 for a,b,c in matches), matches
                    previous = state
                print(f"PASS: {title.decode()} irregular={irregular}, repeated GO, DMA, aliases, ROM writes", flush=True)
        if args.bench:
            rom, expected, vram = fixture(b"STAR FOX SYNTH TEST", busy=True)
            path.write_bytes(rom)
            times = [[], []]
            for i in range(7):
                for j in ((0, 1) if i % 2 == 0 else (1, 0)):
                    rows, _ = run((args.before, args.after)[j], 240)
                    assert int(rows[-1]["sram"], 16) == expected
                    times[j].append(sum(row["core_ns"] for row in rows[60:]))
            a, b = map(statistics.median, times)
            print(f"Idle GSU / ROM CPU loop: {a/1e6:.2f} -> {b/1e6:.2f} ms ({(a-b)/a*100:+.2f}% less time)")

if __name__ == "__main__":
    main()
