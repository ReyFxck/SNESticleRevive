# Super FX: clock-bounded INC/LOOP pipeline pairs

Thanks to [@yan00png](https://github.com/yan00png) for the original
Super FX reference supplied by the project owner.

## Baseline and motivation

Incremental overlay for SuperFX-ALU-Timed-RAM-Poll. The latest Star Fox
diag1 comparison (frames 360–960) measured approximately 45.60 FPS
equivalent core capacity, versus 44.97 previously (+1.41%). GSU
occupied about 49% of measured core time. The comparable 720-frame
window recorded 19,707,771 retired GSU instructions. Recent slice entry
samples included D1→3C (6906), D1→31 (1753), 3C→D1 (1788), and
3C→4C (460). These counts are sampled entry pairs, not an instruction
histogram or a measurement of opportunities actually fused.

## Implementation

- Specialize INC R1 (D1), and fuse its next cached LOOP (3C).
- Also execute INC R1 in the prefetched LOOP delay slot, including
  an INC→LOOP→INC sequence when each successive clock budget permits.
- Charge the previous opcode's clocks separately. The last opcode
  still returns its own exact clock cost to the existing scheduler.
  Require a cache hit and a positive remaining cycle budget before
  executing each successor. Never speculate across cache refill.
- Preserve R12 wrap/fallthrough, branch target R13, delay-slot prefetch,
  R1 wrap, S/Z, ALT and selector reset, and RAM/ROM event advancement.
- Stop fusion at the watchdog diagnostic boundary. Count each retired
  opcode, cache hit and branch individually in diagnostics.
- The legacy instruction-count API disables fusion. No other changes
  to CPU, PPU, HDMA, audio, state storage, GO polling or clock rate.

Reference: [SnesLab LOOP](https://www.sneslab.net/wiki/LOOP_(Super_FX)),
which describes R12 decrement, branch to R13 and the prefetched delay
slot; [SnesLab GSU](https://sneslab.net/wiki/GSU) explains the pipeline.
This patch preserves the existing emulated timing model, rather than
claiming new cycle-perfect hardware validation.

## Selection and measured tradeoffs

Seven candidate implementations were built: INC→LOOP alone, both
directions, both plus INC→STW, quiet-only fusion, INC→LOOP/STW,
INC→STW alone and an out-of-line helper variant. The two-direction
candidate was selected. The more aggressive stores candidate reduced
time in certain store loops but regressed the light-diagnostic pixel
test by up to 17.59%. The candidate with a separate function also
lost more time in common control/mixed workloads. They were not shipped.

The table is for the *whole core* on host x86, using a pinned CPU,
interleaved median runs and matching deterministic traces. Targeted
synthetic circuits run 180 frames, discarding the first 30; the
unrelated GO polling control runs 240 frames, discarding the first 60.
Positive percentages mean less time.

| Workload | diag0 CLSR0 / CLSR1 | diag1 CLSR0 / CLSR1 |
| --- | --- | --- |
| INC/LOOP | +14.23% / +24.93% | +16.49% / +22.21% |
| INC/STW/LOOP (LOOP delay slot INC is fused) | +3.69% / +6.86% | +12.62% / +11.83% |
| GO polling control, no targeted pairs | -5.73% / -3.90% | -0.76% / -2.66% |

Interpreter-only workloads were mixed; the selected candidate's diag1
operands test sometimes took 7–9% longer. Therefore this change is a
targeted optimization, not a guarantee of a speedup in all games.
Host results do not predict EE performance or Star Fox FPS.

## Verification

- Three independent diagnostic modes: equivalent canonical GSU state
  for 32,768 opcode/prefix/clock/revision cases, 16,384 pixel/word
  cases, 14,080 operand edge cases, 327,680 flag instruction cases,
  256 MMIO flag writes, and 13,824 new pair-edge cases per mode.
- New pair-edge suite covers line boundaries, 16-bit PC wrap,
  valid/invalid cache blocks, short cycle slices, both clock selects,
  LOOP zero/wrap/taken, pending RAM/ROM and watchdog boundaries.
- 300,000 GO poll span cases across three configurations; 17,960
  GSU fuzz cases, zero failures.
- New full-core synthetic paired ROM: 144 frame checkpoints per mode
  across both clock selects, store/no-store, finite/continuous jobs,
  and interrupt boundaries. Full-core benchmark verifies identical
  traces and confirms the store variant changes SRAM.
- Existing CPU/HDMA raster test: 160 matching checkpoints; 128 synthetic
  beam-polling phases; 1,536 native GO polling checkpoints in diag0
  and diag2; 120 timer IRQ/NMI checkpoints; 32 hotpath checkpoints.
- ROMLab self-test, bus DMA, shared RAM/ROM map tests pass in all modes.
  Exact instruction reporting: 107,196,898 retired instructions matched
  between diag1 and diag2.

Reproduce with the previous core source and build:
```sh
bash tools/superfxtest/compare_hotpath.sh /path/to/previous/core
bash tools/superfxtest/bench_hotpath.sh /path/to/previous/core
python3 tools/romlab/test_superfx_pipeline_pairs.py /path/to/old/romlab tools/romlab/romlab
python3 tools/romlab/test_superfx_pipeline_pairs.py /path/to/old/romlab tools/romlab/romlab --bench
```

The real PS2 build/test is pending. Retain the existing diag1 output
and compare the same Star Fox scene/frame window, especially GSU ms,
total frame time, retired instruction count and sampled successors.
