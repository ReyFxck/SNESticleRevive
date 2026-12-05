#!/usr/bin/env python3
"""One-byte near misses must never enter the native WRAM GO fast path (diag1/2)."""
import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path

from test_superfx_native_poll import fixture

PATTERN = bytes([0xAD, 0x30, 0x30, 0x29, 0x20, 0xD0, 0xF9])
# Each mutation remains a valid 65816 opcode/operand; it does not need
# to wait for GO. We compare behavior with the unfused baseline.
MUTATIONS = (0xAE, 0x31, 0x31, 0x09, 0x21, 0xF0, 0x00)


def mutate(speed, delay, index):
    rom, _ = fixture(b"SUPERFX SYNTH TEST", delay, speed, True)
    # Native-mode bootstrap copies WRAM one byte at a time (LDA/STA.l).
    end = rom.index(bytes([0x5C, 0, 0, 0x7E]))
    slots = list(range(6, end, 6))
    wram = bytes(rom[i] for i in slots)
    start = wram.index(PATTERN)
    rom[slots[start + index]] = MUTATIONS[index]
    return rom


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    args = p.parse_args()
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rom, sram, trace = (root / x for x in ("sig.sfc", "zero.srm", "trace.jsonl"))
        for speed in (0, 1):
            for delay in range(4):
                for index in range(len(PATTERN)):
                    rom.write_bytes(mutate(speed, delay, index))
                    prior = None
                    for exe in (args.before, args.after):
                        sram.write_bytes(bytes(0x8000))
                        proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(rom),
                                               "--sram", str(sram), "--frames", "120",
                                               "--trace", str(trace), "--quiet"], check=True,
                                              capture_output=True, text=True)
                        counts = re.findall(r"native-wram-ops=(\d+) batched=(\d+)", proc.stdout + proc.stderr)
                        assert counts, "use diagnostic ROMLab builds"
                        assert all(int(a) == int(b) == 0 for a, b in counts), (index, counts)
                        rows = [{k:v for k,v in json.loads(line).items() if k != "core_ns"}
                                for line in trace.read_text().splitlines() if '"type":"frame"' in line]
                        assert len(rows) == 120
                        if prior is not None:
                            assert rows == prior, (speed, delay, index)
                        prior = rows
                    total += len(rows)
    print(f"PASS: {total} matching frame checkpoints, all 56 near-miss signatures")


if __name__ == "__main__":
    main()
