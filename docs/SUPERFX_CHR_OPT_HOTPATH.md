# Super FX pixel packing and Mode 2/4 PPU hot paths

Follow-up to SUPERFX_PIPELINE_PIXEL_HOTPATH.md. Preserve the timing and bus
reference contributed by @yan00png.

The Star Fox gameplay diagnostic (2026-12-04 20:33:52) showed Mode 2 offset
per tile active over visible lines, ordinary decoded BG line-cache bypass,
and roughly 1.5 million 4bpp CHR row requests per 120 frames. The following
changes reduce overhead without changing the PPU presentation path or clocks.

- GSU: pack eight pixel colors using a native little-endian 64-bit load,
  without assuming alignment; use an anti-diagonal SWAR transpose and
  consume planes from the high byte. Preserve existing plane order,
  coverage, pending write address, data and latency.
- 65C816: allow a validated GO polling slice to batch even a single complete
  iteration. Finish the residual phase through the existing validated
  mapping when GSU is still running, without crossing the line deadline.
- PPU: 8x8 Mode 2 and 4 offset map fetches work in tile-column units, share
  screen selection, and hoist base Y. Fine X remains in the compositor.
- CHR: 2bpp and shared 4bpp BG/OBJ cache entries already contain per-row
  validity masks; partial VRAM writes now invalidate only affected rows.
  Both 4bpp plane pairs invalidate the same row. Full VRAM invalidation
  and cache sizes are unchanged.
- No new VU/MMI assembly, timing changes, HDMA changes or forced frameskip.
  The PS2 EE cross compiler is unavailable in this environment, and target
  assembly and real hardware performance remain unverified.

## Verification

The host GSU differential fixtures compare 744,448 snapshots across
normal/deep builds. Pixel packing checks all 98,304 cases including coverage,
2/4/8bpp and unaligned input. The CPU/GSU batch fixture compares 200,000
states. PPU fixtures compare 32,768 Mode 2/4 map fetches per configuration,
including wraps, unsigned scroll overflow and varying offsets; CHR
invalidation checks 4,096 randomized ranges each in shared and OBJ-only
configurations against word-by-word validity updates. Existing HDMA, DMA,
Mode 7, masks, mosaic, VRAM, palette and tile-map tests also pass.

The seven-run interleaved host microbenchmarks are not PS2 FPS measurements.
Experimental inlining, branch removal and carry changes were discarded
after a mixed-workload regression. With only pixel packing changed in the
GSU interpreter, host normal-build timings were within about 3.3% of
baseline and deep-build timings within about 5.2% (mixed directions).
The native load is intended for the EE; improvement is not established
until target testing. The primary expected benefit is PPU work reduction.

## Target test

Build the usual normal/diag1/diag2 ELFs. Run diag1 with the same Star Fox ROM
and gameplay route, same emulator settings and frameskip disabled.
Collect the emulog for comparable 120-frame intervals. Compare raster
mode, CHR requests/hits/misses, PPU, CPU, GSU and capacity FPS, while checking
title and gameplay correctness. No changes to settings, display or audio.
