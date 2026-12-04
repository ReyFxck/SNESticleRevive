# Super FX / Mode 2 cache integration

Follow-up to SUPERFX_OPT_WINDOW_PROBE.md. Preserve @yan00png's contributed
Super FX source/timing reference, and the previous bus, CPU, HDMA and
presentation fixes.

## Target evidence from the preceding ZIP

The corrected 2026-12-04 22:11 log over frames 360–1560 (same Star Fox
sequence) increased mean capacity from 35.02 to 36.48 FPS. Average frame
ticks fell from 8,415,220 to 8,077,058; PPU sync ticks from 1,859,850 to
1,524,147, BG map from 248,880 to 139,474, CHR from 673,056 to 448,122.
215,460 hits / 35,340 stores (85.9% of these probes), and 250,800 generic
bypasses. The generic counter alone cannot distinguish ordinary BGs from
ineligible tiles or adaptive misses; the new diagnostic separates them.
No missing/duplicated raster lines, GSU watchdog or abort in that log.

## Changes

- Enable the previously target-validated Mode 2 OPT cache in production.
  Extend it to ordinary 8x8 4bpp BGs without mosaic in diag1/diag2.
  Ordinary rows key on wrapped world X/Y and ignore unused BG3 coordinates
  and dependencies. OPT and ordinary keys are disjoint. No additional
  decoded-line array or changes to the GS presentation path.
- Validate precisely at 16-word aligned 4bpp tile granularity (existing
  VRAM stamps) rather than 32-word pairs. Map pages remain conservative.
  Memoize shared current/previous epoch page masks after a repeated pair;
  streaming writes keep the original short validation path. Clear memo
  and decoded entries on epoch wrap.
- Repeated invalidations back off 3, 7, then 15 probes; change of key or
  hit resets this. Use exact shifted opacity/priority classification to
  expedite composition. Unsupported modes, large tiles and mosaic use
  the established decoder; no guessing at colors or visibility.
- GSU partial pixel-row read/modify/write: after previous buffered RAM
  access completes, batch intermediate plane clocks and direct RAM
  commits only if no pending ROM event and power-of-two RAM mirroring.
  Retain byte ordering, mirrored alias behavior, final buffered write,
  exact clocks and fallback. Do not modify instruction semantics.
- Diagnostic line `[snes-mode2-cache]` distinguishes normal and OPT hits,
  store attempts, adaptive skips and unsupported lines. A build without
  ordinary BG cache logs normal-enabled=0. No new frontend choices.
- Build-only bisect: `SNES_BG_CACHE_OPT=0` disables both Mode 2 caches;
  `SNES_BG_CACHE_MODE2_NORMAL=0` disables the ordinary addition. The
  ordinary addition is on by default in diagnostic builds and off in
  production pending EE data. Host controls: ROMLAB_BG_CACHE_OPT and
  ROMLAB_BG_CACHE_MODE2_NORMAL.

## Tests

- 86,016 full-width raster line comparisons per RomLab configuration
  (warm/cold/disabled): mixed ordinary/OPT, scroll wrap, large target and
  offset-source maps, mosaic, CGRAM, color clipping and main/sub toggles.
  Normal/diag1/diag2 self-tests passed. Mixed host fixture is slower with
  caching (86.904 vs 71.289 ms normal host), hence ordinary mode remains
  diagnostic-only until target comparison. 18,588 OPT and 28,848 ordinary
  hits demonstrate both branches exercised.
- 8,192 randomized dependency oracle cases, exact page-memo masks, adjacent
  CHR tile and epoch tests; existing PPU/HDMA/VRAM and GS carrier tests pass.
- GSU reference differential in normal and deep configurations: 32,768
  opcode/prefix/clock/revision cases with 294,912 snapshots, 16,384 memory/
  pixel cases with 49,152 snapshots, 14,080 operand edges with 28,160
  snapshots. Identical digests. GO batch oracle: 100,000 states per mode.
- Integration: 1,536 native polling, 120 IRQ/NMI, 32 Super FX synthetic
  ROM and 160 CPU/HDMA frame checkpoints match. Synthetic bus SRAM
  signatures EF728F78 and 38E8A234 match.
- Seven interleaved GSU host benchmark medians (normal):
  pixel workload 6.29% less time at CLSR=0 and 4.25% at CLSR=1;
  mixed +4.13% / -3.68% less time; operand -3.56% / +0.82%.
  Deep pixel workload +3.66% / +5.45%; not a uniform speedup.
  Host tests do not measure PS2 EE performance.

Use diag1 with the same settings and frameskip off. Compare the same
Star Fox opening and gameplay scenes, especially the prior slow section.
Inspect `[snes-mode2-cache]`, BG map/CHR/validate/store/restore, CPU,
GSU, HDMA, PPU and overall capacity. No PS2 toolchain was available here.
