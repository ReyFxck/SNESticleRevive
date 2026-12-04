# Production raw compositor (2026-12-04)

The visually confirmed CPU-all-rows path (formerly raster probe 2) is now
the only PS2 compositor in every build. Settings no longer expose a raster
selector and L3+R3 no longer changes the rendering path. 480i/240p/1080i and
independent viewport behavior are unchanged. Historical sections below
describe previous experiments only, not current options.

Passive diagnostics remain: raster coverage, GIF submissions, frame geometry,
field/flip samples, GS timing and CPU/HDMA/PPU timing. The legacy numeric
mode/producer fields are both 2 for log-parser compatibility. Expect 75
raw submissions for 224 contiguous lines, or 80 for 239; no indexed/math
submissions. Deep builds sample the first raw staging row before submission
and after GIF completion (not a GS VRAM readback).

The old GS palette/attribute/intermediate textures are no longer reserved
(160 KiB returned to GS VRAM). Native-hires rows now join ordinary batches;
forced blank retains raw zero-filled rows. No change to SNES bus timing,
scanout registers or final game scaling. The new exclusive timing line
reports CPU and HDMA time minus their nested PPU sync; those percentages
are not an exhaustive disjoint breakdown of every CPU subsystem.

---

# PS2 raster isolation and GS fill experiment

Base: 3180563 (main). No changes to SNES timing, video mode, menu
transform, audio, storage, or default screen sampling. Diagnostic
ELFs (SNES_DIAGNOSTICS=1 or 2) cycle volatile modes with L3+R3
(hold L3, tap R3). Release ELF has no diagnostic hotkey.

| Mode | Purpose |
|---|---|
| 0 Normal | Original submission and full framebuffer clear; row accounting only |
| 1 Single row | Identical indexed/CLUT path, but flush each direct-main scanline separately |
| 2 CPU all rows | EE expands palette, masks, color math and brightness; raw GIF writes final color rows, including forced blank |
| 3 GS ruler | Normal game path, rightmost eighth drawn as physical GS sprites with alternating row colors |
| 4 Test pattern | Deliberately replace game carrier with known rows, compare left textured portion and right GS sprite ruler |
| 5 Border clear | Normal game path, experimental clear only outside the opaque game rectangle |
| 6 GS fixed XY | Indexed GS renderer, constant XYOFFSET and absolute output sprite Y |

Test on 480i, 4:3, nearest, scanlines OFF, default offset and overscan.
For performance, compare mode 0 and 5 in identical scene, after status
message disappears; avoid modes 1 through 4 for benchmarking.
Pattern mode intentionally replaces the current game image; return to
normal and wait for a newly rendered frame. Avoid opening the menu or
using save states while the pattern is active; it is not a gameplay mode.
Use raw ROMs and repeat the same transition in each relevant mode.

Enable Diagnostic File Logging in settings, capture emulog.txt, and
send a screenshot or video with the mode indicated. At least a few
seconds per mode. L2+R2 opens the usual menu; do not change TV mode
during a comparison.

Logs:
* raster: destination row submission coverage for last completed PPU frame.
  producer is mode during rendering, mode is current presentation setting.
  Missing/dup count visible rows never submitted or submitted multiple times.
* raster-gif: command submissions and row counts for math, direct indexed
  spans, raw color uploads, and black spans.
* raster-fit: backend dimensions, GS interlace/field mode, draw buffer,
  destination rect, UV endpoints and filter.
* raster-window: observed bad frames and maxima since last report;
  detects transient coverage faults even when current coverage is healthy.
* existing snes-gs/target frame counters provide timing baseline.

Coverage is a software audit of row destinations at GIF submission, not
a VRAM readback or proof of GS rasterization. A clean report is compatible
with a raster bug. If pattern left is broken but right ruler is clean,
suspect final texture sampling/upload; if both show the same defect,
suspect downstream physical raster/flip/deinterlacing. If only the real
game is broken, examine earlier PPU/blender work. Mode 1 versus 0 isolates
batching; mode 2 now isolates the full regular GS blender, including color math. Native hires lines already use raw upload.

Border-only clear is not enabled by default. At 640x480, 224 rows doubled
occupy 640x448; clear area falls from 307200 to 20480 pixels (93.33% fewer
clear pixels, not 93% faster rendering). Correctness depends on actual
opaque blit coverage, so visual validation on real hardware is required.
Host tests cover geometry, packet encoding, trace counts and border
partition; they do not model the GS or display hardware.

## Follow-up: menu selector and field timing (2026-12-03)

The diag1/diag2 configuration menu now exposes GS Diagnostic > Raster probe
at the end of the scrollable settings list. Select a mode with left/right;
it is temporary and does not change video.cfg. Return to the game normally.
The L3+R3 shortcut remains available. Square (reset defaults) resets the probe.

raster-fit is emitted on configuration/geometry changes only; unchanged
480i geometry no longer repeats every reporting window. raster-flip reports
samples of CSR.FIELD (bit 13, read after gsKit_sync_flip), repeated field
samples and repeated ActiveBuffer indices. These are sampled observations,
not exact vblank interrupt counts; correlate with the existing ps2-cadence
and ps2-vblank-irq reports. No changes are made to the physical CRT registers.
The menu still has only the original three video choices: 240p/288p, 480i,
1080i. Raster probes are separate from video modes.


## Full raw-color comparison (after cb39e19)

The previous test 2 bypassed only direct-main lines. In a color-math-heavy
race this could leave most of the suspect GS path active. Mode 2 now uses
the EE for every standard row, including forced blank; the same output
carrier, PPU layer renderer and 480i presentation are retained. The CPU
arithmetic matches existing GS blend masks/brightness approximately
(rounding may differ). This is a diagnostic, not a production optimization.

Repeat the exact same car selection and hill transition in mode 0, mode 1,
then mode 2. In mode 2 raster-gif should show raw rows rather than indexed
or math rows. If only mode 1 solves it, isolate batching. If only mode 2
solves it, investigate GS offscreen raster/texture state. If neither does,
investigate earlier PPU layer composition, scroll/mosaic/HDMA and upload
synchronization; clean ruler and pattern alone do not exclude all GS faults.


## Fast raw path and fixed GS coordinates

The reported CPU-all-rows run confirmed 224 raw rows, no indexed/math
sprites, and visually correct output. Simple rows cost about 4910 measured
cycles each and some 120-frame windows took about four seconds. Mode 2 now
uses a native-index palette LUT for direct rows (invalidated on palette
changes and frame begin), and uploads up to three contiguous raw rows per
GIF chain (3 KiB, bounded by the lookup-table scratchpad region). Force
blank joins the same batch. Native hires flushes pending batches first.

Mode 6 retains the normal indexed GS rendering and moves output sprites
using absolute Y instead of changing XYOFFSET. Both represent the same
nominal destination rectangle; this tests the GS primitive path without
changing CRT registers, scaling, SNES timing or palette math. Try mode 6
first, then mode 2, and keep mode 0 as a reference. Mode 2 should report
75 raw submissions for 224 uninterrupted rows (74 batches of three and
one batch of two); native-hires boundaries can increase that count.

## Packed CPU color math

Mode 6 did not fix the reported line defect. Mode 2 remained visually
correct, with 75 raw transfers per 224 rows. The new log showed approximately
3094 median copy cycles per direct-only row window, but up to 11019 in
mixed windows. CPU raw color math now uses three independent 10-bit lanes
for RGB saturation and subtraction, calculates brightness once per row,
and specializes fixed-color, add/subtract, full intensity and carrier
format outside the pixel loop. Unaffected eight-pixel groups use the LUT.
A CGRAM single-entry update refreshes only that entry in both LUTs.
The scalar probe is retained as an independent comparison in host tests.
No production GS path or timing change; compare mode 2 only for now.

## Uniform and sparse color-mask fast paths (after b2c3fb6)

In the latest diag1 mode 2 capture, direct-only windows had a median of
2331 copy cycles per row, down from 3094. The worst mixed window mean
fell from 11019 to 5951. Remaining slow frames coincide with both
fixed-color effects and substantial PPU synchronization inside HDMA.
Do not sum inclusive CPU/PPU/HDMA timings: they overlap.

Skip packed arithmetic for fully clipped groups and for unaffected
pixels in mixed masks. For uniform fixed-color groups choose the half
rule outside the inner loop; brightness-only groups skip add/subtract.
The host comparison now exercises these uniform groups explicitly,
including both formats, all intensities, add/sub and fixed/subscreen.
No change to HDMA timing or 480i; continue testing mode 2.

## Fixed-color effect reuse (after 13ffd05)

The latest mode 2 capture reduced the worst mixed-window copy mean from
5951 to 4214 cycles, while direct-only median remained 2331. It reported
87 slow frames in 8160 measured frames, vs 111 in 8040 in the previous
run (not matched gameplay). The race-transition window at about 62s
included 56 slow frames and 12544 fixed-sub rows out of 26880.
Cache fixed-color results keyed by packed source RGB, half flag, fixed
color, intensity, subtraction and carrier format. A CGRAM write changes
the actual source key, so the cache cannot reuse a stale palette result.
The cache is reset at frame begin and effect changes, and is used only
by the diagnostic raw compositor. Compare again at race start and tunnels.
Host tests cover 1024 repeated/mutated lines in addition to previous tests.
