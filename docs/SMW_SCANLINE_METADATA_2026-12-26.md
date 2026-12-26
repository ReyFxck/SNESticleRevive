# Reuse exact scanline metadata instead of decoding unchanged registers

Baseline `61ef1e5`. This targets repeated work in ordinary gameplay, not a
game-specific exception.

- Normal BG metadata (modes 0–6) depends only on eight config bytes and
  eight scroll words. Compare the complete 24-byte key and return immutable
  renderer-owned records on hits. No row/state assumptions: a mid-line
  register or HDMA change is visible at the next existing render boundary.
  Start each render field cold; Mode 7 keeps its original separate path.
  Consumers are const-qualified so they cannot mutate cached records.
- OAM evaluation already computes the first counted horizontal tile and
  number of counted tiles. Save those 4-bit values in one previously unused
  byte of the decoded OBJ, and reuse them at CHR fetch on each selected line.
  This preserves the special X=$100 position, 32-OBJ / 34-tile limits,
  flipping, clipping, time/range flags and register-update semantics.
- Only render metadata changes. No guest clocks, frameskip, RF-AUDS2,
  DSP-4, synchronization or pixel pipeline changes.

## Private SMW replay

Same ROM/state/input and exact trace comparison, early normal BG probe
disabled in both arms to match the PS2 Mode 1 policy. Both paths are
available with `ROMLAB_DISABLE_SCANLINE_META_CACHE=1` to disable new reuse.
No private ROM/saves/input traces are included.

| Scene | Frames | BG decode calls old → new | BG reused | OBJ ranges reused |
| --- | ---: | ---: | ---: | ---: |
| Full | 2340 | 450688 → 3316 | 447372 (99.26%) | 165642 |
| Red Koopa stage | 450 | 100800 → 900 | 99900 (99.11%) | 71415 |

The stage avoids 222 full metadata decodes and ~159 redundant horizontal
interval calculations each frame. No extrapolation to EE milliseconds.

Seven alternating portable-core runs per arm (median of per-run metrics):

| Scene | Host p50 ms old → new | Host p95 ms old → new | Host throughput old → new |
| --- | ---: | ---: | ---: |
| Full | 0.226 → 0.232 | 0.331 → 0.335 | 4158.73 → 4155.77 fps |
| Red Koopa | 0.258 → 0.252 | 0.338 → 0.324 | 3643.72 → 3819.81 fps |

Full replay host throughput is effectively flat; the focused stage
throughput improved about 4.8% in this sample. Neither is a PS2 benchmark.
Actual physical cadence remains unverified: PCSX2 and the PS2 toolchain
are not locally available in the current environment.

Validation: both arms exactly match all 2340 full-replay checkpoints and
450 stage checkpoints; ROM Lab self-test passes, including 1024 synthetic
scanlines covering all modes, config/scroll mutations, mid-frame OAM
updates, clipping, interlace and STAT77. 672 cache hits, 224 decodes, 7475
OBJ-range reuses in synthetic A/B. The OBJ standalone test and host
PPU hot-path suite pass. Verify linked release and diagnostic build in CI;
real GS/native measurements remain required.
