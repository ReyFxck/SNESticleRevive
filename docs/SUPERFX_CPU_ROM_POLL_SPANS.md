# Super FX: idle ROM pages and exact partial GO polling
Credit: GSU timing/bus reference contributed by @yan00png.

## Changes
- Lazily admit aligned, read-only 8 KiB CPU ROM pages while GSU GO is clear.
  A bounded list of 64 pages is invalidated before CPU execution continues
  after any GO start, including SFR, R15 and the high-bank MMIO mirror.
  Keep the original traps for active GSU bus arbitration, non-power-of-two
  ROM images, unsupported addresses and admission-list overflow. The page
  read speed and write trap are unchanged. No change to emulated clocks.
- Extend native WRAM LDA/AND/BNE GO polling batches to exact partial spans;
  preserve instruction-boundary STOP/IRQ delivery, CPU flags, open bus,
  master clock fraction, debt, and original opcode counters. Never batch
  a partial iteration with a non-taken branch.
- Revert the preceding blank-CHR storage/decode special case, which had
  increased measured CHR time in the latest PS2-target diagnostic trace.
  Retain prior adaptive OPT map reuse, CHR cache and correctness tests.
- Diagnostic window: `[snes-gsu-rom-map] admitted/revoked/live=A/B/C`.
  A/B are counts per diagnostic interval; C is the currently admitted list.
  Existing GSU poll and synchronization diagnostics remain enabled.

## Measurements (host, not PS2)
Seven alternating A/B pairs, medians of the last 180 of 240 frames:
- Idle GSU / CPU ROM loop: 38.46 -> 25.41 ms, 33.93% less host time.
- Active GO polling CLSR=0: 57.87 -> 57.22 ms, 1.11% less host time.
- Active GO polling CLSR=1: 173.56 -> 173.57 ms, effectively unchanged.
These synthetic workloads are not commercial Star Fox benchmarks and do
not imply equivalent whole-game speedups or 60 FPS on a PS2.

## Validation
- ROM Lab builds, self-tests and four bus cases at diagnostic levels 0/1/2.
- Four exact ROM page fixtures (Star Fox and generic Super FX mapper,
  power-of-two and irregular 48 KiB images): alias reads, denied accesses,
  ignored writes, DMA, repeated GO via R15/mirror/SFR and execution from ROM.
  Each fixture compares 120 frames per diagnostic level.
- 100,000 randomized full/partial GSU polling state comparisons at each of
  two diagnostic levels; STOP at all three possible instruction boundaries.
- 1,536 native GO polling checkpoints, including IRQ and both clocks at
  levels 0 and 2; 1,816,503 batched GO opcodes observed at level 2.
- GSU opcode/prefix/clock/revision, memory and operand-edge state comparison
  at both diagnostic levels; 120 timer/NMI, 160 CPU/HDMA raster, 128 beam
  phase and 32 Super FX integrated hotpath checks.
- PPU/CHR/OPT, hardware accuracy, audio mixer and portable VU0 shadow tests.
No PS2 cross compiler or physical PS2 test in this workspace.

## Reproduce
```sh
bash tools/superfxtest/test_go_batch.sh
python tools/romlab/test_superfx_rom_pages.py OLD_ROMLAB NEW_ROMLAB --bench
python tools/romlab/bench_superfx_poll.py OLD_ROMLAB NEW_ROMLAB
```
For diagnostic builds, add `--require-map` to the ROM pages test.

## Next PS2-target check
Use the same region, ROM, settings and section as the preceding diag1
log. Compare frame cost/capacity, CPU exclusive time, GSU sync and
poll counters, ROM-page admissions, CHR cost, audio underruns and raster
errors. Keep the uninstrumented build for final speed verification.
