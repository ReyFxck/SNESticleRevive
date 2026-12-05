#!/usr/bin/env python3
"""Validate idle GSU shared RAM mapping, ownership, aliases, IRQ, DMA."""
import argparse
import json
import re
import statistics
import subprocess
import tempfile
import zlib
from pathlib import Path
from test_superfx_bus import make_rom


def fixture(title, busy=False, small=False):
    rom, _ = make_rom(title)
    if small:
        rom[0x7fbd] = 1  # 2 KiB, smaller than a CPU map page
    mc1 = title.startswith(b"STAR FOX")
    aliases = (0x700123, 0x710123, 0x600123, 0xe00123) if mc1 else (
               0x700123, 0x710123, 0x006123, 0x806123)
    code = bytearray()
    expected = bytearray(0x800 if small else 0x8000)

    def reg(addr, value):
        code.extend((0xa9, value, 0x8d, addr & 255, addr >> 8))
    def load(addr):
        code.extend((0xaf, addr & 255, (addr >> 8) & 255, addr >> 16))
    def store(addr):
        code.extend((0x8f, addr & 255, (addr >> 8) & 255, addr >> 16))
    def write(addr, value):
        code.extend((0xa9, value))
        store(addr)
    def record(offset, value):
        store(0x700000 + offset)
        expected[offset] = value

    reg(0x3037, 0x80)  # masked GSU IRQ allows idle mapping after STOP
    reg(0x3034, 0)
    for job in range(3):
        reg(0x303a, 0)
        for index, addr in enumerate(aliases):
            write(addr, 0x50 + index)
            load(aliases[0])
            record(0x200 + job * 32 + index, 0x50 + index)
            load(addr)  # admit every alias
        # Force MMIO IRQ while stopped, then acknowledge it.
        reg(0x3031, 0x80)
        load(aliases[0])
        record(0x204 + job * 32, 0x53)
        load(0x003031)
        reg(0x303a, 0x18)
        reg(0x301e, 0)
        if job == 1:
            write(0x80301f, 0x90)
        else:
            reg(0x301f, 0x90)
        # A denied read returns the current CPU open bus (last address byte).
        # Verify denied writes do not alter the memory observed after STOP.
        for addr in aliases:
            write(addr, 0x19)
        code.extend((0xad, 0x30, 0x30, 0x29, 0x20, 0xd0, 0xf9))
        # Read the just-written GSU byte before RAN release; the trap must
        # drain the final buffered byte, then may admit the page.
        for index, addr in enumerate(aliases):
            load(addr)
            record(0x208 + job * 32 + index, 0xaa)
        reg(0x303a, 0)
        write(aliases[0], 0x60 + job)
        load(aliases[-1])
        record(0x20c + job * 32, 0x60 + job)
    expected[0x123] = 0x62

    # DMA from the newly mapped cartridge page to VRAM.
    reg(0x2100, 0x80)
    reg(0x2115, 0x80)
    reg(0x2116, 0x20)
    reg(0x2117, 0)
    for addr, value in enumerate((1, 0x18, 0x23, 1, 0x70, 2, 0), 0x4300):
        reg(addr, value)
    reg(0x420b, 1)
    if not small:
        # An untouched page used solely by DMA must follow the same guards.
        reg(0x4302, 0x23)
        reg(0x4303, 0x21)
        reg(0x4305, 2)
        reg(0x420b, 1)
    if busy:
        # Long idle CPU read/write loop. Store the same byte repeatedly.
        code.extend((0xaf, 0x23, 1, 0x70, 0x8f, 0x23, 1, 0x70, 0x80, 0xf6))
    else:
        code.append(0xdb)
    rom[0x6100:0x6100 + len(code)] = code
    # Copy WRAM program with native 16-bit index, 8-bit A.
    boot = bytes([0x78, 0x18, 0xfb, 0xc2, 0x10, 0xa2, 0, 0,
                  0xbf, 0, 0xe1, 0, 0x9f, 0, 0, 0x7e, 0xe8,
                  0xe0, len(code) & 255, len(code) >> 8, 0xd0, 0xf2,
                  0x5c, 0, 0, 0x7e])
    rom[:len(boot)] = boot
    job = bytes([1] * 128 + [0xf1, 0x23, 1, 0xf5, 0xaa, 0,
                0xb5, 0x3d, 0x31, 0])
    rom[0x1000:0x1000 + len(job)] = job
    vram = bytearray(0x10000)
    vram[0x40] = 0x62
    return rom, zlib.crc32(expected), zlib.crc32(vram)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--bench", action="store_true")
    p.add_argument("--require-map", action="store_true")
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / n for n in ("ram.sfc", "zero.srm", "trace.jsonl"))

        def run(exe, frames, checksum, vram, small=False):
            sram.write_bytes(bytes(0x800 if small else 0x8000))
            proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                  "--sram", str(sram), "--frames", str(frames), "--trace",
                  str(trace), "--quiet"], check=True, capture_output=True, text=True)
            rows = [json.loads(l) for l in trace.read_text().splitlines()
                    if '"type":"frame"' in l]
            assert int(rows[-1]["sram"], 16) == checksum, (exe, rows[-1]["sram"], hex(checksum))
            assert int(rows[-1]["vram"], 16) == vram, (exe, rows[-1]["vram"], hex(vram))
            return rows, proc.stdout + proc.stderr

        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            for small in (False, True):
                data, checksum, vram = fixture(title, small=small)
                rom.write_bytes(data)
                previous = None
                for exe in (a.before, a.after):
                    rows, logs = run(exe, 120, checksum, vram, small)
                    state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                    if previous is not None:
                        assert state == previous, title
                        if a.require_map:
                            matches = re.findall(r'\[snes-gsu-ram-map\] admitted/revoked/live=(\d+)/(\d+)/(\d+)', logs)
                            assert matches, logs
                            if small:
                                assert all(int(x) == int(y) == int(z) == 0 for x,y,z in matches), matches
                            else:
                                assert any(int(x)>0 and int(y)>0 for x,y,z in matches), matches
                    previous = state
                print(f"PASS: {title.decode()}, small={small}, shared RAM aliases/IRQ/GO/DMA")
        if a.bench:
            data, checksum, vram = fixture(b"STAR FOX SYNTH TEST", True)
            rom.write_bytes(data)
            times = [[], []]
            for i in range(7):
                for j in ((0,1) if i % 2 == 0 else (1,0)):
                    rows, _ = run((a.before,a.after)[j], 240, checksum, vram)
                    times[j].append(sum(row["core_ns"] for row in rows[60:]))
            x,y = map(statistics.median,times)
            print(f"Idle GSU / CPU shared RAM loop: {x/1e6:.2f} -> {y/1e6:.2f} ms ({100*(x-y)/x:+.2f}% less time)")

if __name__ == "__main__":
    main()
