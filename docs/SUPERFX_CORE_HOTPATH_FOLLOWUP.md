# Super FX / core hotpath follow-up

Preserves the earlier Super FX work informed by @yan00png's contribution.
No changes to emulated clock rates, HDMA schedules, raster carrier geometry,
frameskip defaults, or audio sample rates.

## Target baseline (before this patch)

Matched Star Fox emulog windows, frames 360–2280: estimated capacity
36.135 -> 37.194 FPS (+2.93%); mean EE ticks 8,153,628 -> 7,924,522
(-2.81%). PPU sync -14.49%, CHR -53.50%, map +15.79%, CPU sync -22.08%.
Latest shares: GSU 44.82%, CPU 31.18%, PPU 15.29%. These are shares of
measured work, not physical utilization or improvements for this ZIP.
Latest normal cache: 286,140 hits, 50,730 stores, 50,730 adaptive skips;
OPT cache: 332,880 hits, 54,720 stores. No missing raster lines or GSU
watchdogs/aborts in that log; audio underruns remain.

## Changes

- Inline common GSU register writes; keep R14 ROM prefetch and R15
  delay-slot semantics on their special paths.
- Reject non-WRAM CPU polling PCs before probing; compare the exact seven
  bytes of the native polling pattern without unaligned loads.
- Enable ordinary Mode 2 cache by default, including production; retain
  SNES_BG_CACHE_MODE2_NORMAL=0 fallback and existing OPT flag. Memoize
  exact ordinary map dependency masks, preserve resident valid map
  descriptors during stores, and avoid copying fully transparent pixels.
  No extra line cache, no weaker VRAM invalidation.
- Adaptive direct palette expansion: probe four spaced groups; use existing
  packed Fill8 on uniform groups, otherwise decode normally. Exact raster
  colors and geometry preserved, no new frontend settings.
- Avoid final DAC calculation during mute and the unused right output in
  mono. Voice, echo RAM, PMON and OUTX state updates continue unchanged.
  A separate no-PMON loop experiment was discarded after benchmarking.
- Existing HDMA timing preserved; no speculative scheduling changes.

## Host verification

Seven interleaved benchmark medians, compared to the previous source:
GSU normal mixed CLSR0/1 -10.58%/-1.93% time; operands -1.26%/-1.07%;
pixels -2.09%/-5.20%. Deep diagnostics also improved (0.25–4.79%).
Direct palette expansion: flat -54.89%, 75% flat -40.47%, detailed
+2.11% time. Whole mixer mixed fixture +1.71% time; conditional mute/mono
work is removed but a general audio speedup has not been demonstrated.
Mode 2 mixed host fixture is slower with the cache enabled than disabled
(approximately 81 vs 70 ms in normal build); the real target trace and
target EE measurements, not this artificial scene, must decide its value.

- GSU differential: 32,768 opcode cases, 16,384 pixel/memory cases and
  14,080 operand edge cases; exact snapshots in both instrumentation modes.
- 100,000 exact GO batch states per instrumentation mode.
- 86,016 raster comparisons per ROMLab configuration, including blank tiles
  becoming visible again; 40,960 new dependency memo comparisons.
- 1,536 native poll, 120 IRQ/NMI, 160 CPU/HDMA and 32 synthetic GSU frame
  checkpoints match; synthetic Star Fox / Super FX ROM SRAM checks pass.
- Hardware accuracy, PPU hotpath, video direct probe, PCM and mixer state
  comparisons pass. ROMLab normal, light and deep builds/self-tests pass.

No PS2 ELF build or physical-console test in this environment. Use diag1
on the same Star Fox sequence and inspect capacity, sync, GSU, map/store,
line upload, audio underruns and raster integrity before claiming target
gains. The previous fixes and existing diagnostic logs remain in place.
