#!/usr/bin/env python3
"""Compare batched 16-bit BIT GO waits against the scalar S-CPU (synthetic ROMs only)."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
from test_superfx_native_poll import fixture


def make_bit_rom(title, delay, speed, unmask, tay, transition=False):
    rom, _ = fixture(title, delay, speed, unmask, cpu_irq=transition)
    # Recover the bootstrap's literal WRAM stores, then replace only the
    # poll sequence; all other cartridge RAM/ROM checks stay intact.
    wram = bytearray()
    pos = 5
    handler = bytearray()
    while rom[pos] == 0xa9 and rom[pos + 2] == 0x8f:
        addr=rom[pos+3]|(rom[pos+4]<<8)
        if addr==len(wram):
            wram.append(rom[pos+1])
        else:
            handler.extend(rom[pos:pos+6])
        pos += 6
    assert rom[pos:pos+4] == b"\x5c\x00\x00\x7e"
    if transition:
        # Start with GSU interrupt masked; change CFGR during the active
        # job with CPU IRQ enabled. The quantum must exit at the write,
        # then preserve STOP delivery and the pending handler's timing.
        config=wram.index(bytes([0xa9,0,0x8d,0x37,0x30]))
        wram[config+1]=0x80
        start=wram.index(bytes([0xa9,0x84,0x8d,0x1f,0x30]))+5
        wram[start:start]=bytes([0xea]*4+[0xa9,0,0x8d,0x37,0x30])
    old = bytes([0xad,0x30,0x30,0x29,0x20,0xd0,0xf9])
    at = wram.index(old)
    replacement = bytes([0xc2,0x20,0xa9,0x20,0]) + (b"\xa8" if tay else b"") + bytes([0x2c,0x30,0x30,0xd0,0xfb,0xe2,0x20])
    wram[at:at+len(old)] = replacement
    boot = bytearray([0x78,0x18,0xfb,0xe2,0x30])
    for i, byte in enumerate(wram):
        boot.extend((0xa9,byte,0x8f,i&255,i>>8,0x7e))
    boot.extend(handler)
    boot.extend((0x5c,0,0,0x7e))
    assert len(boot)<0x400
    rom[:len(boot)] = boot
    return rom


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("before",type=Path)
    p.add_argument("after",type=Path)
    p.add_argument("--require-batch",action="store_true")
    args=p.parse_args()
    total=0
    batches=0
    transitions=0
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        for title in (b"STAR FOX SYNTH TEST",b"SUPERFX SYNTH TEST"):
            for speed in (0,1):
                for unmask in (False,True):
                    for tay in (False,True):
                        variants=[(delay,False) for delay in range(4)]
                        if unmask: variants.extend((delay,True) for delay in range(4))
                        for delay,transition in variants:
                            path=root/"synthetic.sfc"
                            path.write_bytes(make_bit_rom(title,delay,speed,unmask,tay,transition))
                            previous=None
                            for label,exe in (("before",args.before),("after",args.after)):
                                sram=root/"zero.srm";sram.write_bytes(bytes(0x8000))
                                trace=root/(label+".jsonl")
                                proc=subprocess.run([str(exe.resolve()),"run","--rom",str(path),"--sram",str(sram),
                                    "--frames","32","--trace",str(trace),"--quiet"],check=True,capture_output=True,text=True)
                                frames=[json.loads(x) for x in trace.read_text().splitlines() if '"type":"frame"' in x]
                                assert len(frames)==32
                                stable=[{k:v for k,v in f.items() if k!="core_ns"} for f in frames]
                                if previous is not None:
                                    for n,(ref,got) in enumerate(zip(previous,stable)):
                                        differences={k:(ref.get(k),got.get(k)) for k in ref.keys()|got.keys() if ref.get(k)!=got.get(k)}
                                        assert not differences,(title,speed,unmask,tay,delay,transition,n,differences)
                                    for value in re.findall(r"native-wram-ops=\d+ batched=(\d+)",proc.stdout+proc.stderr):
                                        batches+=int(value)
                                previous=stable
                            total+=len(frames)
                            if transition: transitions+=len(frames)
    if args.require_batch:
        assert batches>100,batches
    print(f"PASS: {total} matching BIT-poll frame checkpoints; {batches} batched opcodes observed; {transitions} CFGR transition checkpoints")


if __name__=="__main__":
    main()
