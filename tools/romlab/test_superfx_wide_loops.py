#!/usr/bin/env python3
"""Synthetic 2–8 byte GSU loops with delay slots, RAM writes and exact A/B traces."""
import argparse
import json
import re
import statistics
import subprocess
import tempfile
from pathlib import Path

from test_superfx_pipeline_pairs import pair_rom

BODIES = {
    "slot-word-2": bytes([0x3c, 0x31]),
    "slot-word-3": bytes([0xd1, 0x3c, 0x31]),
    "alu-4": bytes([0xd2, 0xd1, 0x3c, 0x01]),
    "alu-8": bytes([0x01, 0xd4, 0xe4, 0xd5, 0x01, 0xd1, 0x3c, 0xe5]),
    "plot-transparent": bytes([0x3c, 0x4c]),
    "plot-color": bytes([0x3c, 0x4c]),
    "word": bytes([0x31, 0xd1, 0x3c, 0xd1]),
    "byte": bytes([0x3d, 0x31, 0xd1, 0x3c, 0x01]),
    "prefix-word": bytes([0x20, 0x31, 0xd1, 0x3c, 0x01]),
    "prefix-byte": bytes([0x20, 0x3d, 0x31, 0xd1, 0x3c, 0xd0]),
}


def wide_rom(speed, name, finite=False, nmi=False, irq=False):
    rom = pair_rom(speed, False, finite, nmi, irq)
    code = bytearray(rom[0x400:0x40d])
    if name == "plot-color":
        code[11] += 1 # COLOR from default source R0 before loop
        code.append(0x4e)
    code.extend(BODIES[name])
    if finite:
        code.extend([0xf1, 0, 1, 0xf5, 0xaa, 0, 0xb5, 0x3d, 0x31, 0])
    else:
        code.extend([0x05, (1 - (len(code) + 2)) & 255, 0x01])
    rom[0x400:0x400 + len(code)] = code
    return rom


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--diag", type=Path, help="diag1 binary; require wide/store coverage and verify trace signatures")
    p.add_argument("--bench", action="store_true")
    p.add_argument("--only", nargs="+", choices=BODIES, help="select workloads")
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / x for x in ("wide.sfc", "zero.srm", "trace.jsonl"))
        checked = 0
        for speed in (0, 1):
            for name, body in BODIES.items():
                if a.only and name not in a.only:
                    continue
                variants = [(False, False, False)] if a.bench else [
                    (True, False, False), (False, False, False), (False, True, True)]
                for finite, nmi, irq in variants:
                    rom.write_bytes(wide_rom(speed, name, finite, nmi, irq))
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
                            rows = [json.loads(line) for line in trace.read_text().splitlines()
                                    if '"type":"frame"' in line]
                            assert len(rows) == frames
                            state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                            if prior is not None:
                                assert state == prior, (speed, name, finite, nmi, irq, i, j)
                            prior = state
                            times[j].append(sum(row["core_ns"] for row in rows[30:]))
                    checked += frames
                    if a.bench:
                        old, new = map(statistics.median, times)
                        print(f"{name} CLSR={speed}: {old/1e6:.2f} -> {new/1e6:.2f} ms ({100*(old-new)/old:+.2f}% less time)", flush=True)
                if a.diag:
                    rom.write_bytes(wide_rom(speed, name))
                    sram.write_bytes(bytes(0x8000))
                    log = subprocess.check_output([str(a.diag.resolve()), "run", "--rom", str(rom),
                        "--sram", str(sram), "--frames", "240", "--quiet"], text=True, stderr=subprocess.STDOUT)
                    stats = [tuple(map(int, m)) for m in re.findall(
                        r"\[snes-gsu-wide\] runs=(\d+) retired=(\d+) store-runs=(\d+) store-retired=(\d+)", log)]
                    assert stats
                    totals = [sum(x) for x in zip(*stats)]
                    assert totals[1] > 0, (name, speed, totals)
                    if not name.startswith(("alu", "plot")):
                        assert totals[3] > 0, (name, speed, totals)
                    if name == "word" or name.startswith("plot"):
                        kernels = [tuple(map(int, m)) for m in re.findall(
                            r"\[snes-gsu-kernels\] exact-store-runs=(\d+) exact-store-retired=(\d+) plot-runs=(\d+) plot-retired=(\d+)", log)]
                        assert kernels
                        assert sum(x[1 if name == "word" else 3] for x in kernels) > 0, (name, speed, kernels)
                    assert re.search(r"\[snes-gsu-trace\] bytes=" + body.hex().upper(), log), (name, speed)
                    print(f"{name} CLSR={speed}: wide={totals[1]:,} store={totals[3]:,} exact retired", flush=True)
        print(f"PASS: {checked} matching wide-loop full-core checkpoints")


if __name__ == "__main__":
    main()
