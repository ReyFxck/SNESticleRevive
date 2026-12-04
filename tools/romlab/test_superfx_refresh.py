#!/usr/bin/env python3
"""Synthetic beam polling regression; compare old and new ROM Lab builds."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import zlib

def fixture(delay, padding, target=0x5a, upper=0x64, superfx=True):
    rom = bytearray([0xff]) * 0x8000
    rom[0x7fbd] = 5
    rom[0x7fc0:0x7fe0] = bytes(32)
    rom[0x7fc0:0x7fd5] = b"BEAM POLL SYNTH".ljust(21,b" ")
    rom[0x7fd5:0x7fdc] = bytes([0x20, 0x15 if superfx else 0x02, 5, 5, 1, 0x33, 0])
    rom[0x7fdc:0x7fe0] = bytes([0xcb,0xed,0x34,0x12])
    rom[0x7ffc:0x7ffe] = b"\x00\x80"
    code = bytearray([0x78, 0xe2, 0x30, 0xad,0x3f,0x21]) # SEI, SEP, reset flips
    code += bytes([0xea])*delay
    loop = len(code)
    # Latch H, read both bytes, reject high half and values outside window.
    code += bytes([0xad,0x37,0x21,0xae,0x3c,0x21,0xad,0x3c,0x21,0x29,1])
    def branch(op):
        code.extend((op,(loop-len(code)-2)&255))
    branch(0xd0)
    code += bytes([0xe0,target])
    branch(0x90)
    code += bytes([0xe0,upper])
    if padding:
        # Deliberately vary the cadence of unsuccessful low/high polling.
        code += bytes([0xea])*padding
    branch(0xb0)
    code += bytes([0xa9,0x5a,0x8f,0,0,0x70,0xdb])
    rom[:len(code)] = code
    return rom

def run(exe, root, data, frames=4):
    path=root/'beam.sfc'; trace=root/'trace.jsonl'; zero=root/'zero.srm'
    path.write_bytes(data); zero.write_bytes(bytes(0x8000))
    subprocess.run([str(exe.resolve()),'run','--rom',str(path),'--sram',str(zero),
                    '--frames',str(frames),'--trace',str(trace)],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    result=[json.loads(i) for i in trace.read_text().splitlines() if '"type":"frame"' in i][-1]
    expect=bytearray(0x8000); expect[0]=0x5a
    return int(result['sram'],16)==zlib.crc32(expect)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('romlab',type=Path)
    parser.add_argument('--before',type=Path)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        failed=[]
        for d in range(16):
            for p in range(8):
                data=fixture(d,p)
                if not run(args.romlab,root,data): failed.append((d,p))
        assert not failed, failed
        print('PASS: 128 synthetic beam polling phases')
        if args.before:
            stalled=[(d,p) for d in range(16) for p in range(8)
                     if not run(args.before,root,fixture(d,p))]
            print('Before: stalled phases:', stalled)
if __name__=='__main__': main()
