#!/usr/bin/env python3
"""Synthetic cached INC/LOOP/STW workloads; compare full-core traces."""
import argparse
import json
import statistics
import subprocess
import tempfile
from pathlib import Path

from test_superfx_batched_events import make_event_rom
from test_superfx_native_poll import fixture


def pair_rom(speed, stores, finite, nmi=False, irq=False):
    rom = fixture(b"SUPERFX SYNTH TEST", 0, speed, True)[0] if finite else make_event_rom(speed, 128, nmi, irq)
    # CACHE; IWT R0,#$a55a; IWT R1,#$8000; IWT R12,#$ffff;
    # IWT R13,#loop; INC R1; [STW (R1)]; LOOP; INC R1 (delay slot).
    # The written address increments, and each word exercises the RAM buffer.
    code = bytearray([0x02, 0xf0, 0x5a, 0xa5, 0xf1, 0, 0x80,
                      0xfc, 0xff, 0xff, 0xfd, 0x0d, 0x84,
                      0xd1])
    if stores:
        code.append(0x31)
    code.extend([0x3c, 0xd1])
    if finite:
        code.extend([0xf1, 0, 1, 0xf5, 0xaa, 0, 0xb5, 0x3d, 0x31, 0])
    else:
        # Reinitialize loop count and destination without clearing GO.
        # BRA uses a signed displacement relative to the next prefetch.
        code.extend([0x05, (1 - (len(code) + 2)) & 255, 0x01])
    rom[0x400:0x400+len(code)] = code
    return rom


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--bench", action="store_true")
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / x for x in ("pairs.sfc", "zero.srm", "trace.jsonl"))
        count = 0
        no_store_sram = {}
        for speed in (0, 1):
            for stores in (False, True):
                variants = [(False, False, False)] if a.bench else [(True, False, False), (False, False, False), (False, True, True)]
                for finite, nmi, irq in variants:
                    rom.write_bytes(pair_rom(speed, stores, finite, nmi, irq))
                    times = [[], []]
                    prior = None
                    frames = 180 if a.bench else 12
                    for i in range(5 if a.bench else 1):
                        for j in ((0, 1) if i % 2 == 0 else (1, 0)):
                            exe = (a.before, a.after)[j]
                            sram.write_bytes(bytes(0x8000))
                            subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                                            "--sram", str(sram), "--frames", str(frames),
                                            "--trace", str(trace), "--quiet"], check=True,
                                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                            rows = [json.loads(x) for x in trace.read_text().splitlines() if '"type":"frame"' in x]
                            state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                            assert len(rows) == frames
                            assert rows[-1]["cpu_pc"].startswith("7E") or (irq and rows[-1]["cpu_pc"].startswith("0001")), rows[-1]
                            key = (speed, finite, nmi, irq)
                            if stores:
                                assert rows[-1]["sram"] != no_store_sram[key], "expected GSU stores to change SRAM"
                            else:
                                no_store_sram[key] = rows[-1]["sram"]
                            if prior is not None:
                                assert state == prior, (speed, stores, finite, nmi, irq, i, j)
                            prior = state
                            times[j].append(sum(row["core_ns"] for row in rows[30:]))
                    count += frames
                    if a.bench:
                        before, after = map(statistics.median, times)
                        print(f"CLSR={speed} STW={stores}: {before/1e6:.2f} -> {after/1e6:.2f} ms ({100*(before-after)/before:+.2f}% less time)", flush=True)
        print(f"PASS: {count} matching full-core frame checkpoints")


if __name__ == "__main__":
    main()
