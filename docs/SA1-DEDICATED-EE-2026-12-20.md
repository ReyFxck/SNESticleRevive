# Dedicated SA-1 R5900 interpreter

> **Historical record:** the standalone SA-1 synthetic test/benchmark directory (`tools/sa1test`) and its CI steps have been retired at the maintainer's request. Commands and synthetic results below describe past revisions only. Future SA-1 performance work should prioritize matched commercial-game scenes with native PS2 Release/Diag1 ELFs under the headless PCSX2 lab, with physical PS2 confirmation when available. Do not treat synthetic or portable-core timings as PS2 FPS or restore the retired suite.

Base main: `b713ef156e7fe120bea0727f8d26c4e6462016d6`.

Use the existing compile-time SA-1 instruction variant as a dedicated EE
entry, rather than sharing the host CPU's dispatch image. It excludes host
bus event-recording guards and address reconstruction used only by that
recorder. Direct ROM and I-RAM penalty calculations cache the invariant
line-clock base per entry and refresh it after C callbacks, including abort
requests. Two- and three-byte mapped fetches bypass individual ROM penalty
checks only if the finalized ROM collision row is empty. The same emulated
bus cycles, open-bus state, arbitration, and slow fallbacks remain.

No frameskip, emulated clock, DSP-4, RF-AUDS2, PPU, or UI changes. The shared
interpreter remains available as a native differential reference. Tradeoff:
one additional opcode image in the EE binary, which may increase I-cache
pressure; the measured private workload is faster despite this.

## Native measurements

Strict PCSX2 2.8.2, Diag1 EE binaries, same private Super Mario RPG save
state from the active opening. Both binaries loaded the identical checkpoint
using the same temporary host-file injection; that injection is not part of
the shipped code. The checkpoint and copyrighted assets are private. Each
row is a matched 120-rendered-frame window. Core milliseconds are measured
from EE cycle counters (294.912 MHz); displayed guest FPS from the guest
frame interval, not the reciprocal of core time.

| Frames | Base ms | New ms | Base displayed FPS | New displayed FPS |
|---|---:|---:|---:|---:|
| 1–120 | 34.372 | 31.450 | 23.43 | 25.50 |
| 121–240 | 27.455 | 25.372 | 29.97 | 29.97 |
| 241–360 | 28.205 | 26.222 | 29.97 | 29.97 |
| 361–480 | 28.906 | 27.038 | 29.97 | 29.97 |
| 481–600 | 23.363 | 22.163 | 29.97 | 29.97 |
| 601–720 | 15.755 | 15.219 | 56.19 | 56.20 |
| 721–840 | 15.220 | 14.598 | 59.44 | 59.45 |
| 841–960 | 16.665 | 15.787 | 45.52 | 45.81 |
| 961–1080 | 20.927 | 19.661 | 29.97 | 29.97 |

Opening frames 1–600: 28.460 → 26.449 ms (-7.07%). Entire 1,080-frame
sample: 23.430 → 21.945 ms (-6.34%). Heaviest window improves by 2.922 ms
(-8.50%), but still needs about 47% less core time to reach the 16.67 ms
60 FPS budget. Guest cadence still falls to 30 FPS in many NTSC windows.

All nine sampled CPU/SPC states, SA-1 register/cycle/slice/IRQ/timer
diagnostics, bus conflict counts, idle counters, rendered/skipped frame
counts, and GS pixel diagnostic counters match. Zero skipped frames and
zero reported GS pixel mismatches. These samples are not a bit-exact
full-frame or PCM comparison; audio underruns can differ with wall cadence.
No physical PS2 validation.

## Differential validation

The native EE test now compares both shared and specialized entries with
the C reference in 2,688 cases (zero failures). Includes existing mapped
ROM byte/word reads, PC and data page/bank boundaries, contested/uncontested
accesses, four budgets, direct/absolute I-RAM reads and writes and aborting
memory traps; compares registers, time budget, held abort budget, counters,
machine cycles, open bus, contention and fixture RAM.
Build using `tools/sa1test/build_ps2_romread.sh <obj-dir> <test.elf>`.

A separate attempted C short-slice interpreter was rejected after the
same checkpoint measured slower. It is not part of this commit.
