#!/usr/bin/env python3
"""Compare full-system traces while the S-CPU polls a long-running GSU job."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from test_superfx_bus import make_rom

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            rom, expected = make_rom(title)
            # A cached GSU job spans multiple frames while the 65816 runs
            # the original GO polling loop from WRAM, then the original
            # byte-store/STOP tail completes and hands RAM back to the CPU.
            gsu = bytes([0x02, 0xfc, 0xff, 0xff, 0xfd, 0x07, 0x84,
                         0xd8, 0xb8, 0x19, 0x55, 0x3c, 0x01,
                         0xf1, 0, 1, 0xf5, 0xaa, 0, 0xb5, 0x3d, 0x31, 0])
            rom[0x400:0x400 + len(gsu)] = gsu
            path = root / "game.sfc"
            path.write_bytes(rom)
            traces = []
            for label, exe in (("before", a.before), ("after", a.after)):
                sram = root / "zero.srm"
                sram.write_bytes(bytes(0x8000))
                trace = root / (label + ".jsonl")
                subprocess.run([str(exe.resolve()), "run", "--rom", str(path),
                                "--sram", str(sram), "--frames", "16", "--trace", str(trace),
                                "--quiet"], check=True, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
                frames = [json.loads(x) for x in trace.read_text().splitlines()
                          if '"type":"frame"' in x]
                assert len(frames) == 16
                assert int(frames[-1]["sram"], 16) == expected, (label, title, frames[-1])
                traces.append(trace)
            subprocess.run([str(a.after.resolve()), "diff", *map(str, traces)], check=True)
            print(title.decode(), ": 16 identical frame checkpoints")
if __name__ == "__main__":
    main()
