# SA-1 active ROM reads and short synchronization slices

> **Historical record:** the standalone SA-1 synthetic test/benchmark directory (`tools/sa1test`) and its CI steps have been retired at the maintainer's request. Commands and synthetic results below describe past revisions only. Future SA-1 performance work should prioritize matched commercial-game scenes with native PS2 Release/Diag1 ELFs under the headless PCSX2 lab, with physical PS2 confirmation when available. Do not treat synthetic or portable-core timings as PS2 FPS or restore the retired suite.

Base main: `d3d5b94842ceaa02caf1c57a37fe4ccbf3bfe581`.
No frameskip, clock-rate, DSP-4, RF-AUDS2, PPU, or UI changes.

- Retire pure negative-budget overshoot repayment without a full SA-1
  scheduler entry. Keep DMA, STOP, idle polling, all clock counters and
  the execution-slice accounting intact.
- In a decoded S-CPU shared I-RAM polling loop, bypass redundant
  generic I/O dispatch after admission, not the actual bus read or SA-1
  synchronization. Cache the immutable per-span operand and access cost.
- Mark aligned one-byte slow ROM/I-RAM host bus events directly,
  preserving overlapping stronger I-RAM marks and exact bitset coverage.
  Other clocks, boundaries and event classes keep the generic path.
- Directly map the initial PC for native SA-1 slices; mapped C0–FF ROM
  data reads use the mapped page and ROM timing, including both individual
  byte penalties on same-page 16-bit reads. Traps and page/wrap boundaries
  keep the original fallback. Ordinary S-CPU interpreter unchanged.

## Correctness

- SA-1 host tests: 80,000 timer scheduler cases, 16,777,216 bus address
  classifications, 85,000 packed bus events, 4,900 deferred-bus slices
  per path, 4,096 VBR mappings; PASS.
- ROM Lab self-test (including active I-RAM polling and CPU/PPU fixtures):
  PASS. 720-frame private checkpoint replay of the Peach opening matches
  reference frame hashes with the ROM wait path enabled.
- **Native EE differential:** 1,280 synthetic mapped-ROM instruction cases
  executed inside strict PCSX2 2.8.2, zero failures. Compare native
  SA-1 against the linked C reference for register state, cycle budget,
  counters, machine cycles, open bus and contention count. Includes LDA,
  LDA long-indexed, AND, CMP; byte/word widths; program-page and bank wrap,
  data-page boundaries, multiple slice budgets, contested/uncontested ROM.
  Build with `tools/sa1test/build_ps2_romread.sh <obj-dir> <test.elf>`;
  boot ELF directly in PCSX2 and inspect EE SIO for the differential line.
  This tests the actual assembly, not a host translation.
- No ROM, BIOS, card, state or screenshots are included in the repository.

## Native PS2 guest measurements

Same strict Diag1 PCSX2 2.8.2 setup and 67-second wall-timed pad schedule.
The exact portable checkpoint is separate; the native folder-card
quicksave template could not be recreated because PCSX2's folder-card
backend crashed while flushing. Thus the native sample windows are
visually comparable but not state-matched. The numbers are observations,
not a precise controlled frame-by-frame speedup. No physical PS2 run.

| Window (guest frames) | Base ms | Sync only ms | Final ms | Base displayed FPS | Final displayed FPS |
|---|---:|---:|---:|---:|---:|
| Menu 960–1560 | 18.058 | 17.981 | 17.967 | 32.828 | 32.922 |
| Active intro 1680–2280 | 30.215 | 29.811 | 29.666 | 27.736 | 27.799 |
| Heaviest f1920 | 38.428 | 38.268 | 38.051 | 20.848 | 20.788 |
| Later opening 2040–2280 | 28.539 | 28.198 | 27.975 | 29.846 | 29.929 |

Final active-window core reduction is 0.549 ms (~1.8%); later opening
0.564 ms (~2.0%). No rendered-frame skips or GS pixel mismatches were
reported in either run. The observed active intro FPS remains about
21–30, not 60. The target is 16.67 ms; the worst window still needs
roughly 56% reduction in total core time. Further SA-1 interpreter
work should focus on actual instruction dispatch/operand work, rather
than conflating core capacity with displayed FPS.
