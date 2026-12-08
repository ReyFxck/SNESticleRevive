# Mode 1 pre-map decoded-line probe (2026-12-08)

## Evidence from the post-audio / scratch-LUT capture

Top Gear 3000 (NTSC), diag1, 14,280 frames. At f=9480 the core averaged
4,751,898 EE Count ticks/frame, with 31 late presentations in 120 frames.
The BG renderer spent 122,358 ticks/frame in map fetch, 380,116 in CHR
fetch, and 212,013 in main composition. 42,616 decoded line hits and
13,469 map reloads were reported in that window. CPU and PPU costs
overlap; these are not independent percentages of the same frame.
Earlier audio recovery was confirmed subjectively and reduced underruns
from 1,538 to 135 in the first 9,960 frames (different gameplay runs).
Do not change its policy in this patch.

## Change

The decoded Mode 1 cache used to look up every tile descriptor needed
for a map-row reload before asking the exact dependency memo and decoded
line cache whether the line already existed. Probe both before decoding
descriptors:

- Reconstruct the existing abstract tile map state (including screen
  quadrant, 16x16 horizontal/vertical halves and fine scroll).
- Reuse the same row memo and exact region guard. No new invalidation
  policy; an unknown memo, changed region, config/count mismatch, epoch
  wrap or line-key mismatch uses the established decoder.
- A hit restores the indexed pixels and opacity/priority masks through
  the existing cache restore functions. Invalidate the scratch tile
  descriptor state; a later miss fetches all required descriptors.
- Limit early probe to ordinary aligned Mode 1 2/4bpp non-mosaic rows.
  Preserve all other modes, offset, hires, mosaic, windows, subscreen,
  OBJ, palette and dynamic IRQ/HDMA ordering. No ROM-specific shortcut.
- Keep the helper out of line to limit the main renderer's instruction
  footprint. No extra cache memory or changes to serialized state.
- `SNES_BG_CACHE_EARLY_MODE1=0` is a compile-time A/B fallback.

## Validation

ROM Lab self-test compares identical synthetic scenes with the early
probe disabled, enabled, and forced cold decoding every row. Covers
8x8/16x16 tiles, one/four-screen maps, horizontal wrap, raster scroll,
three BGs, main/sub, mode transitions, mosaic, and VRAM mutations.
49,152 line comparisons matched exactly. 29,130 early cache hits;
actual tilemap reloads fell from 20,320 to 11,300 (-44.4%). This is a
work-count reduction in synthetic scenes, not a PS2 FPS estimate.
Other ROM Lab self-tests (including integrated DSP-4 same-line IRQ)
remain enabled. The VRAM stamp tests include early memo guards.

## Target comparison

In diag1, `[snes-bg-line-cache]` adds `early-mode1`, the number of
successful pre-map probes. Compare `[snes-raster]` bg map reloads,
combined map+CHR ticks, core budget, and late cadence on the same race.
Early restoration now executes inside the measured map phase, so do
not compare map ticks alone or sum them with nested restore timing.
Compare audio and raster appearance as well. Host tests do not execute
R5900-specific assembly or show target speed. No retail ROM in repo.
