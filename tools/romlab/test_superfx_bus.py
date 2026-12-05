#!/usr/bin/env python3
"""Synthetic Super FX cartridge: synchronized GO, ROM/RAM ownership, STOP.
No commercial ROM or BIOS required. Run with a built ROM Lab executable.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import zlib


def make_rom(title, dma=False):
    rom = bytearray([0xff]) * 0x8000
    rom[0x7fbd] = 5  # 32 KiB Game Pak RAM
    header = 0x7fc0
    rom[header:header + 32] = bytes(32)
    rom[header:header + 21] = title.ljust(21, b" ")
    rom[header + 21:header + 28] = bytes([0x20, 0x15, 5, 0, 1, 0x33, 0])
    rom[header + 28:header + 32] = bytes([0xcb, 0xed, 0x34, 0x12])
    rom[0x7ffc:0x7ffe] = b"\x00\x80"

    # Execute from WRAM while the GSU owns cartridge ROM.
    wram = bytearray()
    def reg(addr, value):
        wram.extend((0xa9, value, 0x8d, addr & 255, addr >> 8))
    def load(addr):
        wram.extend((0xaf, addr & 255, (addr >> 8) & 255, addr >> 16))
    def store(addr):
        wram.extend((0x8f, addr & 255, (addr >> 8) & 255, addr >> 16))
    def save(value, addr):
        wram.extend((0xa9, value))
        store(addr)

    save(0x77, 0x700120)
    reg(0x303a, 0x18)  # RON and RAN
    reg(0x3034, 0)
    reg(0x301e, 0)
    reg(0x301f, 0x88 if dma else 0x84)  # GSU entry point
    load(0x008004)  # snooze byte $04, not ROM
    wram.extend((0x85, 0xf0))
    save(0x55, 0x700120)  # must not overwrite when RAN is owned by GSU
    wram.extend((0xad, 0x30, 0x30, 0x29, 0x20, 0xd0, 0xf9))  # poll GO
    # STOP IRQ must be visible, then cleared by reading SFR high.
    for dst in (0x700115, 0x700116):
        load(0x003031)
        wram.extend((0x29, 0x80))
        store(dst)
    reg(0x303a, 0)
    wram.extend((0xa5, 0xf0))
    store(0x700110)
    load(0x700120)
    store(0x700111)
    load(0x700100)
    store(0x700112)
    load(0x008004)
    store(0x700113)
    if not title.startswith(b"STAR FOX"):
        save(0x5a, 0x006234)  # GSU1/2 low 8 KiB alias
        load(0x700234)
        store(0x700114)
    if dma:
        # After STOP, borrow SRAM from the cartridge bus for a VRAM upload.
        reg(0x2100, 0x80)
        reg(0x2115, 0x80)
        reg(0x2116, 0x20)
        reg(0x2117, 0)
        for addr, value in enumerate((1, 0x18, 0, 1, 0x70, 4, 0), 0x4300):
            reg(addr, value)
        reg(0x420b, 1)
    wram.append(0xdb)  # STP

    assert len(wram) < 0xf0  # direct-page scratch must not overwrite code
    bootstrap = bytearray([0x78])  # SEI, 8-bit accumulator
    for i, value in enumerate(wram):
        bootstrap.extend((0xa9, value, 0x8f, i, 0, 0x7e))
    bootstrap.extend((0x5c, 0, 0, 0x7e))
    entry = 0x800 if dma else 0x400
    assert len(bootstrap) < entry
    rom[:len(bootstrap)] = bootstrap
    # Long enough job to cover the CPU's denied accesses, then STB and STOP.
    gsu = bytes([0x01] * 128 + [0xf1, 0, 1, 0xf5, 0xaa, 0, 0xb5, 0x3d, 0x31, 0])
    rom[entry:entry + len(gsu)] = gsu
    expected = bytearray(0x8000)
    expected[0x100] = 0xaa
    expected[0x110:0x114] = bytes([4, 0x77, 0xaa, rom[4]])
    expected[0x120] = 0x77
    expected[0x115] = 0x80
    if not title.startswith(b"STAR FOX"):
        expected[0x114] = expected[0x234] = 0x5a
    return rom, zlib.crc32(expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("romlab", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        zero = root / "zero.srm"
        zero.write_bytes(bytes(0x8000))
        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            for dma in (False, True):
                rom, checksum = make_rom(title, dma)
                path, trace = root / "fixture.sfc", root / "trace.jsonl"
                path.write_bytes(rom)
                subprocess.run([str(args.romlab.resolve()), "run", "--rom", str(path),
                                "--sram", str(zero), "--frames", "2", "--trace", str(trace)],
                               check=True, stdout=subprocess.DEVNULL)
                frames = [json.loads(line) for line in trace.read_text().splitlines()]
                frames = [f for f in frames if f["type"] == "frame"]
                assert frames, "empty trace"
                for f in frames:
                    assert int(f["sram"], 16) == checksum, (title, hex(checksum), f["sram"], f["cpu_pc"])
                    if dma:
                        expected_vram = bytearray(0x10000)
                        expected_vram[0x40] = 0xaa
                        assert int(f["vram"], 16) == zlib.crc32(expected_vram), (title, f["vram"])
                print(f"{title.decode()} DMA={dma}: PASS (SRAM {checksum:08X})")


if __name__ == "__main__":
    main()
