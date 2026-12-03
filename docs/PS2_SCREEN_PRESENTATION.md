# PS2 screen presentation: raster phase and visible lines

The reports of horizontally missing pixels in SNES glyphs and intermittent
vertical shake on real PS2/ARMSX2 predate the CPU/HDMA timing update. This is a
targeted presentation experiment, not a change to the emulated PPU, CPU, HDMA,
or audio. It needs testing on the target.

## Confirmed source-level issues

- The generic PolyRect path adds 8 (half a source texel) to both UV endpoints
  regardless of the destination scale. The GS samples at integer pixel centres
  and the centre of a texel is at n+0.5. With 2x vertical replication the ideal
  phase is 0.25 source texel, not 0.5. In the nearest-sampling model, the old
  phase samples alternating adjacent source rows within a physical row pair.
  The exact old gsKit conversion and the television's field handling still
  need target validation.
- The output was 240 logical lines tall but placed at Y=7 (Y=5 for NES 240p),
  beyond the bottom of the 240-line canvas. The SNES carrier has actual
  visible rows 1..224 or 1..239. Select those explicitly and centre them at
  integer positions, instead of exposing unused/stale rows.
- gsKit aligns the vertical display origin to even raster parity for
  interlaced output at init. The later overscan/user-offset calculation could
  undo it. Keep the combined effective origin even.

## Implementation

The final screen sprite uses a fixed-point A+D packet, with explicit exclusive
UV/XY endpoints, scale-dependent sampling phase, TEXFLUSH, TEX0, TEX1 and
region clamp for the visible texture range. The usual texture clamp is restored
after the sprite. The GS framebuffer modes, buffering, timing, UI primitive
paths, and SNES 512-dot carrier are retained; sharp and smooth filters are
still selectable. The optional scanline overlay follows the actual image.

Overscan retains its existing PCRTC crop semantics; use 0 when testing for
missing rows. Native 240p is useful as a control, but not all HDTVs accept it.
480i itself can still exhibit ordinary CRT/TV interlace flicker.

The new [video-layout] message records active mode, field/interlace, framebuffer,
display dimensions, magnification, start, game flag, overscan, and filter on
mode/viewport/setting changes.

## Regression tests

Run bash tools/videotest/test_screen_blit.sh. The host program checks the real
packed register data, bounds, clamp, buffer sentinel, old half-texel phase
mismatch, and all destination-row samples in both 1x and 2x height.
It covers 72 combinations, 59100 samples. This is a fixed-point mathematical
model and packet test, not a GS emulator or a capture from a physical PS2.

References:
- https://lukasz.dk/files/gs-perfect-sprite.pdf
- https://github.com/ps2dev/gsKit/blob/master/ee/gs/src/gsInit.c
- https://github.com/ps2dev/gsKit/blob/master/examples/modetest/modetest.c

## Target A/B

Use Mega Man X menu and sprite text, Super Mario World Star Road, and the
previous Top Gear 2 scene. First test 480i, nearest, overscan=0, X/Y offsets=0,
scanlines off. Then 240p on a compatible display, then 1080i if supported.
Compare old/new in ARMSX2 and on the same PS2/TV input. Capture [video-layout]
and whether a line is permanently missing or moves with the field. If the
problem persists, compare the pre-presentation GS carrier to the output using
a numbered row pattern and inspect the GS scanout.

## Follow-up: field comparison in the same ELF

A target report after the first experiment still shows possible missing rows
and a distorted FPS glyph. A still image cannot establish whether a line is
actually missing or whether the two fields are reconstructed incorrectly.
The FPS overlay bypasses the SNES PPU, but has its own font rasterizer.

- **480i (default), ID 1**: restore the old PolyRect composition and original
  480i display offset behavior, keeping diagnostic logging.
- **480i (Exact test), ID 5**: reproduce the previous experiment unchanged.
- **480i (Frame test), ID 4**: same exact blit as ID 5, but use GS_FRAME and
  640x240 source, retaining the horizontal 512-sample gameplay window.
  This follows gsKit modetest's half-height interlaced FRAME setup. The
  font rasterizer scales using framebuffer height, so glyphs may appear
  narrower in this test; use in-game text and moving edges as primary evidence.
- Existing 240p and 1080i modes are unchanged. No core changes.

Set scanlines off, overscan 0, offsets 0, sharp filter and widescreen off.
Save and restart the ELF for each mode. Keep the ARMSX2 deinterlacer fixed
while comparing. If ID 5 is worse than ID 1, the exact blit experiment is
implicated; if ID 4 improves compared with ID 5, the field scanout path is
implicated (including effects of framebuffer height). On a compatible display,
240p is another useful reference. The physical PS2 remains the authority.

See also PS2SDK FFMD definitions: https://github.com/ps2dev/ps2sdk/blob/master/ee/libgs/include/libgs.h

## Fixed-window follow-up

The previous test did not conclusively isolate missing rows. A separate
source-level problem exists in interlaced display positioning: gsKit clears
bit 0 of StartYOffset, so aligning the combined Y offset and then passing
the correction as an odd offset fails if overscan made StartY odd. Align
the final StartY instead and pass zero StartYOffset in all interlaced modes.
[video-layout] now uses DLog, not the invisible printf route. The original
default 480i sprite remains the comparison control.

New ID 6, **480i (Fixed window)**, uses a 512x480 full-height FIELD
framebuffer in both menus and games. The 512 source pixels at five VCK each
match the original 640 at four VCK. The exact blit maps each SNES row to
two adjacent rows, and the 4:3 scanout registers stay unchanged on menu
transitions. With widescreen enabled its normal aspect switch is retained.
The 512x480 allocation is managed by the same dynamic VRAM layout.
This is a controlled target experiment, not proof of a hardware fix.

Compare with 480i (default), Exact test, Frame test, and 240p if supported.
Use the synthetic stripes and horizontal scroll ROMs; record [video-layout]
and [video-viewport]. Keep overscan/offset/scanlines/widescreen off and use
sharp filter. The mode is opt-in; saved choices retain their IDs.
