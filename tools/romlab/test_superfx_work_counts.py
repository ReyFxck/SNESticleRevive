#!/usr/bin/env python3
"""Verify light GSU retirement counters against deep instruction counters."""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path
from test_superfx_batched_events import make_event_rom
from test_superfx_ram_pages import fixture as shared_ram_fixture
from test_superfx_pipeline_pairs import pair_rom
from test_superfx_wide_loops import wide_rom, BODIES
from test_superfx_dispatch import fixture as dispatch_rom, BODIES as DISPATCH_BODIES


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("light", type=Path)
    p.add_argument("deep", type=Path)
    a = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom = root / "test.sfc"
        sram = root / "test.srm"
        total = 0
        fixtures = [(f"CLSR={speed}", make_event_rom(speed, 0, False, False))
                    for speed in (0, 1)]
        for speed in (0, 1):
            fixtures.append((f"cached-loop CLSR={speed}", pair_rom(speed, False, False)))
        for speed in (0, 1):
            for name in BODIES:
                fixtures.append((f"wide {name} CLSR={speed}", wide_rom(speed, name)))
        for speed in (0, 1):
            for cached in (False, True):
                for name in DISPATCH_BODIES:
                    fixtures.append((f"dispatch {name} cache={cached} CLSR={speed}",
                                     dispatch_rom(speed, name, cached)))
        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            data, _, _ = shared_ram_fixture(title)
            fixtures.append((title.decode(), data))
        for name, data in fixtures:
            rom.write_bytes(data)
            results = []
            for exe in (a.light, a.deep):
                sram.write_bytes(bytes(0x8000))
                proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                                       "--sram", str(sram), "--frames", "240", "--quiet"],
                                      text=True, capture_output=True, check=True)
                log = proc.stdout + proc.stderr
                counts = list(map(int, re.findall(
                    r"\[snes-gsu-work\] retired=(\d+)", log)))
                assert counts and sum(counts) > 0
                assert len(re.findall(r"\[snes-gsu-next\]", log)) == 2 * len(counts)
                deep_counts = list(map(int, re.findall(r"\[snes-gsu\] ins=(\d+)", log)))
                block = [(int(enabled), int(runs), int(retired)) for enabled, runs, retired in re.findall(
                    r"\[snes-gsu-block\] enabled=(\d+) runs=(\d+) retired=(\d+)", log)]
                assert len(block) == len(counts)
                assert all(0 <= retired <= count and (runs > 0) == (retired > 0)
                           for (_, runs, retired), count in zip(block, counts))
                if name.startswith("cached-loop") and block[0][0]:
                    assert sum(row[2] for row in block) > 100, block
                wide = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-wide\] runs=(\d+) retired=(\d+) store-runs=(\d+) store-retired=(\d+)", log)]
                assert len(wide) == len(counts)
                assert all(0 <= sr <= wr <= br and sn <= wn <= bn
                           for (wn, wr, sn, sr), (_, bn, br) in zip(wide, block))
                kernels = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-kernels\] exact-store-runs=(\d+) exact-store-retired=(\d+) plot-runs=(\d+) plot-retired=(\d+)", log)]
                assert len(kernels) == len(counts)
                assert all(es <= sr and en <= sn and es + pr <= wr and en + pn <= wn
                           for (en, es, pn, pr), (wn, wr, sn, sr) in zip(kernels, wide))
                dispatch = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-dispatch\] fused=(\d+) fused-slow-fetch=(\d+) outside-fetch=(\d+) line-fills=(\d+)", log)]
                assert len(dispatch) == len(counts)
                assert all(slow <= fused and fused + retired <= total
                           for (fused, slow, _, _), (_, _, retired), total in zip(dispatch, block, counts))
                spans = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-register-span\] enabled=(\d+) runs=(\d+) retired=(\d+)", log)]
                assert len(spans) == len(counts)
                assert all((runs > 0) == (retired > 0) and
                           (enabled or not retired) and retired + fused + blocked <= total
                           for (enabled, runs, retired), (fused, _, _, _), (_, _, blocked), total
                           in zip(spans, dispatch, block, counts))
                entry = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-entry-sample\] n=(\d+) next-cache=(\d+)", log)]
                fetch = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-fetch-sample\] outside=(\d+) fill=(\d+)", log)]
                assert len(fetch) == len(entry) == len(counts)
                assert all(outside + fill == total - hits for (outside, fill), (total, hits) in zip(fetch, entry))
                if exe == a.deep:
                    assert deep_counts == counts, (deep_counts, counts)
                    opcode_counts = list(map(int, re.findall(r"\[snes-gsu-opcode-total\] retired=(\d+)", log)))
                    assert opcode_counts == counts, (opcode_counts, counts)
                    stages = re.findall(r"\[snes-gsu-stage\] name=([\w-]+) calls=(\d+) samples=(\d+) ticks=(\d+)", log)
                    assert len(stages) == 11 * len(counts), len(stages)
                    assert all(int(samples) <= int(calls) for _, calls, samples, _ in stages)
                jit = [tuple(map(int, row)) for row in re.findall(
                    r"\[snes-gsu-jit\] enabled=(\d+) runs=(\d+) retired=(\d+)", log)]
                # Native leaves replace dispatch work, but never guest work.
                if jit:
                    assert len(jit) == len(counts)
                    assert all((runs > 0) == (native > 0) and (enabled or not native)
                               and native + fused + blocked + span <= total
                               for (enabled, runs, native), (fused, _, _, _),
                               (_, _, blocked), (_, _, span), total in
                               zip(jit, dispatch, block, spans, counts))
                results.append((counts, block, wide, kernels, dispatch, fetch))
                if exe == a.light:
                    native_enabled = any(row[0] for row in jit)
            assert results[0][0] == results[1][0], (name, results)
            if not native_enabled:
                assert results[0] == results[1], (name, results)
            total += sum(results[0][0])
        print(f"PASS: {total} retired GSU instructions counted exactly in diag1 and diag2")


if __name__ == "__main__":
    main()
