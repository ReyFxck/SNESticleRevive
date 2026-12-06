#!/usr/bin/env python3
"""Summarize GSU diagnostics; raw ticks are host timer units, not GSU clocks."""
import argparse
import collections
import re
from pathlib import Path


def sum_tuples(rows):
    return [sum(values) for values in zip(*rows)] if rows else []


def analyze(log):
    work = [int(n) for n in re.findall(r"\[snes-gsu-work\] retired=(\d+)", log)]
    blocks = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-block\] enabled=(\d+) runs=(\d+) retired=(\d+)", log)]
    print(f"GSU report windows: {len(work)}; retired: {sum(work):,}")
    if blocks and len(blocks) == len(work):
        _, runs, retired = sum_tuples(blocks)
        print(f"Cached blocks: {runs:,} runs; {retired:,} retired; "
              f"{100 * retired / max(sum(work), 1):.2f}% coverage")
    elif blocks:
        print("Incomplete block/work reports; coverage unavailable")
    wide = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-wide\] runs=(\d+) retired=(\d+) store-runs=(\d+) store-retired=(\d+)"
        r" trace-unavailable=(\d+) trace-overflow=(\d+)", log)]
    if wide and len(wide) == len(work):
        runs, retired, stores, store_ops, unknown, overflow = sum_tuples(wide)
        print(f"Wide blocks: {runs:,} runs; {retired:,} retired ({100*retired/max(sum(work),1):.2f}%)")
        print(f"Timed store blocks: {stores:,} runs; {store_ops:,} retired ({100*store_ops/max(sum(work),1):.2f}%)")
        print(f"Trace samples unavailable={unknown:,}, table overflow={overflow:,}")
    kernels = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-kernels\] exact-store-runs=(\d+) exact-store-retired=(\d+)"
        r" plot-runs=(\d+) plot-retired=(\d+)", log)]
    if kernels and len(kernels) == len(work):
        sr, si, pr, pi = sum_tuples(kernels)
        print(f"Exact STW/INC/LOOP/INC: {sr:,} runs; {si:,} retired ({100*si/max(sum(work),1):.2f}%)")
        print(f"Exact LOOP/PLOT: {pr:,} runs; {pi:,} retired ({100*pi/max(sum(work),1):.2f}%)")
        print(f"Combined exact kernel coverage: {100*(si+pi)/max(sum(work),1):.2f}%")
    dispatch = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-dispatch\] fused=(\d+) fused-slow-fetch=(\d+)"
        r" outside-fetch=(\d+) line-fills=(\d+)", log)]
    if dispatch and len(dispatch) == len(work):
        fused, slow, outside, fills = sum_tuples(dispatch)
        print(f"Fused successor instructions: {fused:,} ({100*fused/max(sum(work),1):.2f}%), slow fetches={slow:,}")
        print(f"Uncached byte fetches={outside:,}; 16-byte cache fills={fills:,}")
        if blocks and len(blocks) == len(work):
            print(f"Block or fused coverage: {100*(fused+sum_tuples(blocks)[2])/max(sum(work),1):.2f}%")
    spans = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-register-span\] enabled=(\d+) runs=(\d+) retired=(\d+)", log)]
    if spans and len(spans) == len(work):
        _, runs, retired = sum_tuples(spans)
        print(f"Register spans: enabled windows={sum(s[0] for s in spans)}/{len(spans)}, "
              f"{runs:,} runs, {retired:,} retired ({100*retired/max(sum(work),1):.2f}%)")
        if blocks and dispatch and len(blocks) == len(dispatch) == len(work):
            specialized = sum_tuples(blocks)[2] + sum_tuples(dispatch)[0] + retired
            print(f"Block/fused/span coverage: {100*specialized/max(sum(work),1):.2f}%")
    motion = collections.defaultdict(list)
    for row in re.findall(
        r"\[snes-gsu-motion\] dir=(\d+) frames=(\d+) slow=(\d+) max=(\d+) "
        r"core=(\d+) gsu=(\d+) ppu=(\d+) retired=(\d+) outside=(\d+) fills=(\d+)", log):
        values = tuple(map(int, row))
        motion[values[0]].append(values[1:])
    if motion:
        print("\nPad 1 directions | frames | slow % | core ticks/frame | GSU ticks/frame | PPU ticks/frame | GSU ops/frame | outside/frame | fills/frame")
        for d in (0, 1):
            if d not in motion:
                continue
            n, slow, _, core, gsu, ppu, ops, outside, fills = sum_tuples(motion[d])
            if n:
                print(f"{'held' if d else 'none':16} {n:7,} {100*slow/n:6.1f} "
                      f"{core/n:12.1f} {gsu/n:12.1f} {ppu/n:12.1f} "
                      f"{ops/n:12.1f} {outside/n:12.1f} {fills/n:12.1f}")
        print("Direction held does not guarantee that the ship moved; menus and cutscenes are included.")
    attribution = [tuple(map(int, row)) for row in re.findall(
        r"\[ps2-late-attribution\] session=\d+ intervals=(\d+) core-over=(\d+) frontend-cross=(\d+) invalid=(\d+)", log)]
    if attribution:
        n, core, front, invalid = sum_tuples(attribution)
        print(f"Host deadline attribution: {n:,} intervals, core alone over={core:,}, "
              f"frontend crossed budget={front:,}, invalid nesting={invalid:,}")
    # Only compare direction-held and neutral frames within the same 120-frame
    # reporting window. Cross-scene averages can reverse the result.
    if len(motion.get(0, [])) == len(motion.get(1, [])):
        paired = [(a, b) for a, b in zip(motion.get(0, []), motion.get(1, []))
                  if a[0] and b[0]]
        if paired:
            n = sum(b[0] for _, b in paired)
            core_neutral = sum(a[3] / a[0] * b[0] for a, b in paired)
            core_held = sum(b[3] for _, b in paired)
            gsu_neutral = sum(a[4] / a[0] * b[0] for a, b in paired)
            gsu_held = sum(b[4] for _, b in paired)
            print(f"Same-window direction comparison: {len(paired)} windows, {n} held frames; "
                  f"core held/neutral={core_held/max(core_neutral,1):.3f}, "
                  f"GSU held/neutral={gsu_held/max(gsu_neutral,1):.3f}")
    raw_ops = collections.Counter()
    fetch_samples = re.findall(r"\[snes-gsu-fetch-sample\] outside=(\d+) fill=(\d+) top=([^\n]+)", log)
    if fetch_samples:
        print(f"Uncached slice samples={sum(int(a) for a,b,c in fetch_samples):,}; refill samples={sum(int(b) for a,b,c in fetch_samples):,}")
        for _, _, top in fetch_samples:
            for op, n in re.findall(r"([0-9A-F]{2}):(\d+)", top):
                raw_ops[op] += int(n)
        print("Uncached slice entry opcodes (sampled lower bounds):",
              ", ".join(f"{op}:{count:,}" for op,count in raw_ops.most_common(8) if count))
    traces = collections.Counter()
    for code, count, bank, pc in re.findall(
            r"\[snes-gsu-trace\] bytes=([0-9A-F]+) samples=(\d+) target=([0-9A-F]+):([0-9A-F]+)", log):
        traces[code] += int(count)
    if traces:
        print("\nMost common verified cached loop bytes (top-six per-window lower bounds):")
        for code, count in traces.most_common(12):
            print(f"{code:16} {count:10,} samples")
    sync = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-sync\] active/idle/batch calls=(\d+)/(\d+)/(\d+) ticks=(\d+)/(\d+)/(\d+)", log)]
    if sync:
        a = sum_tuples(sync)
        print("\nGSU sync type | calls | ticks/call | share of measured GSU ticks")
        for i, name in enumerate(("active", "idle", "batch")):
            print(f"{name:16} {a[i]:12,} {a[i+3]/max(a[i],1):12.2f} {100*a[i+3]/max(sum(a[3:]),1):12.2f}%")
        if len(sync) == len(work) and sum(work):
            print(f"Measured GSU ticks/retired: {sum(a[3:])/sum(work):.2f}")
    slices = [tuple(map(int, row)) for row in re.findall(
        r"\[snes-gsu-slice-cost\].*?samples=(\d+)/(\d+)/(\d+)/(\d+)"
        r" ticks=(\d+)/(\d+)/(\d+)/(\d+) retired=(\d+)/(\d+)/(\d+)/(\d+)", log)]
    if slices:
        counts = sum_tuples(slices)
        print("\nSlice entry class | samples | ticks/slice | ticks/retired")
        for i, label in enumerate(("cache", "RAM pending", "ROM pending", "cache miss")):
            n, ticks, ops = counts[i], counts[i+4], counts[i+8]
            if n:
                rate = f"{ticks / ops:.2f}" if ops else "n/a"
                print(f"{label:16} {n:10,} {ticks / n:12.2f} {rate:>14}")
            else:
                print(f"{label:16} {n:10,} {'n/a':>12} {'n/a':>14}")
    stages = collections.defaultdict(list)
    for name, calls, samples, ticks in re.findall(
        r"\[snes-gsu-stage\] name=([\w-]+) calls=(\d+) samples=(\d+) ticks=(\d+)", log):
        stages[name].append((int(calls), int(samples), int(ticks)))
    if stages:
        print("\nStage | calls | samples | ticks/sample | estimated ticks")
        estimates = []
        for name, rows in stages.items():
            calls, samples, ticks = sum_tuples(rows)
            avg = ticks / samples if samples else None
            estimate = avg * calls if avg is not None else None
            estimates.append((estimate, name, calls, samples, avg))
        for estimate, name, calls, samples, avg in sorted(
                estimates, key=lambda x: x[0] if x[0] is not None else -1, reverse=True):
            mean = f"{avg:.2f}" if avg is not None else "n/a"
            cost = f"{estimate:,.0f}" if estimate is not None else "n/a"
            print(f"{name:16} {calls:12,} {samples:10,} {mean:>13} {cost:>17}")
        print("Stage times overlap: do not add them. Low sample counts are noisy.")
    totals = [int(x) for x in re.findall(r"\[snes-gsu-opcode-total\] retired=(\d+)", log)]
    if totals:
        print("\nOpcode histogram:", "matches work counters" if totals == work else
              "incomplete or different windows; inspect capture")
    elif not work:
        print("No compatible GSU report found.")
    print("Compare identical scenes, device and diagnostics mode; do not mix diag1 and diag2.")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("log", type=Path)
    a = p.parse_args()
    analyze(a.log.read_text(errors="replace"))
