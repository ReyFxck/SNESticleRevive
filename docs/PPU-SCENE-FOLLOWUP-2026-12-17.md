# Scene follow-up, preserve the faster path

The first 7c420b5 native A/B against 1d4a846 showed why the test is
necessary. EarthBound frame 960 (dim color math) improved from 22.80 to
18.68 ms/core frame, while full brightness at 1200–1440 regressed,
with GS copy rising from 7312 to about 10215 ticks/line. The real pair
cache hit rate was about 94%, but hashing/tagging every pixel costs
more than the native full-brightness MMI kernel. Star Fox 240–840
was practically unchanged (21.692 to 21.735 ms median). Tales was
confirmed visually after the name and dialogue: blue star/sphere,
Mode 7, with 2640–3360 at 30 Hz presentation. Dense fixed-color
palette promotion regressed GS copy by approximately 500 ticks/line.
Neither result is a validated performance improvement for those games.

- Remove speculative dense fixed-effect promotion. Full-brightness
  uniform non-flat fixed-color groups can instead use the existing
  self-tested native MMI arithmetic with a broadcast fixed operand.
  Other groups keep the original indexed cache and scalar fallback.
- Keep the per-pixel pair cache for dim math only. Full brightness
  optionally caches a complete group of eight main/sub pixels, keyed
  by the complete two 64-bit input groups, half flag and palette/effect
  epoch. The MMI path computes cache misses; a 64-entry cache has
  4 KiB of working data. Back off for 128 lines if over 75% miss during
  eight lines. Both caches share the same invalidation guarantees.
  Diag1 reports repeated-cell hits separately.
- A wide Mode 7 affine step (>= 8 pixels on either axis, signed matrix
  range) cannot hit the same wrapped 8x8 tile on adjacent dots. Fetch
  four pixels directly without per-dot tile-ID comparisons. All narrow,
  unusual range, and mixed out-of-bounds paths are kept.

Host test: full PPU hot-path regression and 4,194,304 adaptive pair/cell
pixels, partial masks and native carrier comparisons; Mode 7 scalar
reference covers signed extreme steps, flips, wrapping and clamp/black.
No new audio, RF-AUDS2, DSP-4, frameskip or guest clock changes.
Native scene measurement is required before declaring a gain.
