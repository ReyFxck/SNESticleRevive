# Super FX: native GO polling scheduler refinement

Incremental overlay for SuperFX-Pipeline-Pairs. Thanks to
[@yan00png](https://github.com/yan00png) for the earlier Super FX reference.

## Evidence and scope

Star Fox diag1 log 20261205-160730, comparable windows ending at frames
360–960: 46.13 equivalent core FPS; 19,707,771 retired GSU instructions
(the same count as the preceding build); GSU about 47.8% of core time.
The active/idle/batched scheduler paths contributed 27.42/0.56/72.02%
of the measured GSU cycles, respectively. Those categories include
time executing the GSU, not just synchronization overhead.

## Retained implementation

* Recognize the exact seven-byte native-mode WRAM GO poll sequence using
  two bounded overlapping four-byte copies on little-endian compilers.
  No type punning, overread or assumption of aligned WRAM; the existing
  byte comparison is retained elsewhere. The page/bank checks still
  happen first. Check the actual bytes at each entry, not a stale
  decoded cache.
* Reuse verified slow-bank CPU cycle costs for all three phases.
* When a known master-clock span completes, defer period and prefix
  calculation to the uncommon STOP inversion or the legacy caller.
  ROMLab independently verifies the span against the original formula.
* No change to guest clock rates, instruction ordering, IRQ behavior,
  CPU/GSU bus ownership, memory commit order, rendering or audio.
  Previous pipeline pairs are retained.

## Experiments not shipped

RAM-only wait/commit specialization, word-store aggregation, combined
RAM paths, two-byte operand event aggregation, skipping debt-only
calls, slice-local retired counter, indirect label dispatch, a
persistent dispatch loop, and alternative object layouts were
benchmarked. All showed mixed or negative performance. In particular,
the RAM-only completion plus CPU candidate regressed a full-core
diag0 control workload by 6.81% in a repeated benchmark, although
some diag1 workloads improved. The alternate persistent interpreter
was consistently slower. These paths were removed rather than
exposing unstable user-facing options.

## Final host measurement

Interleaved median comparisons with identical deterministic traces.
A positive percentage means less host CPU time. The architecture is
x86 host, not the PS2 EE; these are synthetic workloads, not Star Fox
FPS predictions.

| Workload | diag0 CLSR0 / CLSR1 | diag1 CLSR0 / CLSR1 |
| --- | --- | --- |
| INC/LOOP | +0.64% / +0.41% | +1.63% / +1.45% |
| INC/STW/LOOP | +0.28% / +1.09% | +2.22% / +0.13% |
| GO polling control | +0.54% / -0.85% | +3.15% / +2.98% |


## Verification

- Three diagnostic modes match the previous canonical state for all
  existing opcode, cache, flag, pixel, word and pair fixtures.
- 28,672 additional timed-event cases per mode: all delays 0–7,
  both clock modes, four fetch costs, seven RAM sizes, valid/invalid
  pending writes and distinct/aliased ROM/RAM. 57,344 snapshots
  per mode compare exactly.
- 300,000 exact GO-poll full/partial span cases across diag0/1/2.
- 56 one-byte near-miss poll signatures across four WRAM alignments
  and two clock modes. 6,720 deterministic frame checkpoints, zero
  batched instructions on those near misses.
- 1,536 native GO poll frame checkpoints, 120 timer IRQ/NMI
  checkpoints, 144 paired-pipeline checkpoints per diagnostic mode.
- 160 CPU/HDMA raster checkpoints, 128 beam-polling phases, ROMLab
  self-tests and ROM/RAM ownership and DMA tests passed.
- 107,196,898 retired GSU instructions match exactly across light
  and deep instrumentation.

Reproduce with:

```sh
bash tools/superfxtest/compare_hotpath.sh /path/to/previous/core
bash tools/superfxtest/test_go_batch.sh
python3 tools/romlab/test_superfx_poll_signature.py /path/to/old/romlab-superfx-light tools/romlab/romlab-superfx-light
python3 tools/romlab/bench_superfx_poll.py /path/to/old/romlab-superfx-light tools/romlab/romlab-superfx-light
```

Actual PS2 cross-build and hardware performance still need verification.
Test the same Star Fox intro using diag1, retain the same settings and
compare windows ending at frames 360–960.
