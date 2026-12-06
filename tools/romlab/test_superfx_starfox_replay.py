#!/usr/bin/env python3
"""Optional real-cartridge A/B regression test; no ROM or state is distributed."""
import argparse
import json
import re
import statistics
import subprocess
import tempfile
import zlib
from pathlib import Path


def run(exe, rom, *args):
    result = subprocess.run([str(exe.resolve()), "run", "--rom", str(rom.resolve()),
                             *map(str, args)], check=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    return result.stdout


def rows(path):
    return [json.loads(line) for line in path.read_text().splitlines()
            if '"type":"frame"' in line]


def compare(a, b, count):
    x, y = rows(a), rows(b)
    assert len(x) == len(y) == count, (len(x), len(y), count)
    for i, (old, new) in enumerate(zip(x, y)):
        assert {k:v for k,v in old.items() if k != "core_ns"} == {
            k:v for k,v in new.items() if k != "core_ns"}, (i, old, new)


def check_motion_report(log, expected):
    """Validate actual directional bucket counts if the binary emits them."""
    records = re.findall(r"\[snes-gsu-motion\] dir=(\d+) frames=(\d+) slow=(\d+) "
                         r"max=(\d+) core=(\d+) gsu=(\d+) ppu=(\d+) "
                         r"retired=(\d+) outside=(\d+) fills=(\d+)", log)
    if not records:
        return
    buckets = [0, 0]
    direction_work = 0
    for record in records:
        d, frames, slow, peak, core, gsu, ppu, retired, outside, fills = map(int, record)
        assert d in (0, 1) and slow <= frames
        if not frames:
            assert not any((slow, peak, core, gsu, ppu, retired, outside, fills))
        buckets[d] += frames
        direction_work += retired
    assert buckets == expected, (buckets, expected)
    work = sum(map(int, re.findall(r"\[snes-gsu-work\] retired=(\d+)", log)))
    assert direction_work == work, (direction_work, work)


def report_jit(log):
    stats = [list(map(int, x)) for x in re.findall(
        r"\[snes-gsu-jit\] enabled=(\d+) runs=(\d+) retired=(\d+) compiled=(\d+) misses=(\d+) rejected=(\d+) emitted-words=(\d+)", log)]
    if not stats or not any(x[0] for x in stats):
        return
    runs, retired, compiled, misses, rejected, words = [sum(x[i] for x in stats) for i in range(1, 7)]
    total = sum(map(int, re.findall(r"\[snes-gsu-work\] retired=(\d+)", log)))
    assert 0 < retired <= total and runs > 0
    print(f"JIT: blocks={runs} retired={retired}/{total} ({100*retired/max(total,1):.2f}%) compiled={compiled} misses={misses} rejected={rejected} words={words}", flush=True)
    paths = [list(map(int, x)) for x in re.findall(
        r"\[snes-gsu-jit-dispatch\] hot=(\d+) cold=(\d+) throttled=(\d+) repeat-runs=(\d+) repeat-extra-ops=(\d+)", log)]
    probes = sum(map(int, re.findall(r"\[snes-gsu-jit-cost\] probes=(\d+)", log)))
    if paths:
        hot, cold, throttled, repeats, extra = map(sum, zip(*paths))
        assert hot <= runs and repeats <= runs and extra <= retired
        assert hot + cold + throttled <= probes
        print(f"JIT dispatch: probes={probes} hot={hot} cold={cold} throttled={throttled} repeat-runs={repeats} repeat-extra-ops={extra}", flush=True)
    else:
        print(f"JIT dispatch: probes={probes}", flush=True)
    memory = [list(map(int, x)) for x in re.findall(
        r"\[snes-gsu-jit-memory\] ram-runs=(\d+) pending-runs=(\d+) plot-runs=(\d+) plot-refused=(\d+) cached-proof-hits=(\d+)", log)]
    if memory:
        ram, pending, plot, refused, cached = map(sum, zip(*memory))
        assert pending <= ram <= runs and plot <= runs and cached <= probes
        print(f"JIT memory: ram={ram} pending={pending} plot={plot} refused={refused} cached-proof={cached}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("rom", type=Path, help="user-supplied Star Fox US v1.2 cartridge dump")
    parser.add_argument("--bench", action="store_true")
    args = parser.parse_args()
    data = args.rom.read_bytes()
    if len(data) == 1049088:
        data = data[512:]
    if len(data) != 1048576 or zlib.crc32(data) != 0x8FC4E6D0:
        parser.error("This replay is calibrated to the US v1.2 dump (headerless CRC32 8FC4E6D0).")
    del data
    with tempfile.TemporaryDirectory(prefix="starfox-replay-") as tmp:
        root = Path(tmp)
        boot = root / "boot.input"
        # Reset to first Corneria level. Press longer than a game update.
        boot.write_text("0 NONE\n" + "".join(f"{i} START\n{i+2} NONE\n"
                         for i in range(120, 2400, 120)) +
                         "".join(f"{i} START\n{i+30} NONE\n"
                         for i in (2430,3030,3630,4230,4830,5430,6030)))
        old, new = (root / name for name in ("old.jsonl", "new.jsonl"))
        state = root / "corneria.state"
        run(args.before, args.rom, "--input", boot, "--frames", 7500,
            "--trace", old, "--checkpoint", state)
        bootlog = run(args.after, args.rom, "--input", boot, "--frames", 7500, "--trace", new)
        compare(old, new, 7500)
        print("Boot/Campaign: 7500 matching checkpoints", flush=True)
        report_jit(bootlog)
        for mode in ("neutral","move"):
            movie = root / f"{mode}.input"
            movie.write_text("0 NONE\n" + ("".join(
                f"{i} {['LEFT','RIGHT','UP','DOWN'][(i//60)%4]}\n"
                for i in range(60,1200,60)) if mode == "move" else ""))
            run(args.before, args.rom, "--state", state, "--input", movie,
                "--frames", 1200, "--trace", old)
            log = run(args.after, args.rom, "--state", state, "--input", movie,
                      "--frames", 1200, "--trace", new)
            check_motion_report(log, [60,1140] if mode == "move" else [1200,0])
            compare(old, new, 1200)
            print(f"Corneria {mode}: 1200 matching checkpoints", flush=True)
            report_jit(log)
            if args.bench:
                times = [[], []]
                for i in range(7):
                    for j in ((0,1) if i%2 == 0 else (1,0)):
                        output = run((args.before,args.after)[j], args.rom,
                                     "--state", state, "--input", movie, "--frames", 1200)
                        times[j].append(float(re.search(r"host-core=([0-9.]+) fps", output)[1]))
                a,b = map(statistics.median,times)
                print(f"Host only: {a:.2f} -> {b:.2f} fps ({100*(b/a-1):+.2f}%)", flush=True)

if __name__ == "__main__":
    main()
