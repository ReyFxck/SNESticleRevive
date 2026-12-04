# PS2 raster isolation and GS fill experiment

Base: fdecd4f (main). No changes to SNES timing, video mode, menu
transform, audio, storage, or default screen sampling. Diagnostic
ELFs (SNES_DIAGNOSTICS=1 or 2) cycle volatile modes with L3+R3
(hold L3, tap R3). Release ELF has no diagnostic hotkey.

| Mode | Purpose |
|---|---|
| 0 Normal | Original submission and full framebuffer clear; row accounting only |
| 1 Single row | Identical indexed/CLUT path, but flush each direct-main scanline separately |
| 2 CPU direct | Direct-main rows expand final calibrated palette on EE, bypass indexed GS sprite/CLUT; complex color math still uses GS |
| 3 GS ruler | Normal game path, rightmost eighth drawn as physical GS sprites with alternating row colors |
| 4 Test pattern | Deliberately replace game carrier with known rows, compare left textured portion and right GS sprite ruler |
| 5 Border clear | Normal game path, experimental clear only outside the opaque game rectangle |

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
batching; mode 2 further isolates indexed texturing for direct-main rows.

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
