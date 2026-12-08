# DSP-4 / Mode 7 follow-up — 2026-12-08

The prior raster IRQ fix is intentionally untouched. In the diag1 Top Gear
3000 capture, a 120-frame intro window (f=1800) averaged 4,749,805
EE ticks vs 4,915,200 available per NTSC frame, without DSP-4 data transfers.
A racing window (f=8160) averaged 4,743,705, with a 5,259,234 peak.
The racing DSP-4 sample estimate was about 180–206k ticks/frame; CPU, PPU
and HDMA still matter. CPU and PPU-sync costs overlap, so do not sum
inclusive percentages.

## Changes

* Reuse raw Mode 7 indexed scanlines when the exact transformed coordinates,
  screen-over mode and VRAM generation match. Two identical requests admit a
  line; a changing transform does not copy pixels into the cache. Only VRAM
  words 0–0x3fff can be read by Mode 7. Writes crossing into that region,
  reset/load, a different VRAM owner or generation wrap invalidate correctly.
  The raw line is cached before mosaic, opacity, EXTBG, palette, windows and
  blending. The cache uses ~72 KiB; VU0 shadow keeps the uncached reference.
* DSP-4 road commands 01, 07 and 08 use a small exact integer reciprocal
  table for common segments and combine the two factors before multiplying
  the coordinate delta. No protocol, command timing or serialized state
  fields change.
* Unroll the 2/4-byte HDMA queue group; skip per-byte forbidden-A-bus checks
  only for a group already proven to stay in a mapped full cartridge/WRAM
  bank. No change to queue ordering, admission, clocks or individual bus
  values. The capture had ~252,000 grouped bytes per 120 raced frames.

## Validation and target testing

Compare ROM Lab reset-only traces from the same cartridge dump (CRC32
A20BE998), input movie and core configuration. 2,400 intro frames without
input and 7,200 frames from boot through selection/racing were compared to
the prior main. The ROM and personal diagnostic capture are not included.
The input movie is `tools/romlab/top_gear_3000.input`; use a personal dump.
For example, after building two ROM Lab versions:

```sh
romlab-before run --rom "$ROM" --input tools/romlab/top_gear_3000.input \
    --frames 7200 --trace before.jsonl
romlab-after run --rom "$ROM" --input tools/romlab/top_gear_3000.input \
    --frames 7200 --reference before.jsonl
```
Host timings are not PS2 timings. Use release ELF for gameplay and diag1
for equivalent diagnostic comparisons with the same track, settings and
HUD. Observe the intro Mode 7 cost and race DSP4/HDMA/CPU frame budget,
core-over counts and picture/audio correctness. Avoid frame skipping or
interrupt-timing changes to hide a performance problem.
