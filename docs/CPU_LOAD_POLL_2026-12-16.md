# S-CPU: exact read-only polling spans

This round targets the 65C816. No renderer, DSP-4, RF-AUDS2, Super FX execution,
frameskip, emulated CPU frequency or raster scheduler changes.

## Motivation

A private portable opcode census over 3,600 reset/no-input frames per game
found the following dominant pairs (counts include logically retired
instructions, not EE cycles):

| Workload | Total S-CPU instructions | Dominant pair instructions | Share |
|---|---:|---:|---:|
| Tales of Phantasia | 55,076,299 | 25,110,324 | 45.59% |
| EarthBound | 53,733,621 | 27,898,074 | 51.92% |

The first pair polls the VBlank sign bit in HVBJOY; the second polls a private
WRAM flag. Star Fox's active-GSU polling remains in its existing synchronized
path. Most previous CPU optimization work reduced per-opcode cost; this round
reduces the number of host interpreter dispatches while retiring the same
logical instructions at the same master and machine-cycle counts.

## Exactness constraints

- Decode live immutable mapped ROM bytes and their actual branch target; no
  game ID, hard-coded PC, or timing heuristic.
- Recognize LDA direct/absolute and BEQ/BNE/BPL/BMI, including 16-bit loads
  from private mapped WRAM. Keep the existing byte CMP wait and BIT path.
- Reject code/data page crossings, indirect/trapped data, SRAM, nonprivate
  RAM, pending IRQ/delay/signal, and unsafe mode/address combinations. Never
  run this shortcut while the Super FX is executing or in the SA-1 path.
- HVBJOY is accepted only for a byte LDA and N-bit branch on a system-bank
  canonical Read4000 trap, with auto joypad settled and serial latch zero.
  VBlank is constant for the current scanline; HBlank, open-bus and joypad
  bits cannot change the N predicate. Do not skip observable controller
  transitions. The actual last read reconstructs all bits.
- Use the page's exact master-clock speed, machine-cycle count, E-mode
  branch-cross penalty, actual current scheduler budget, and leave at least
  one full real iteration before the next event. No time is discarded.
- In ROM Lab, emit the logical retired opcode traces even for folded spans.
  Diag builds separately count WRAM and VBlank folded iterations per window.

## Test and measurement

Host differential tests cover 21 fixtures with full state, open bus and
machine clocks compared after each of three frames, including NMI, fast ROM,
code/data mapping boundaries, branch phases, auto joypad, sign/zero branches,
wide loads and nonfoldable MMIO. The test suite retains the previous BIT and
SA-1/GSU checks. The private commercial ROM regression compares each frame's
CPU, memory, PPU, APU, DSP and video state; no commercial data is checked in.

The ROM Lab optionally reports an opcode/PC census:

```sh
ROMLAB_CPU_PROFILE=1 tools/romlab/romlab run --rom /private/test.sfc --frames 3600
```

This is a host-only logical instruction count (the 100 hottest PCs display
the last observed opcode). It can aggregate multiple replays in one process
and allocates about 144 MiB of optional address counters. Do not publish
private raw logs. It is not a physical PS2 speed measurement.

For native A/B, `tools/pcsx2-lab/compare.py` now reports median CPU ms,
CPU ms excluding nested PPU sync, and fold counts over the common guest
frame windows. Missing counters from older builds remain missing, not zero.
Only claim runtime speed from comparable native observations, not this host
census.
