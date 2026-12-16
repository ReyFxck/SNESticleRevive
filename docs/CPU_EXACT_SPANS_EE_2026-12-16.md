# S-CPU exact spans and R5900 dispatch scheduling

Baseline: e88c39f. CPU-only round; no frame skipping, clock changes,
DSP-4, RF-AUDS2, PPU renderer, SPC700 execution core or Super FX engine changes.

## EE architecture

Consulted the archived EE Core User's Manual, v6.0, sections 1.3, 2.3.2,
2.5.1, chapter 6 and the performance-counter section, alongside
[PS2Tek EE architecture](https://psi-rockin.github.io/ps2tek/index.html)
and [PS2Build optimization guide](https://ps2build.dev/guide/optimization).
The R5900 has a small 16 KiB instruction cache and 8 KiB data cache,
64-byte cache lines and limited dual issue. Data dependencies on a just-loaded
register can interlock the pipeline. Reduce interpreter and trap dispatch
rather than duplicating large opcode bodies. The plain assembly dispatch
now places independent clock work between the opcode table load and JR
and updates open bus in the jump delay slot. No new handwritten short loops
(the R5900 short-loop erratum is relevant to such loops).

## Exact CPU paths

- Complete admitted private WRAM and settled VBlank LDA waits to the actual
  instruction boundary. Reconstruct A, NZC as applicable, PC, CPU open bus,
  machine clocks and the final read's HBlank state; retain arbitrary
  branch/CMP-phase entry, fast/slow ROM and E-mode page penalties.
  The scheduler still gets exactly the original overshoot, never fewer
  emulated master cycles. No event, interrupt or unsettled auto joypad
  is bypassed.
- MVN/MVP: only immutable ROM execution, 16-bit index registers, directly
  mapped source (private WRAM or ROM) and private WRAM destination. Bound
  the count by both 8 KiB pages, remaining block length and available
  scheduler budget. Use disjoint copies only where proven; overlapping
  ranges retain hardware byte direction and read-after-write behavior.
  Preserve DB, A/X/Y, PC, open bus and all seven machine clocks per byte.
- CMP abs / BEQ or BNE on canonical APU port mirrors: fuse CPU dispatch,
  not SPC execution. Every read synchronizes the SPC at its original
  master timestamp, and observes its actual value. Wide reads, traps
  outside the admitted port range and active coprocessor paths use the
  existing full interpreter. No assumption that the APU result stays fixed.
- Diagnostics distinguish actual portable interpreter dispatches from
  logically retired ops, including spans handled by the scheduler. Diag
  logs count block bytes and APU reads, and separately attribute the
  existing nested SPC execution clocks inside CPU scopes. The old
  CPU-no-PPU-sync metric remains unchanged in meaning for A/B comparison.
  The new metric still includes CPU scheduler, DMA, IRQ and peripheral glue.

## Portable evidence

3,600 frames per title, same reset/no-input references:

| Workload | Actual dispatch baseline | Candidate | Reduction |
|---|---:|---:|---:|
| Tales of Phantasia | 30,269,685 | 26,565,228 | 12.238% |
| EarthBound | 29,651,429 | 25,508,602 | 13.972% |
| Star Fox | 6,667,845 | 6,248,476 | 6.289% |

These are guest opcode dispatch counts, NOT EE timings or FPS. The same
logical instruction stream is retained in ROM Lab traces. New differential
test: 14 fixtures, 42 complete frame states, machine count and CPU open bus;
includes MVN and MVP, overlap, ROM source, aliases, mapping and 16-bit wrap,
incomplete transfer, immutable code/index admission and SPC port polling
(mirrors, E-mode branch crossing, taken and not taken, wide exclusion).
Existing 21 LDA poll and 11 BIT fixtures remain enabled. Private ROMs,
BIOS, reference JSONL and raw logs are not included.

Native validation: compare the same Diag1 frame windows against e88c39f,
using PCSX2 headless. Do not infer physical-console performance from host
dispatch counts or emulator timing. Release smoke is required for Star Fox.
