# Mode 0 and Mode 3 decoded BG-line cache

Base: c3626220 (CPU/APU synchronization and adaptive RF-AUDS2).

## Native bottleneck

The PCSX2 Diag1 Tales of Phantasia name-entry fixture produced stable
Mode 0 windows at guest core frame 720–960: 6.81M EE cycles/frame
(43.3 FPS theoretical core capacity; actual presentation near 30 FPS).
The BG CHR phase accounted for 27% of core cycles; each 120-frame
window decoded 3,088,800 2bpp rows and bypassed the line cache 93,600
times. CGRAM/HDMA effects continue per line, so caching final RGB or
skipping frames would be incorrect.

Extend the existing decoded indexed BG plane/opacity/priority cache
and pre-map dependency memo to normal-resolution Modes 0 and 3.
No additional cache storage is required. Mode 0's per-background
palette base, mode, map layout, scroll/quadrant and priority remain
part of the existing identity; CGRAM, window, color math and OBJ
composition still execute on each line. Mode 3 8bpp region validation
covers all 32 VRAM pages. A normal 16x16 tile can access character
indices above 1023; retain exact physical wrap and the extra
conservative dependency page when applicable. Mode 2/4/6 OPT, hires
Mode 5, Mode 7, DSP-4, guest clocks and RF-AUDS2 are unchanged.

The lab's diagnostic parser now records rate, BG cache/depth, PPU
stage and rendered/skipped windows alongside core frame numbers.
It accepts the old and new early-cache log labels.

## Validation

- Portable ROM Lab: 3,600 frames each of Tales, Star Fox and
  EarthBound, plus 1,800 frames of a deterministic name-entry route.
  All 12,600 frames match the prior core's deterministic hashes.
- Synthetic cold/warm renderer equivalence: Modes 0/1/3/5, 8x8 and
  16x16 tiles, all map arrangements, scroll, color math and VRAM
  mutations. Early-probe and cache key/stamp coverage widened to the
  additional modes.
- PPU hotpath/HDMA/VRAM/CHR tests passed; lab parser tests passed.
- Portable wall-clock timings are not PS2 FPS. Native performance
  must be measured in matched core-frame windows, separately from
  correctness and actual displayed FPS.
