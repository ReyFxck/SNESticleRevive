# SuperFX structural execution experiment

Base: e0d8561, with the corrected master-clock scheduler. Do not compare
these figures against earlier double-CLSR-scaled measurements.

## Baseline, native EE in headless PCSX2

Star Fox, frames 121–1440; 1,320 matching diagnostic frames:

| Backend | Core ms/frame | GSU ms/frame | GSU retired |
| --- | ---: | ---: | ---: |
| Corrected interpreter | 27.508 | 13.948 | 59,583,592 |
| Previous JIT | 27.976 | 14.407 | 59,583,592 |

The previous JIT covered about 7.45% of all retired GSU instructions
(including startup). The principal sampled sequences were exact sequential
RAM stores and LOOP/PLOT. The remaining core time is not negligible:
at constant non-GSU time, a 60 Hz core budget would allow roughly 3.1 ms
for GSU work. Neither a tiny opcode improvement nor a JIT label alone
establishes that speed.

## Changes

- Recognize proven cached store/PLOT kernel entries at the taken LOOP
  delay slot within a scheduler slice, not only when entering a slice.
  Reuse existing exact clock and pending-write accounting.
- Prove one live instruction-cache/direct mapping line per Step decode
  loop and reuse the mapping until the line changes or CACHE/LJMP
  invalidates it; bytes are always loaded live, including program RAM.
  Deep profiling retains the reference fetch path.
- Fuse two previously admitted native cached leaves into one emitted
  R5900 leaf. Reconstruct and verify both IRs, rerun flag liveness across
  the join, and use one compiler/register allocation/entry/exit.
  Guard pipeline, prefixes, clocks, pending RAM, cache epochs, budget,
  and static exits; refuse unsupported ROM/PLOT/repeating pairs.
  Bound linked machine code to a separate 128 KiB arena, retaining the
  ordinary 128-byte JIT cache entries. Report actual linked coverage.
- No external emulator source imported. No frameskip, DSP-4, RF-AUDS2,
  other chip, or rendering changes.

## Local validation

- Reference state comparisons at diagnostic levels 0, 1, 2, including
  forced JIT; 5,760 mid-slice cases and 42 fetch-proof cases per level.
- 300,000 exact GO-poll states across three modes.
- 3,840 scheduled linked-IR slices per JIT admission mode: normal
  6,584 linked runs / 158,016 retired, forced 7,361 / 176,664, both
  with 18 linked compilations. Randomized opcode, RAM, cached proofs,
  native LOOP and PLOT regression suites passed.
- ROM Lab self-test passed; 8,700 consecutive full-core Star Fox frame
  checkpoints matched the corrected baseline after excluding host timing.
  Host-generated native words are tested by a software executor, not
  the physical EE. Host replay is correctness evidence, not PS2 FPS.

## Build and measurement

Make defaults to SNGSU_STRUCTURAL=0 and SNGSU_JIT=0 for stable builds.
CI diag1-gsu selects structural interpreter only; diag1-jit selects the
structural interpreter and linked JIT. Host tests default to exercising
the candidate. Release/Diag1 promotion requires a native EE A/B comparison
with unchanged retired instructions and frame checkpoints. No physical
PS2 performance or other commercial cartridge coverage is claimed.
