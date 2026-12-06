#!/usr/bin/env python3
"""Full-core A/B tests of dense prefixes, uncached fetch and RAM traffic."""
import argparse
import json
import re
import statistics
import subprocess
import tempfile
from pathlib import Path
from test_superfx_pipeline_pairs import pair_rom

BODIES = {
    "prefix-alu": bytes([0xb3, 0x14, 0x55, 0x24, 0x3e, 0x51, 0x25, 0x3d, 0x67,
                         0x20, 0x13, 0x3f, 0x75, 1, 0xd2, 0xb4, 0x04]),
    "ram-mixed": bytes([0xb3, 0x31, 0xd1, 0x3d, 0x31, 0xd1, 0x24, 0x41, 0xd1,
                        0x3d, 0x45, 0x04, 0x3e, 0x56, 0x31, 0xd1]),
    "operands": bytes([0xf3, 0x34, 0x12, 0x3d, 0xf4, 0, 0x04, 0x3e,
                       0xf3, 0, 0x04, 0xa2, 0xfe, 0x25, 0x53, 0x01]),
}

def fixture(speed, name, cached, finite=False, irq=False):
    rom = pair_rom(speed, False, finite, irq, irq)
    code = bytearray([2 if cached else 1, 0xf0, 0x5a, 0xa5, 0xf1, 0, 0x80,
                      0xfc, 0xff, 0xff, 0xfd, 0x0d, 0x84])
    code.extend(BODIES[name])
    if finite:
        code.extend([0x3c, 0x01, 0x00])
    else:
        # Explicit BRA delay slot, no changes to GO or program bank.
        code.extend([0x05, (13 - (len(code) + 2)) & 255, 0x01])
    rom[0x400:0x400 + len(code)] = code
    return rom

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--diag", type=Path)
    p.add_argument("--bench", action="store_true")
    a = p.parse_args()
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / n for n in ("dispatch.sfc", "zero.srm", "trace.jsonl"))
        for speed in (0, 1):
            for cached in (False, True):
                for name in BODIES:
                    variants = [(False, False)] if a.bench else [(False, False), (True, False), (False, True)]
                    for finite, irq in variants:
                        rom.write_bytes(fixture(speed, name, cached, finite, irq))
                        frames = 180 if a.bench else 12
                        prior = None
                        times = [[], []]
                        for i in range(5 if a.bench else 1):
                            for j in ((0, 1) if i % 2 == 0 else (1, 0)):
                                exe = (a.before, a.after)[j]
                                sram.write_bytes(bytes(0x8000))
                                subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                                    "--sram", str(sram), "--frames", str(frames),
                                    "--trace", str(trace), "--quiet"], check=True,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                                rows = [json.loads(x) for x in trace.read_text().splitlines()
                                        if '"type":"frame"' in x]
                                assert len(rows) == frames
                                state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                                if prior is not None:
                                    assert state == prior, (speed, name, cached, finite, irq, i, j)
                                prior = state
                                times[j].append(sum(row["core_ns"] for row in rows[30:]))
                        total += frames
                        if a.bench:
                            x, y = map(statistics.median, times)
                            print(f"{name} cache={cached} CLSR={speed}: {x/1e6:.2f} -> {y/1e6:.2f} ms ({100*(x-y)/x:+.2f}% less time)", flush=True)
                    if a.diag:
                        rom.write_bytes(fixture(speed, name, cached))
                        sram.write_bytes(bytes(0x8000))
                        log = subprocess.check_output([str(a.diag.resolve()), "run", "--rom", str(rom),
                            "--sram", str(sram), "--frames", "240", "--quiet"], text=True, stderr=subprocess.STDOUT)
                        stats = [tuple(map(int, m)) for m in re.findall(
                            r"\[snes-gsu-dispatch\] fused=(\d+) fused-slow-fetch=(\d+) outside-fetch=(\d+) line-fills=(\d+)", log)]
                        assert stats
                        totals = [sum(x) for x in zip(*stats)]
                        assert totals[0] > 0
                        if not cached: assert totals[1] and totals[2], (name, speed, totals)
                        print(f"{name} cache={cached} CLSR={speed}: fused/slow/outside/fills={totals}", flush=True)
        print(f"PASS: {total} matching dispatch full-core checkpoints")

if __name__ == "__main__":
    main()
