#!/usr/bin/env python3
"""Generate an original 32 KiB LoROM audio stress/smoke fixture; no external ROM."""
import argparse
import struct
from pathlib import Path

TITLE = b"REVIVE AUDIO LAB     "
START, DIR, SAMPLE, SPC_ENTRY = 0x8000, 0x0200, 0x0210, 0x0240

def spc_program():
    # A directory entry and two looped BRR blocks, the second using filter 1.
    data = bytearray(SPC_ENTRY - DIR)
    struct.pack_into("<HH", data, 0, SAMPLE, SAMPLE)
    data[SAMPLE-DIR:SAMPLE-DIR+18] = bytes([
        0x70, 0x12, 0x34, 0x56, 0x76, 0x54, 0x32, 0x10, 0xef,
        0x77, 0xed, 0xcb, 0xab, 0xcd, 0xef, 0x01, 0x23, 0x10])
    registers = [(0x6c, 0x20), (0x0c, 0x30), (0x1c, 0x30),
                 (0x2c, 0x20), (0x3c, 0x20), (0x0d, 0x38),
                 (0x5d, DIR >> 8), (0x6d, 0x08), (0x7d, 0x01),
                 (0x4d, 0xff)]
    for voice in range(8):
        b = voice << 4
        registers += [(b, 0x20), (b+1, 0x20), (b+2, voice * 17),
                      (b+3, 0x08 + voice), (b+4, 0),
                      (b+5, 0x8f), (b+6, 0xe0)]
    registers += [(0x0f+0x10*i, c & 255) for i,c in enumerate(
                  [48, 24, 12, 6, -3, -4, 2, 1])]
    registers += [(0x6c, 0), (0x4c, 0xff)]
    table = bytes(x for pair in registers for x in pair)
    # SPC700: X=0; load register then value from table; store to F2/F3;
    # acknowledge to the 65816 only after configuring all eight voices.
    code = bytearray([0xcd, 0, 0xf5, 0, 0, 0xc4, 0xf2, 0x3d,
                      0xf5, 0, 0, 0xc4, 0xf3, 0x3d,
                      0xc8, len(table), 0xd0, 0xf0,
                      0x8f, 0x55, 0xf4, 0x2f, 0xfe])
    addr = SPC_ENTRY + len(code)
    struct.pack_into("<H", code, 3, addr)
    struct.pack_into("<H", code, 9, addr)
    data += code + table
    assert len(data) < 256
    return data

def make_rom():
    image, labels, patches = bytearray(), {}, []
    def emit(*values): image.extend(values)
    def label(name): labels[name] = START + len(image)
    def word(op, addr): emit(op, addr & 255, addr >> 8)
    def branch(op, name):
        emit(op, 0); patches.append((len(image)-1, name, True))
    def address(op, name):
        emit(op, 0, 0); patches.append((len(image)-2, name, False))
    def store(addr, val):
        emit(0xa9, val); word(0x8d, addr)
    def backdrop(low, high):
        store(0x2121, 0); store(0x2122, low); store(0x2122, high)
    # Native mode, 8-bit accumulator/memory and 16-bit X/Y.
    emit(0x78, 0x18, 0xfb, 0xc2, 0x10, 0xe2, 0x20, 0xa2, 0xff, 0x1f, 0x9a)
    store(0x4200, 0); store(0x2100, 0x80)
    store(0x212c, 0); store(0x212d, 0)
    backdrop(0x1f, 0)  # red = waiting for audio upload
    store(0x2100, 0x0f)
    label("ipl"); word(0xad, 0x2140); emit(0xc9, 0xaa); branch(0xd0, "ipl")
    label("ipl2"); word(0xad, 0x2141); emit(0xc9, 0xbb); branch(0xd0, "ipl2")
    store(0x2142, DIR & 255); store(0x2143, DIR >> 8)
    store(0x2141, 1); store(0x2140, 0xcc)
    label("cc"); word(0xad, 0x2140); emit(0xc9, 0xcc); branch(0xd0, "cc")
    data = spc_program()
    emit(0xa2, 0, 0)
    label("upload"); address(0xbd, "data"); word(0x8d, 0x2141)
    emit(0x8a); word(0x8d, 0x2140)
    label("ack"); word(0xcd, 0x2140); branch(0xd0, "ack")
    emit(0xe8, 0xe0, len(data), 0); branch(0xd0, "upload")
    store(0x2142, SPC_ENTRY & 255); store(0x2143, SPC_ENTRY >> 8)
    store(0x2141, 0); store(0x2140, len(data)+1)
    label("spc_ack"); word(0xad, 0x2140); emit(0xc9, 0x55); branch(0xd0, "spc_ack")
    # Stable, unmistakable two-color heartbeat after SPC boot, switched
    # every 30 vblanks. It is also observable by uninstrumented release.
    label("green"); backdrop(0xe0, 0x03); emit(0xa2, 30, 0)
    label("g_on"); word(0xad, 0x4212); branch(0x10, "g_on")
    label("g_off"); word(0xad, 0x4212); branch(0x30, "g_off")
    emit(0xca); branch(0xd0, "g_on")
    label("blue"); backdrop(0, 0x7c); emit(0xa2, 30, 0)
    label("b_on"); word(0xad, 0x4212); branch(0x10, "b_on")
    label("b_off"); word(0xad, 0x4212); branch(0x30, "b_off")
    emit(0xca); branch(0xd0, "b_on"); branch(0x80, "green")
    label("data"); image.extend(data)
    for i, name, relative in patches:
        dst = labels[name]
        if relative:
            offset = dst - (START+i+1)
            assert -128 <= offset <= 127
            image[i] = offset & 255
        else:
            struct.pack_into("<H", image, i, dst)
    rom = image + bytes(32768-len(image))
    assert len(TITLE) == 21
    rom[0x7fc0:0x7fd5] = TITLE
    rom[0x7fd5:0x7fdc] = bytes([0x20, 0, 5, 0, 1, 0x33, 0])
    # Complement + checksum bytes always contribute 510 to the sum.
    checksum = (sum(rom) + 510) & 0xffff
    struct.pack_into("<HH", rom, 0x7fdc, checksum ^ 0xffff, checksum)
    # Interrupts are disabled; populate all vectors and reset with valid ROM address.
    for i in range(0x7fe0, 0x8000, 2):
        struct.pack_into("<H", rom, i, START)
    # Recompute after vector writes.
    rom[0x7fdc:0x7fe0] = bytes(4)
    checksum = (sum(rom) + 510) & 0xffff
    struct.pack_into("<HH", rom, 0x7fdc, checksum ^ 0xffff, checksum)
    return rom

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(make_rom())
