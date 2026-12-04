#!/usr/bin/env python3
"""Exercise GO polling across periodic CPU IRQ, NMI and video boundaries."""
import argparse
import json
import subprocess
import tempfile
from pathlib import Path
from test_superfx_native_poll import fixture

def make_event_rom(speed, htime, nmi, irq):
    rom, _ = fixture(b"SUPERFX SYNTH TEST", 0, speed, True)
    end = rom.index(bytes([0x5c, 0, 0, 0x7e])) + 4
    wram = bytearray(rom[i + 1] for i in range(5, end - 4, 6))
    # Keep GO asserted for the entire run, with a cached infinite loop.
    rom[0x40d:0x410] = bytes([0x05, 0xf1, 0x01])
    prefix = bytearray()
    def reg(addr, value):
        prefix.extend((0xa9, value, 0x8d, addr & 255, addr >> 8))
    reg(0x4207, htime & 255)
    reg(0x4208, htime >> 8)
    reg(0x4200, (0x80 if nmi else 0) | (0x10 if irq else 0))
    prefix.append(0x58)
    wram = prefix + wram
    boot = bytearray([0x78, 0x18, 0xfb, 0xe2, 0x30])
    def copy(data, addr):
        for i, byte in enumerate(data, addr):
            boot.extend((0xa9, byte, 0x8f, i & 255, i >> 8, 0x7e))
    copy(wram, 0)
    # Interrupt handlers preserve A, acknowledge the timer (or NMI)
    # and count deliveries in private WRAM.
    copy(bytes([0x48, 0xad, 0x11, 0x42, 0xee, 0, 2, 0x68, 0x40]), 0x10c)
    copy(bytes([0x48, 0xad, 0x10, 0x42, 0xee, 1, 2, 0x68, 0x40]), 0x120)
    rom[0x7fee:0x7ff0] = bytes([0x0c, 1])
    rom[0x7fea:0x7fec] = bytes([0x20, 1])
    boot.extend((0x5c, 0, 0, 0x7e))
    assert len(boot) < 0x400
    rom[:len(boot)] = boot
    return rom

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    a = p.parse_args()
    total = 0
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for speed in (0, 1):
            for htime in (0, 31, 128, 254, 300):
                for nmi, irq in ((True, False), (False, True), (True, True)):
                    path = root / "events.sfc"
                    path.write_bytes(make_event_rom(speed, htime, nmi, irq))
                    prior = None
                    for exe in (a.before, a.after):
                        trace = root / "trace.jsonl"
                        (root / "zero.srm").write_bytes(bytes(0x8000))
                        proc = subprocess.run([str(exe.resolve()), "run", "--rom", str(path),
                                              "--sram", str(root / "zero.srm"), "--frames", "4", "--trace", str(trace), "--quiet"],
                                              check=True, capture_output=True, text=True)
                        frames = [{k:v for k,v in json.loads(line).items() if k != "core_ns"}
                                  for line in trace.read_text().splitlines() if '"type":"frame"' in line]
                        assert len(frames) == 4
                        assert all(f["cpu_pc"].startswith("7E") or f["cpu_pc"].startswith("0001") for f in frames), frames[-1]["cpu_pc"]
                        assert len({f["wram"] for f in frames}) > 1, "expected interrupt handler activity"
                        if prior is not None:
                            assert frames == prior, (speed, htime, nmi, irq)
                        prior = frames
                    total += len(frames)
        print(f"PASS: {total} matching timer IRQ/NMI frame checkpoints")

if __name__ == "__main__":
    main()
