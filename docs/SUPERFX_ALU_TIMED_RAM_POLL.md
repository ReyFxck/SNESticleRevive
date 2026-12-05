# Super FX: lazy ALU flags, timed RAM countdown and CPU poll spans

Continues the Super FX recovery work; thanks to [@yan00png](https://github.com/yan00png)
for the earlier reference provided by the project owner.

## Motivation

Star Fox diag1 (2026-12-05 02:28:27 log), comparable frames 360–1680:
44.32 FPS core capacity, GSU approximately 49% of core time, 110,987
slice-entry samples. 68.92% of samples had a cached next byte, 23.85%
had a pending RAM operation and 2.33% a pending ROM operation.
D1 (INC R1), 01 (NOP), 3C (LOOP), 3D (ALT1), 04 (ROL) and 31
(STW/STB) were among the most common sampled entry bytes. These are
samples, not a retired-opcode histogram.

## Retained changes

* Encode Z and S independently in a single intermediate ALU result,
  with sign in bit 31 and zero in the low 16 bits. Common word/byte
  results require only one sign-extended store. Reads of SFR and
  conditional branches decode the flags. MMIO and MERGE explicitly
  encode exceptional flag combinations (including Z=S=1). No guest
  flag semantics change.
* A RAM-only pending countdown that does not yet complete on the
  current instruction fetch advances without calling the general
  event helper. All completion cases, overlapping ROM events and
  cache refill behavior still use the original helpers.
* CPU native GO polling supplies the already computed exact master-clock
  span to the GSU, and reuses the full/partial iteration counts when
  the whole request is consumed. The early STOP inversion is unchanged.
  ROMLab verifies the supplied span against the legacy formula.
* Diagnostic builds report exact retired-instruction totals across normal
  and batched GSU slices using the existing job counter and a window bias.
  The bias changes only at GO start or reporting, so no per-instruction
  or per-slice counter was added. Sampled cached
  successors to INC R1 and LOOP are also logged for future investigation.
  No instruction sampler or logging in diag0.

## Experiments rejected

Specializing INC/DEC registers, a separate cached simple-op interpreter,
grouping prefix storage, derived ROM bindings, alternative event
dispatcher and clock expressions were tested separately. Their results
were mixed or showed significant regressions, so they were not shipped.
A further merged operand-event path was not selected because its deep
diagnostic pixel workload was less consistent.

## Host benchmark

The selected lazy flags + RAM countdown variant, using a pinned CPU and
alternated workloads, had the following synthetic median time reductions.
Positive means less host time; negative means slower.

| workload | no diagnostics CLSR0 / CLSR1 | light diag1 CLSR0 / CLSR1 | deep diag2 CLSR0 / CLSR1 |
| --- | --- | --- | --- |
| mixed | +0.53% / +3.02% | +3.86% / +10.16% | +2.30% / +4.96% |
| operands | +1.99% / -4.53% | +10.76% / -0.84% | +0.78% / -0.49% |
| pixels | -3.08% / -3.15% | +0.49% / -0.59% | -2.05% / -3.12% |
| stores | +2.74% / +10.18% | +5.36% / +17.16% | +1.13% / +7.06% |
| control | +3.73% / +4.18% | +0.51% / +0.84% | +3.66% / +1.71% |

These are candidate interpreter benchmarks, not PS2 frame-rate
predictions. The scheduler-only ROMLab test was approximately neutral
(+0.34% and +0.21% time reduction for CLSR0/1). The measured host
architecture and compiler differ from the Emotion Engine.

## Tests and future diagnostics

The differential fixture hashes named architectural fields instead of
raw compiler padding; it decodes lazy flags into their original values.
It covers all 256 opcodes, prefix combinations, both clock modes and both
chip revisions, pixel/word accesses, cache operand boundaries, and
all 65,536 possible inputs for five flag-producing opcodes. MMIO SFR
writes are also exhaustively checked. Benchmark loops were added for
stores and control instructions; the scripts build diag0/1/2 independently.

Run Star Fox with diag1 and retain the usual performance log. New lines:
* `[snes-gsu-work] retired=`: exact executed instructions within each
  reported window, for normalized cost per guest instruction.
* `[snes-gsu-next] entry=D1/3C cached-byte=`: top cached successor
  bytes observed at sampled slice entry; not proof of an executed pair.

No guest clock rates, frameskip, video mode, audio rate, or other chip
timing were modified. Goal: create headroom, not merely hit 60 FPS.

### Final integrated build results

ROMLab active-GO polling (final build, exact frame traces):

- diag0: Active GO polling CLSR=0: 56.21 -> 55.75 ms (+0.82% less time)
- diag0: Active GO polling CLSR=1: 170.03 -> 159.42 ms (+6.24% less time)
- diag1: Active GO polling CLSR=0: 61.94 -> 61.42 ms (+0.83% less time)
- diag1: Active GO polling CLSR=1: 181.35 -> 175.51 ms (+3.22% less time)

All host builds/self-tests (diag0/1/2), full opcode differential tests,
327,680 flag instruction cases and 256 MMIO writes per configuration,
300,000 GO span state comparisons, 17,960 standalone GSU fuzz cases,
98,304 plane cases, 1,536 native poll checkpoints, 120 timer IRQ/NMI
checkpoints, 160 CPU/HDMA checkpoints, refresh and RAM/ROM mapping
fixtures passed. Exact retired-instruction counts matched across diag1
and diag2 for 107,196,898 instructions, including recurring jobs.
PS2 compiler/console execution were not available; verify through CI
and the next diag1 game log.
