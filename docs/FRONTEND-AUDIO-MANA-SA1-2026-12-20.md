# Frontend, playback pitch and the Mana/SA-1 follow-up — 2026-12-20

Base: `42d8edbf02853217c728a317ff7491987286ad1b`. Native measurements
use the same isolated PCSX2 2.8.2 laboratory and strict EE/IOP clock,
without frameskip or clock changes. The ROMs, BIOS, captures, state
and memory-card data remain private. No DSP-4 or RF-AUDS2 library
implementation changed.

## Playback audio

The old output-rate interpolator lowered musical pitch as the host slowed
down. The async RF-AUDS2 adapter now expands the host PCM in the time domain:
a short repeated segment at original sample spacing, with a shared stereo
64-sample crossfade and bounded splice search. Exact unity uses the unchanged
samples. The original SNES DSP clock and queue transport remain unchanged.
This is a lightweight pitch-preserving approximation, not a full WSOLA
implementation; music may still exhibit modulation/repetition at large
slowdowns. Synthetic 48 kHz tone, 440 Hz input:

| Q15 playback step | Old linear output | New overlap output |
|---:|---:|---:|
| 16384 (half speed) | 220.0 Hz | 430.2 Hz |
| 30000 | 402.8 Hz | 457.8 Hz |
| 32000 | not sampled | 429.7 Hz |

Host tests cover 4,096 variable packet lengths/rates with guard checks,
signed DC extremes, stereo polarity, exact unity and fractional duration,
plus adapter transport and queue tests. The actual audible crackling
reported even without underrun is **not diagnosed** by the tone test;
the PCSX2 lab uses a null audio backend. The queue metrics quantify
starvation only, not signal quality. In the long Secret intro test,
the new method had no additional underruns during the Mode 7 segment
after initial starvation. Trials had 3 vs 5 initial/cumulative underruns
and the same 1,024 silent frames at f=2040; the short Secret menu had
2 vs 3 underruns but 646 vs 351 silent frames. These wall-timed
observations do not establish an improvement in real audio continuity.

## Frontend

- Collect all FPS/profiler text before drawing in a single panel; choose
  the four corners under Settings → FPS Position and persist as video.cfg
  v26. Existing v25 and older prefixes remain readable.
- HUD colors bypass the menu's gold tint, and alpha matches the ASCII
  atlas modulation. In a native red/bottom-right Profiler screenshot,
  10,530 pixels were exactly RGB(255,0,0). The complete panel was shown
  in one corner. Native persistence across reset and physical interlaced
  behavior have not yet been verified.
- Next after the debug log in the L1/R1 menu ring is Credits, using the
  existing project's logo stored in a shared IIF1 texture atlas. Added
  16 KiB of texture data, no decoder or extra runtime upload. Square
  returns to the log; up/down scroll credits. Credits and return
  navigation were visually checked in PCSX2.

## Native observations

Core milliseconds are EE guest workload times; displayed FPS is guest
display cadence, **not** reciprocal core capacity nor host renderer FPS.
The common 120-frame windows were wall-timed input A/B, not generally
matched state hashes. Small differences should not be interpreted as
reliable speedups; no frames skipped. The Mode 7 comparison uses the
audio/UI build as reference, to isolate the subsequent axis-specialized
fetch and SA-1 change.

| Scene (common frame windows) | Before ms | After ms | Before displayed FPS | After displayed FPS |
|---|---:|---:|---:|---:|
| Secret name menu, 600–1440 | 14.772 | 14.681 | 39.96 | 39.96 |
| Secret mixed Mode7/1 intro, 4080–4680 | 16.917 | 16.876 | 33.73 | 33.97 |
| Trials intro/menu, 1320–2040 | 9.042 | 9.044 | 59.94 | 59.94 |
| Super Mario RPG, 960–1560 | 22.163 | 22.007 | 29.97 | 29.97 |

The Secret name menu retains the 256-dot compatibility carrier by default;
it averages pairs of the SNES's 512-dot Mode 5 pixels. The separate
Diag1-hires build retains both dots, but is still experimental for
physical console display. The normal Release stays unchanged in this
respect.

The reported Secret scene was reached after naming the character.
It changes Mode7/1 using raster IRQ; f=4200 measured CPU 27%, PPU 43%,
of which Mode7 was 16% of total core time, mix 12%, HDMA 7%.
For that window core averaged 17.25 ms and 118/120 flips repeated
the sampled interlace field (no repeated draw buffer or missing
raster lines). This points to a missed frame deadline/cadence problem
in the strict lab, not proof that the user's visual tremor has that
same single cause. The horizontal affine fetch now hoists constant
map/CHR row addressing when dy=0, with exact pixel tests; the
native effect was small and has not resolved flickering/jitter.
38k raster samples (37,408 exactly) matched the reference in the
candidate and previous build. No default field mode changes.

SA-1: avoid entering the full active scheduler for a proven sleeping
I-RAM poll slice, preserving DMA, STP, timer update, wake and execution
accounting. SA-1 host scheduler tests passed; both native runs had
40,320 raster samples with zero mismatches, but the heavy workload
still has ~22 ms core time. Neither stable 60 FPS nor SA-1 completeness
is claimed. Even eliminating its ~12% inclusive SA-1 cost would be
insufficient alone; the S-CPU and PPU are substantial remaining costs.

Trials had one exactly matched sampled state (f=1920) and matching
display cadence. The frontend audio change introduces no material
difference in this observed performance window; intermittent audible
clicks or brief scene transitions still need real PCM/audio evidence.
