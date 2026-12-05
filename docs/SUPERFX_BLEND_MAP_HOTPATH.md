# Super FX / fixed-color blend and Mode 2 tilemap hotpaths

Overlay on SuperFX-Structural-Hotpaths.zip. Retain @yan00png's
GSU restoration/timing reference and credits. No game-specific hacks,
guest clock changes, new frontend options, video modes or frameskip.

## Target evidence

The 2026-12-05 00:35 diag1 Star Fox log confirms the previous batch:
frames 360–1320, capacity 37.98 -> 39.58 FPS, mean frame ticks
7,761,627 -> 7,445,077. Identical polling, VRAM and CHR workload counts.
13,021,972 of 13,082,496 VRAM upload bytes used direct DMA over all
3,840 reported frames. No raster lines missing/duplicated or GSU aborts.
Frame 2760 measured 31.3 FPS capacity, 43% GSU, 26% PPU and 15% blending.
GS copy cost reached 6,452 ticks/line versus ~1,650 in lighter scenes.
Audio underruns persist (8,554 cumulative at the end), so a larger queue
alone is not an emulation-performance fix.

## Changes

- Fixed-color composition: renderer-owned LUT now tracks exact source
  RGB changes through palette rebuilds and individual CGRAM updates.
  Cache hits check a 32-bit effect epoch, rather than fetching packed
  source RGB and comparing a 64-bit tag on every affected pixel.
  Half/full effects use different entries; subtraction, carrier and
  brightness are included in the effect. Epoch wrap clears validity.
  Generic callers retain the self-validating source/effect cache.
  The renderer owns and supplies the cache whenever using Bound=true.
  Actual 32/16-bit output, clipping, brightness and masks are unchanged.
  Approximately 5 KiB additional cache metadata in EE memory.
- Mode 2 OPT: keep tile descriptors independent of decoded CHR rows,
  with conservative stamps for both target map and BG3 offset map.
  When CHR changes but source maps and scroll are still valid, reuse
  the 33 descriptors without fetching tilemap data or copying scratch
  arrays. On a miss, decode descriptors directly into their cache entry.
  Always redo CHR decoding and opacity/priority masks after a pixel
  cache miss. Scratch map state remains invalidated. Epoch wrap clears
  the descriptor cache too. Restricted to existing eligible Mode 2 OPT
  lines; approx 110 KiB additional EE RAM, not scratchpad or GS memory.
  New diagnostic: [snes-opt-map] reused=N.
- GSU: combine nonnegative pending ROM/RAM-delay tests and reuse the
  already fetched source register in MOVE. Specialize RPIX plane reads
  for 2/4bpp and retain 8bpp and irregular/tiny SRAM mirror ordering.
  Exact cycles, pending writes/ROM events, prefixes and bus rules remain.
- DMA, CPU/HDMA scheduler, audio DSP and carrier geometry retained.
  No new VU path is enabled; avoid moving sequential GSU state to the VU
  without target-side validation.

## Host benchmarks

Seven interleaved before/after medians in identical workloads.
Positive means reduced wall time; these are not PS2 FPS gains.

Fixed-color/GS composition:
- clipped mixed groups +14.97%; subtract/clip +13.18%;
- true subscreen math -0.80%; uniform fixed-color +28.32%;
- fixed effect changed every line +12.73%;
- CGRAM changes +22.09%; effect changes every 16 lines +21.67%.

GSU, normal / light diagnostics / deep:
| Workload | CLSR | Normal | Light | Deep |
|---|---:|---:|---:|---:|
| mixed | 0 | +4.99% | +11.11% | +4.68% |
| mixed | 1 | +0.48% | +8.62% | -2.22% |
| operands | 0 | +6.44% | +5.26% | +4.40% |
| operands | 1 | +0.26% | +4.09% | +3.15% |
| pixels | 0 | +1.67% | +2.86% | +2.66% |
| pixels | 1 | -1.21% | +4.55% | +2.21% |

The mixed Mode 2 fixture's warm-cache host median fell from 90.687 to
87.351 ms (3.68%); timing is noisy and still slower than disabled
cache on the host. Target data is needed to confirm the new path.
10,063 actual descriptor-cache hits were observed.

## Validation

- 8,192 additional fixed-color line comparisons across palette,
  brightness, half masks, clipping, effect/carrier changes and epoch wrap.
  Existing 65,536 color conversions, 24,576 window cases, 16,384 mixed
  math lines, 2,048 dim cache and 1,024 fixed cache lines pass.
- ROM Lab normal, light and deep each pass 86,016 full-width raster line
  comparisons, including mode transitions, VRAM updates, palette, fine
  scroll, window/priority, both layer masks, and 504 DMA cases.
- GSU differential 294,912 opcode snapshots, 49,152 pixel/memory
  snapshots, 28,160 operand snapshots; exact hashes. GO batch oracle
  100,000 states per mode. ROM Lab 1,536 native poll, 120 IRQ/NMI,
  32 synthetic Super FX, 160 CPU/HDMA checkpoints and 128 beam poll
  phases match. Synthetic SRAM/VRAM CRC tests pass in all builds.
- PPU hotpath, hardware accuracy, audio mixer feedback, and GS carrier
  tests pass. No EE cross-compiler available here; CI and target tests
  remain required.

Recommended: diag1, same settings, frameskip off. Compare frame ranges
360–1320, then the heavier gameplay around 2640–2880 if reproduced.
Check [snes-opt-map], [snes-mode2-cache], [snes-gs] copy cycles and
fixed-sub-lines, GSU/CPU, HDMA, overall capacity, audio underrun rate
and raster stability. Do not compare different gameplay sequences
as if their workload were identical.
