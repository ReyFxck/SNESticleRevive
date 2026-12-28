#!/usr/bin/env python3
"""Compare only identical native GSU source-frame windows after a load.

The pad pulse that requests a checkpoint is wall-time based; it can occur
at a different boot frame on different PCSX2 runs. The native core emits
a fresh counter epoch on successful restore and a source-frame endpoint
on each GSU report. No inference from wall time or rendered FPS.
"""
import argparse
import json
from pathlib import Path
import re

LOAD = re.compile(r"\[snes-gsu-checkpoint\] loaded-frame=(\d+)")
STATE = re.compile(r"\[snes-core-state\] (cpu pc/p/e/signal=[0-9A-Fa-f/]+ spc pc/psw=[0-9A-Fa-f/]+)")
MOTION = re.compile(
    r"\[snes-gsu-motion\] dir=(\d+) frames=(\d+) slow=(\d+) max=(\d+) "
    r"core=(\d+) gsu=(\d+) ppu=(\d+) retired=(\d+) outside=(\d+) fills=(\d+) source-end=(\d+)"
)
EE_TICKS_PER_MS = 294912
JIT = re.compile(r"\[snes-gsu-jit\] enabled=(\d+) runs=(\d+) retired=(\d+) compiled=(\d+)")
JIT_COST = re.compile(r"\[snes-gsu-jit-cost\] probes=(\d+) ")


def parse(text):
    loaded = None
    rows = {}
    pending = {}
    state = None
    report_end = None
    for line in text.splitlines():
        m = LOAD.search(line)
        if m:
            loaded = int(m[1])
            rows, pending, state = {}, {}, None
            report_end = None
            continue
        m = STATE.search(line)
        if m:
            state = m[1]
            report_end = None
        if report_end is not None:
            m = JIT.search(line)
            if m:
                enabled, runs, retired, compiled = map(int, m.groups())
                if "jit" in rows[report_end] or retired > rows[report_end]["retired"]:
                    raise ValueError("invalid native JIT report")
                rows[report_end]["jit"] = dict(enabled=enabled, runs=runs,
                                              retired=retired, compiled=compiled)
            m = JIT_COST.search(line)
            if m:
                rows[report_end]["jit_probes"] = int(m[1])
        m = MOTION.search(line)
        if not m or loaded is None:
            continue
        d, frames, _, _, core, gsu, ppu, retired, _, _, end = map(int, m.groups())
        if end <= loaded or d not in (0, 1):
            continue
        if d in pending.get(end, {}):
            raise ValueError("duplicate direction in native GSU window")
        pair = pending.setdefault(end, {})
        pair[d] = (frames, core, gsu, ppu, retired)
        if len(pair) == 2:
            frames, core, gsu, ppu, retired = map(sum, zip(pair[0], pair[1]))
            if not frames or not state:
                raise ValueError("missing frame count or CPU/SPC checkpoint")
            rows[end] = dict(first=end-frames+1, end=end, frames=frames,
                             core=core, gsu=gsu, ppu=ppu, retired=retired,
                             state=state, held=pair[1][0])
            report_end = end
            del pending[end]
    if loaded is None or not rows:
        raise ValueError("no successful SuperFX load and complete source-frame windows")
    return loaded, rows


def compare(a, b, skip=0, limit=None):
    load_a, a = parse(a)
    load_b, b = parse(b)
    if load_a != load_b:
        raise ValueError("different saved source frames")
    ends = sorted(a.keys() & b.keys())
    if not ends or ends[0] != load_a + a[ends[0]]["frames"]:
        raise ValueError("no aligned initial post-load windows")
    ends = ends[skip:]
    if limit is not None:
        ends = ends[:limit]
    if not ends:
        raise ValueError("no comparable source windows")
    previous = a[ends[0]]["first"] - 1
    for end in ends:
        x, y = a[end], b[end]
        if x["first"] != previous+1 or any(x[k] != y[k] for k in
                ("first", "frames", "retired", "state", "held")):
            raise ValueError(f"mismatched native workload at source frame {end}")
        previous = end
    def totals(rows):
        frames = sum(rows[e]["frames"] for e in ends)
        result = dict(frames=frames, retired=sum(rows[e]["retired"] for e in ends),
                    **{f"{k}_ms": sum(rows[e][k] for e in ends)/frames/EE_TICKS_PER_MS
                       for k in ("core", "gsu", "ppu")})
        # This is the core cycle budget, not display FPS, CPU utilization,
        # or a guarantee of the speed after optimizing one component.
        result["non_gsu_ms"] = result["core_ms"] - result["gsu_ms"]
        result["core_capacity_fps"] = 1000/result["core_ms"] if result["core_ms"] else None
        result["gsu_budget_60hz_ms"] = 1000/60 - result["non_gsu_ms"]
        if all("jit" in rows[e] and "jit_probes" in rows[e] for e in ends):
            jit = {k: sum(rows[e]["jit"][k] for e in ends)
                   for k in ("runs", "retired", "compiled")}
            jit["probes"] = sum(rows[e]["jit_probes"] for e in ends)
            jit["coverage_pct"] = (100*jit["retired"]/result["retired"]
                                   if result["retired"] else None)
            result["jit"] = jit
        else:
            result["jit"] = None
        return result
    return dict(loaded_frame=load_a, first=a[ends[0]]["first"], end=ends[-1],
                checkpoints=len(ends), reference=totals(a), candidate=totals(b))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("reference", type=Path)
    p.add_argument("candidate", type=Path)
    p.add_argument("--skip", type=int, default=0, help="omit N initial complete windows")
    p.add_argument("--limit", type=int, help="use at most N common windows")
    args = p.parse_args()
    if args.skip < 0 or (args.limit is not None and args.limit < 1):
        p.error("invalid window selection")
    try:
        result = compare(args.reference.read_text(errors="replace"),
                         args.candidate.read_text(errors="replace"), args.skip, args.limit)
    except ValueError as exc:
        p.error(str(exc))
    print(json.dumps(result, indent=2))
