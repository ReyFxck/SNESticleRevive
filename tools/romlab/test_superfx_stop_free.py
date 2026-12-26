#!/usr/bin/env python3
"""Verify unmasked GSU IRQ horizons and invalidation by S-CPU bus writes."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
from test_superfx_bus import make_rom


def fixture(title, speed, alignment, variant):
    rom, _ = make_rom(title)
    # GSU code: CACHE; IWT R12/R13/R1/R0; STW/INC/LOOP/INC; STOP.
    # All code and data are invented for this test.
    entry = 0x9000
    target = entry + 13
    count = 140 + alignment * 19
    gsu = bytearray([0x02, 0xfc, count & 255, count >> 8,
                     0xfd, target & 255, target >> 8,
                     0xf1, 0, 2, 0xf0, 0xab, 0xcd,
                     0x31, 0xd1, 0x3c, 0xd1, 0])
    rom[0x1000:0x1000+len(gsu)] = gsu
    code = bytearray([0xea] * alignment + [0x58])  # CLI (native mode)
    def reg(addr, value):
        code.extend((0xa9, value, 0x8d, addr & 255, addr >> 8))
    def incs(n):
        code.extend((0xee, 0x00, 0x1f) * n)

    for address in (0x1f00, 0x1f01, 0x1f02):
        reg(address, 0)
    reg(0x3037, 0)
    reg(0x3039, speed)
    reg(0x303a, 0x18)
    reg(0x3034, 0)
    reg(0x301e, entry & 255)
    reg(0x301f, entry >> 8)
    # Independent CPU work while GO is active. The IRQ handler captures
    # the exact marker that was visible on its entry, not just IRQ count.
    incs(5 + alignment)
    if variant == 'counter':
        reg(0x3018, 1)
        reg(0x3019, 0)
    elif variant == 'cache':
        reg(0x310d, 0)  # replace live STW with STOP
    elif variant == 'clock':
        reg(0x3039, 1-speed)
    elif variant == 'bank':
        reg(0x3034, 0)  # force live cache invalidation/refill
    elif variant == 'shared':
        reg(0x303a, 0x10)
        code.extend((0xa9, 0x42, 0x8f, 0, 2, 0x70))
        code.extend((0xaf, 0, 2, 0x70))
    elif variant == 'wai':
        code.append(0xcb)
    incs(26)
    code.extend((0xad, 0x30, 0x30, 0x29, 0x20, 0xd0, 0xf9))
    reg(0x303a, 0)
    # Copy IRQ marker/count into SRAM so a different delivery boundary
    # cannot be hidden by later register restoration.
    for src, dst in ((0x1f01,0x100),(0x1f02,0x101)):
        code.extend((0xad, src & 255, src >> 8, 0x8f, dst & 255, dst >> 8, 0x70))
    code.append(0xdb)
    handler = bytes([0x48, 0xad,0x00,0x1f, 0x8d,0x01,0x1f,
                     0xee,0x02,0x1f, 0xad,0x31,0x30, 0x68,0x40])
    boot = bytearray([0x78,0x18,0xfb,0xe2,0x30])
    for base, part in ((0, code),(0x300, handler)):
        for i, value in enumerate(part,base):
            boot.extend((0xa9,value,0x8f,i&255,i>>8,0x7e))
    boot.extend((0x5c,0,0,0x7e))
    assert len(boot) < 0x1000 and len(code) < 0x300
    rom[:len(boot)] = boot
    rom[0x7fee:0x7ff0] = bytes((0,3))
    return rom


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('before',type=Path); p.add_argument('after',type=Path)
    args=p.parse_args()
    checked=quanta=0
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        for title in (b'STAR FOX SYNTH TEST',b'SUPERFX SYNTH TEST'):
            for speed in (0,1):
                for align in range(4):
                    for variant in ('plain','counter','cache','clock','bank','shared','wai'):
                        path=root/'test.sfc'
                        path.write_bytes(fixture(title,speed,align,variant))
                        frames=[]
                        for exe in (args.before,args.after):
                            sram=root/'zero.srm';sram.write_bytes(bytes(0x8000))
                            trace=root/'trace.jsonl'
                            run=subprocess.run([str(exe.resolve()),'run','--rom',str(path),
                                                '--sram',str(sram),'--frames','32',
                                                '--trace',str(trace),'--quiet'],
                                               check=True,capture_output=True,text=True)
                            rows=[json.loads(x) for x in trace.read_text().splitlines()
                                  if '"type":"frame"' in x]
                            assert len(rows)==32
                            frames.append([{k:v for k,v in x.items() if k!='core_ns'} for x in rows])
                            if exe==args.after:
                                quanta+=sum(map(int,re.findall(r'\[snes-gsu-stop-free\] quanta=(\d+)',run.stdout+run.stderr)))
                        for n,(a,b) in enumerate(zip(*frames)):
                            diff={k:(a.get(k),b.get(k)) for k in a.keys()|b.keys() if a.get(k)!=b.get(k)}
                            assert not diff,(title,speed,align,variant,n,diff)
                        checked+=32
    assert quanta>100,quanta
    print(f'PASS: {checked} unmasked IRQ checkpoints, {quanta} STOP-free quanta')


if __name__=='__main__':
    main()
