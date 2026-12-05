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
