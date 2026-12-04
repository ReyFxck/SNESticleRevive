#!/usr/bin/env python3
"""Differential regression for native-mode WRAM GO polling (no commercial ROMs)."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import zlib
from test_superfx_bus import make_rom

def fixture(title, delay, speed, unmask, cpu_irq=False):
    rom, _ = make_rom(title)
    # Enter native mode while retaining 8-bit accumulator and index.
    # The copied WRAM routine contains exactly AD 30 30 29 20 D0 F9.
    boot_end = rom.index(bytes([0x5c, 0, 0, 0x7e])) + 4
    old = bytes(rom[:boot_end])
    # Add configurable GSU clock selection and IRQ mask before the original
    # WRAM routine. Rebuild its copy loop instead of modifying branch offsets.
    wram = bytearray(old[i + 1] for i in range(1, boot_end - 4, 6))
    wram = bytearray([0xa9, speed, 0x8d, 0x39, 0x30,
                      0xa9, 0 if unmask else 0x80, 0x8d, 0x37, 0x30]) + wram
    # Different alignment and startup delay exercise partial loop phases.
    wram = bytearray([0xea] * delay + ([0x58] if cpu_irq else [])) + wram
    boot = bytearray([0x78, 0x18, 0xfb, 0xe2, 0x30])
    for i, byte in enumerate(wram):
        boot.extend((0xa9, byte, 0x8f, i & 255, i >> 8, 0x7e))
    if cpu_irq:
        # Native IRQ vector points to private WRAM. Acknowledge SFR high
        # and preserve A/flags on return; the main loop must resume.
        handler = bytes([0x48, 0xad, 0x31, 0x30, 0x68, 0x40])
        for i, byte in enumerate(handler, 0x010c):
            boot.extend((0xa9, byte, 0x8f, i & 255, i >> 8, 0x7e))
        rom[0x7fee:0x7ff0] = bytes([0x0c, 1])
    boot.extend((0x5c, 0, 0, 0x7e))
    assert len(boot) < 0x400
    rom[:len(boot)] = boot
    # Cached loop then buffered write and STOP. Both full and partial job
    # slices must remain identical across the CPU handoff.
    gsu = bytes([0x02, 0xfc, 0xff, 0xff, 0xfd, 0x07, 0x84,
                 0xd8, 0xb8, 0x19, 0x55, 0x3c, 0x01,
                 0xf1, 0, 1, 0xf5, 0xaa, 0, 0xb5, 0x3d, 0x31, 0])
    rom[0x400:0x400 + len(gsu)] = gsu
    expected = bytearray(0x8000)
    expected[0x100] = 0xaa
    expected[0x110:0x114] = bytes([4, 0x77, 0xaa, rom[4]])
    expected[0x120] = 0x77
    expected[0x115] = 0x80 if unmask and not cpu_irq else 0
    if not title.startswith(b"STAR FOX"):
        expected[0x114] = expected[0x234] = 0x5a
    return rom, zlib.crc32(expected)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("--require-batch", action="store_true", help="require nonzero batched opcode counters in diagnostic build")
    a = p.parse_args()
    batch_total = 0
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for title in (b"STAR FOX SYNTH TEST", b"SUPERFX SYNTH TEST"):
            for speed in (0, 1):
                for unmask in (False, True):
                    for delay in range(4 if not unmask else 8):
                        rom, expected = fixture(title, delay % 4, speed, unmask, delay >= 4)
                        path = root / "poll.sfc"
                        path.write_bytes(rom)
                        traces = []
                        previous = None
                        for label, exe in (("before", a.before), ("after", a.after)):
                            sram = root / "zero.srm"; sram.write_bytes(bytes(0x8000))
                            trace = root / (label + ".jsonl")
                            proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(path),
                                "--sram", str(sram), "--frames", "32", "--trace", str(trace), "--quiet"],
                                check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                            frames = [json.loads(x) for x in trace.read_text().splitlines()
                                      if '"type":"frame"' in x]
                            assert int(frames[-1]["sram"], 16) == expected, (label,title,speed,unmask,delay,frames[-1]["sram"],hex(expected))
                            # Compare every emitted deterministic field, including
                            # instruction counts; ignore host processing time.
                            deterministic = [{k:v for k,v in f.items() if k != "core_ns"} for f in frames]
                            if previous is not None:
                                assert previous == deterministic, (title, speed, unmask, delay)
                            previous = deterministic
                            if label == "after" and "diag" in exe.name:
                                import re
                                counts = re.findall(r"native-wram-ops=(\d+)", proc.stdout+proc.stderr)
                                assert any(int(c) > 100 for c in counts), counts
                            if label == "after":
                                import re
                                batch_total += sum(map(int, re.findall(r"batched=(\d+)", proc.stdout+proc.stderr)))
                            traces.append(trace)
                        subprocess.run([str(a.after.resolve()), "diff", *map(str, traces)], check=True, stdout=subprocess.DEVNULL)
                        total += len(frames)
        if a.require_batch:
            assert batch_total > 100, batch_total
            print(f"PASS: {batch_total} batched GO poll opcodes observed")
        print(f"PASS: {total} matching native GO polling frame checkpoints")
if __name__ == "__main__":
    main()
