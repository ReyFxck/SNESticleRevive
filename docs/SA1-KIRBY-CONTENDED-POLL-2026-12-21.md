# Native SA-1 contended word polling — 2026-12-21

Base main: `a2f1a08fdb21de627018efe1b8f787fcb6b7f5e1`.
Only Kirby Super Star, neutral-input cold opening; same strict headless
PCSX2 native EE configuration and 480 source frames as the prior report.

## Evidence and retained optimization

A private native census sampled one in 64 advancing SA-1 synchronizations.
The endpoint PC alone had suggested decompression. In the 121–240
window, in fact, 16,100/17,386 (92.60%) sampled active interpreter
entries were at the four instructions of a two-test BIT/branch wait.
In the 241–360 window the corresponding count was 14,514/18,815
(77.14%). These are entry counts, not instruction or time percentages.

* Cache only decoded immutable ROM instructions, checked against the
  current PC, ROM mapping and data bank. Supports a single test or two
  adjacent 16-bit BIT absolute tests sharing a backward branch.
* Admit native mode, M=0, fast immutable ROM, physical I-RAM only, and
  no DMA, pending arithmetic, timer match or interrupt/signal.
  No ROM-specific addresses or game identity. Re-read live shared
  words during every scheduler slice; never assume the SA-1 is asleep.
* Execute each bus access with the original clock and exact row penalty,
  even when host accesses contend for ROM or I-RAM. Keep execution
  budget/overshoot, CPU machine cycles, N/V/Z, open bus, PC, X/Y and
  interrupt fallback. Fold whole uncontended repetitions arithmetically.
* For a short bounded slice, only read the required word, predecode
  branch masks, and use the cleared native penalty rows directly with
  headroom for the final instruction. Outside the bound use the
  general contended executor. Fall back to R5900 when leaving the loop.
* Counters are diagnostic-only updates; no change to save-state schema.

## Native measurements

EE Count-derived core ms/frame (not portable host throughput):

| Source frame | Prior main | Cached poll | Cached + short slice |
|---:|---:|---:|---:|
| 120 | 42.326 | 38.646 | 38.583 |
| 240 | 68.066 | 60.846 | 60.135 |
| 360 | 70.340 | 65.961 | 65.199 |
| 480 | 68.938 | 63.298 | 62.505 |
| All 480 | 62.418 | 57.188 | 56.606 |

Core time reduced by 5.812 ms/frame (9.31%) vs prior main; by
about 6.794 ms/frame (10.72%) vs the original 63.400 ms baseline of
the previous documented lot. Guest presentation cadence calculated
from the equal-frame guest loop windows: 13.623 → 16.056 FPS
(+17.86%). Core-only capacity at the mean is ~17.67 FPS. The deadline
for 60 FPS remains 16.67 ms, excluding presentation overhead.

The optimized executor retired 43,688,615 base CPU ticks in 2,961,874
slices over 480 frames, versus 85,766,683 scheduled SA-1 ticks (which
include contention/wait). These are different denominators; not a
percentage of instructions or real EE time.

## Correctness checks

* Native derivative test: 5,450 word-poll cases (all admitted), 100,521
  base retired ticks, zero divergences. Includes both branch phases,
  shared data changes, aliases, flags, misaligned line clocks, contention,
  multiple budgets, and row-end/direct-path bounds. Compare the regular
  native interpreter's registers, clocks, overshoot, bus, conflict
  counters, and memory.
* Native main differential: 5,808 cases, zero failures.
* Native host recorder differential: 4,860 cases, zero failures.
* Release build compiled, booted and showed 99 distinct screen
  samples (observed only; not diagnostic FPS).
* Host SA-1 regression tests and ROM Lab self-test passed; portable
  480-frame replay matches its prior reference.
* The 480 native frames match prior main's sampled core state, GS pixel
  audit, PPU, DMA, IRQ, SA-1 registers, scheduled/executed ticks, slice
  counts, exact bus conflict counts and rendered/skipped counts. No
  dropped bus events or frameskip.
* No DSP-4, RF-AUDS2, S-DSP, PPU or GSU changes. This is not an audio
  quality fix, not a complete SA-1 dynarec, and not full-game or physical
  PS2 validation. ROM, BIOS and captures remain outside the repository.
