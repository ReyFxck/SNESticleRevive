#!/usr/bin/env python3
"""Interleaved active-GSU polling benchmark, validating deterministic traces."""
import argparse
import json
import statistics
import subprocess
import tempfile
from pathlib import Path
from test_superfx_batched_events import make_event_rom


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / x for x in ("poll.sfc", "zero.srm", "trace.jsonl"))
        for speed in (0, 1):
            rom.write_bytes(make_event_rom(speed, 0, False, False))
            times = [[], []]
            prior = None
            for i in range(7):
                for j in ((0, 1) if i % 2 == 0 else (1, 0)):
                    exe = (a.before, a.after)[j]
                    sram.write_bytes(bytes(0x8000))
                    subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                                    "--sram", str(sram), "--frames", "240",
                                    "--trace", str(trace), "--quiet"], check=True,
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                    rows = [json.loads(x) for x in trace.read_text().splitlines()
                            if '"type":"frame"' in x]
                    state = [{k:v for k,v in row.items() if k != "core_ns"} for row in rows]
                    assert len(rows) == 240 and rows[-1]["cpu_pc"].startswith("7E"), rows[-1]
                    if prior is not None:
                        assert state == prior, (speed, i, j)
                    prior = state
                    times[j].append(sum(row["core_ns"] for row in rows[60:]))
            before, after = map(statistics.median, times)
            print(f"Active GO polling CLSR={speed}: {before/1e6:.2f} -> {after/1e6:.2f} ms ({100*(before-after)/before:+.2f}% less time)", flush=True)


if __name__ == "__main__":
    main()
