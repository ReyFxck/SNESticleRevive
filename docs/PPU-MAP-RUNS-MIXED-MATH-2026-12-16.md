# Bounded tilemap runs and partial color-math masks

Baseline: `6af9a2d`, Main Builds 49844709024 (success). Same
PCSX2 2.8.2 strict configuration, no frameskip, cycle hacks, DSP-4
or RF-AUDS2 changes.

- Normal 16x16 tilemap reads now handle the starting half-cell once
  and walk contiguous map runs instead of testing horizontal wrap on
  each cell. The final odd descriptor respects the actual requested
  count; all 33 consumed descriptors retain the original 10-bit base,
  flip/palette and unmasked character offset (including indices >1023).
- Interleaved 8x8 offset-per-tile stream reads use the same bounded
  row-run traversal, preserving the exempt first tile, OR of words,
  opposite stream and quadrant wrap. Neither change modifies VRAM or
  the cache dependency rules.
- The GS partial-sub-mask case with fully visible main and no half
  math needs only one decision per pixel, instead of rechecking main
  visibility and halving. Both brightness paths, add/subtract,
  transparent sub -> fixed color, and carrier alpha are preserved.
- When the color window disables sub color math everywhere, omit
  normal-resolution sub-only BG/OBJ fetch and composition. Native and
  pseudo-hires remain exempt; OAM evaluation/status remains intact.
- The private PCSX2 runner now records GS copy/sync/kick-cycle averages,
  sampled pixel-oracle mismatches and native math self-test status.
  Absence of diagnostics is not a passing measurement.

Local checks before publication: PPU hotpath tests in three cache
configurations (114,688 16x16 map and 57,344 interleaved offset cases per
configuration), 4,161,536 additional partial color-math pixels across
both formats, plus the existing 4,194,304 composed/direct and 65,536
indexed math pixels. Color math also passed UBSan. ROM Lab self-test,
hardware accuracy test and PCSX2 parser tests passed. Portable checks
matched 12,600 deterministic frames against baseline (3,600 each of
Star Fox, EarthBound and Tales; 1,800 Tales name route). Local timings
are not representative of the PS2 EE. Native A/B follows the packed
ELFs from CI; no speedup is claimed before the matching tests.

## Native check and correction

Native Diag1 candidate `bc25790` was not accepted as an optimization.
The exact frame-960..1440 EarthBound intro comparison has five matching
sampled CPU/APU checkpoints; median core cost rose from 18.352 to 19.510
ms (+6.31%), and GS copy cycles/line from 7311 to 7592 (+3.84%). Guest
cadence stayed 29.97 FPS, with no skipped frames or sampled RGB mismatch.
Star Fox frame-240..840 matched six checkpoints with 21.624 -> 21.622
ms core (effectively unchanged). These are PCSX2 EE guest counter results,
not physical PS2 tests. The synthetic host mixed-mask microbenchmark had
shown a speedup but not translated to the target.

The partial math specialization and additional normal sub-fetch gate
are removed from the follow-up build. Preserve the bounded map reads,
all new test coverage and the improved A/B runner. This isolates the
conservative tilemap work and the original GS/renderer hot-path layout;
retest native scenes before calling the corrected variant a speedup.
