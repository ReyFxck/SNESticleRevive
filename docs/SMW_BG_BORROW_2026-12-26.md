# Normal BG scanline cache: compose without a temporary pixel copy

Baseline: `8284c50396bc4830b8cf23406428c20e6627c1af`.

The decoded normal BG cache previously copied a 33-tile (264-byte)
indexed row into the render scratch buffer, then read the same pixels
during composition. For non-mosaic Mode 0/1/3 hits, use the immutable
cache row as the source for that scanline instead. Restore the opacity
and priority masks as before. Both cache ways are supported. A
per-layer marker prevents a subsequent identical-state or fine-X-only
path from assuming that the scratch buffer contains the borrowed
pixels. Cache dependency checks, tile descriptors, invalidation,
scroll-overlap decoding, hires pairs and Mode 7 rendering are retained.
Mode 2 continues to use its existing direct plane path.

The switch `SNES_BG_CACHE_BORROW_PIXELS=0` materializes the pixels again.
Diag1 reports a `borrowed=` counter on the BG line cache line. ROM Lab
can run the identical binary with `ROMLAB_DISABLE_BG_BORROW=1`;
`ROMLAB_DISABLE_EARLY_BG=1` disables the early normal probe for comparison
with the PS2 default Mode 1 policy. The additional lab counts measure
eligible normal BG pixel copies, not all renderer memory traffic.

## Validation

Private SMW replay, portable host core, rendering enabled, early probe
disabled in both arms. All compared frames match the previous baseline
trace (video, state and subsystem hashes); repeated full replay also
passes determinism verification. No game data is included.

| Replay | Frames | Old copies | New copies | Borrowed | Map reloads (both) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Boot through gameplay | 2340 | 744453 | 0 | 744453 | 164654 |
| Right-hand stage, Koopas | 450 | 148404 | 0 | 148404 | 40500 |

In the latter replay the removed intermediate copy volume is 39,178,656
bytes, or 87,064 bytes per frame. With the existing aligned EE fast-copy
routine (16 LQ/SQ pairs and one LD/SD pair per copy), this corresponds to
about 11,213 explicit copy load/store instructions per frame no longer
required by those hits. This is a source-level operation count, not a
measured total retired-instruction count or a cycle saving: compositor
reads, cache misses, dependencies and the new bookkeeping still cost
time.

Host timings are noisy. Median results across repeated runs of the same
binary (7 full runs and 5 stage runs per arm):

| Replay | Host p50 frame ms old/new | Host p95 frame ms old/new | Host-core FPS old/new |
| --- | --- | --- | --- |
| Full | 0.229 / 0.233 | 0.318 / 0.327 | 4157.77 / 4122.06 |
| Koopas | 0.267 / 0.260 | 0.336 / 0.333 | 3624.10 / 3693.45 |

There is no demonstrated full-replay host speedup; the stage median
improves modestly. Neither host timing nor avoided copies establish PS2
frame rate. The EE data-cache/scratchpad tradeoff must be measured on a
native build with matching scenes. The original physical 30–33 FPS
report remains unconfirmed.

Additional passing tests:
- ROM Lab self-test: 98,304 exact normal BG lines, including early/late,
  borrowed/materialized and cold paths, mode and scroll changes, mosaic
  and VRAM writes; 52,761 borrow hits in each early and late test arm.
- PPU hotpath tests (including resident/separate full-mask sources,
  single-way cache, Mode 7, VRAM and color math).
- Video screen blit / GIF FIFO tests.

No frameskip, guest CPU cycle changes, DSP-4 or RF-AUDS2 changes.
