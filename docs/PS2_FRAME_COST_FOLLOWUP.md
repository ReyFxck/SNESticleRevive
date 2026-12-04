# Frame cost follow-up (2026-12-04)
Base: fd7c12e18d7ef3b459732e82ca82160c711065e6.

## Why
The 14:41:26 diag2 Top Gear 2 run rendered 12600 frames, with 42
slow core frames (all before frame 1800), zero missing/duplicate raster
rows and 255 late presentation intervals. The previous diag1 run had
74 slow frames and 94 late presentation intervals in 8160 frames.
The first 8160 frames had 700 vs 479 audio underruns; this is not a
controlled comparison because diag2 adds capture/report work. The
IOP reported no missed DMA refills, and the EE reported no backpressure.
The audio queue did hit zero. A full ring alone does not prove continual
headroom; frame timing and delivery must be measured together.

## Changes
- Restore one async occupancy refresh at the start of the main loop,
  giving scanline service time to collect it before fresh PCM arrives.
  Keep frame-end idle stats suppressed. Poll fresh PCM before report
  work. On a zero admission, retain the exact queued prefix and query
  free space before retrying a full ring. No sample dropping, sample-rate
  change, IOP binary change, or changes to DSP/echo/resampling.
- Gameplay diagnostic serial output is queued by the main EE thread and
  drained before presentation, after pending audio is serviced. Start at
  most four complete lines per frame and stop starting additional lines
  once 0.5 ms has elapsed. A single SIO call is still synchronous and may
  exceed this soft budget. Overflow drains oldest lines rather than losing
  records. Menu/boot output stays immediate; leaving gameplay drains the
  remaining queue. The separate file capture path is unchanged. Serial
  timestamps now describe emission, not exact event time; use explicit
  frame numbers and cycle counters for comparisons. The new
  [ps2-log-drain] pending/highwater/forced record identifies queue pressure.
- diag2: automatic capture period 600 frames, anomaly cooldown 360 frames;
  first and manual captures retained. diag1 same 120-frame report period.
- Color math: effect/source tags avoid clearing 512 cache slots on each
  fixed color, brightness or add/sub transition. Dim hits compare packed
  source before conversion, and unmasked dim lines skip mask processing.
  Intensity zero uses the same alpha/black output as the scalar oracle.
- Background dependencies: expand the exact row memo from 32 to 128 slots
  per BG and mix tilemap quadrant/half selection into the index. No change
  to full key validation or VRAM write invalidation. Remove cross-index
  scroll search, which cannot succeed: ScrollStep changes only X while the
  cache index depends on row Y and tile size.
- No change to the production raw raster, 480i field geometry, HDMA order,
  framebuffer scaling, or GIF transfers.

## Validation
Host adapter plus full-ring no-repeat-submit test, diagnostic line FIFO
8192 ordered records and wrap, packed color math / both carrier formats,
dim and fixed color cache mutation tests, BG cache scroll oracle and
world-row index invariant, VRAM generation oracle (12288 region memo
comparisons), HDMA hotpath (32768 scanlines), deep capture schedule,
mixer feedback hashes, and portable ROM Lab compile pass.
Actual PS2 ELF cross-build and on-device performance remain unverified.

## Next test
diag1, no frameskip, same Top Gear 2 race and region. Play country/title
intro, starting grid, distant cars, hills and tunnels. Exit to the menu
after the run to drain pending serial reports. Compare equal-length windows:
exclusive HDMA, PPU/color math, BG validation/restore, late presentation
intervals, audio underruns/silent frames and queue pressure, keeping
raster missing/duplicate submissions at zero. Check audible pops and
horizontal line integrity independently of log counters.
