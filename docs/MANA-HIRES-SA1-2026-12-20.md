# Mana hires and SA-1 accuracy — 2026-12-20

Baseline: `a22948152024fa1791fd231b3db8e8c133030b04`.
The experiment used PCSX2 2.8.2 in an isolated, virtual X display, with
its strict default guest timing and unchanged CPU clock and audio transport.
Private ROMs, BIOS, state files, replay captures and screenshots are not
included. No frames were skipped. No DSP-4 or RF-AUDS2 code was changed.

## Mode 5/6

The GS backend now retains the final DMA carrier in the admitted hires
line cache (same 1024-byte row and existing exact key). The compatibility
carrier directly averages the two dots, using a 256-entry prepacked RGB
palette with independent byte lanes updated with each CGRAM/intensity
change. This avoids the intermediate row and redundant conversion.
The general hires path also directly converts instead of copying then
converting in place.

Native EE diagnostic observations in the Secret of Mana letter-selection
screen, median of eight common 120-frame windows (ending frames 600–1440):

| Metric | Baseline Diag1 | Final 256-dot path | Experimental 512-dot path |
|---|---:|---:|---:|
| Core time, ms | 19.690 | 14.772 | 14.604 |
| GS copy cycles/line | 9975 | 3574 | 3315 |
| CPU time, ms | 6.226 | 6.226 | 6.226 |
| Guest displayed FPS | 38.38 | 39.96 | 39.96 |

These are same-scene, wall-timed input A/B measurements, **not** matched
CPU/SPC state hashes. Core capacity is not presented FPS. Cache rebuilds
still exceed the frame budget; the new path reduces the mean and the
number of slow frames without changing the SNES execution speed or
skipping frames. The native hires render took place before the independent
SA-1 fix. Hires diagnostics did not sample raster pixel pairs (zero samples);
exact carrier equivalence is instead covered by host tests.

The new CI artifact `diag1-hires` builds with
`SNES_CARRIER_NATIVE_HIRES=1`. This keeps both horizontal dots; the
compatibility carrier in existing Release and Diag1 remains the default.
The 512-dot path is **experimental**, because earlier physical-console
reports implicated this carrier in missing horizontal lines (see
[carrier regression notes](PS2_110_CARRIER_REGRESSION.md)). PCSX2
screenshots showed the menu at 512 dots, but cannot validate the
historical real-console issue.

An additional native comparison of the Trials of Mana name/menu
screen (seven common 120-frame windows, frames 1320–2040):

| Metric | Baseline Diag1 | Final 256-dot path | Experimental 512-dot path |
|---|---:|---:|---:|
| Core time, ms | 14.095 | 9.042 | 8.983 |
| GS copy cycles/line | 7659 | 998 | 998 |
| Guest displayed FPS | 59.94 | 59.94 | 59.94 |

Same scene, wall-timed inputs; no sampled state hash match. The
35.8% lower core time provides headroom, not above-60 displayed FPS.
The audio underrun count was 4/5 from cold start, so this is not an
audio improvement claim.

## Mode 7 mosaic

Latch the vertical block size until its remaining lines finish when a
mid-field $2106 write changes the size. Horizontal mosaic still changes
immediately. Reset the block on disable, frame start, and frame-boundary
save restore. Hardware-oriented tests cover 10,752 fixed samples and
2,176 mid-field size changes, plus disable/restart, under both HDMA paths.
The reported Secret of Mana trembling scene was not conclusively
identified visually. The frame-end register trace alone showed only
two black Mode 7 frames, but the *scanline* counters reveal another
18 diagnostic windows with a total of 66,956 Mode 7 lines in the
name-to-gameplay replay. During the visible effect the game switches
Mode 7 to Mode 1 mid-frame with horizontal IRQs, and reports no
mosaic lines. Both baseline and candidate have the same counters
and identical portable trace hashes. Thus the mosaic fix is not
proof of a fix for this report; investigate raster IRQ/PPU timing
and presentation of mixed-mode frames next.

## SA-1

The variable-length reader now uses the cartridge ROM bus and live MMC
mapping, including lower system-half aliases, the $40–$7F bank-zero
alias, and even initial word addressing. It does not read I-RAM, BW-RAM,
bitmap RAM or invoke their traps. The existing manual/automatic
increment semantics are unchanged; those need separate hardware evidence.

Sources: Nintendo SA-1 programming manual, variable-length bit processing
section; SnesLab SA-1 variable-length data reader hardware notes.
Host regression: 4,096 bus mapping cases; existing arithmetic, timer,
bus and scheduler fixtures pass. The Super Mario RPG native heavy
window (960–1560) remains effectively unchanged: 22.156 -> 22.163 ms
core, 29.97 guest displayed FPS, 40,320 raster samples without mismatch
in both builds. This is an accuracy change, not an SA-1 speedup or
claim of full SA-1 implementation.

## Regression validation

- Native EE cross compile and PCSX2 2.8.2 boot.
- Portable ROM lab self-test passed.
- Exact per-frame comparisons of 1,800 frames each from reset for
  Secret of Mana, Trials of Mana, Super Mario RPG and Yoshi's Island;
  plus 9,000 frames from a private post-name Secret of Mana state,
  and 3,600 frames of scripted Trials of Mana menu navigation including
  2,904 Mode 5 frames, all without divergence.
- Both GS carriers: 65,536 pairs per direct output path; complete
  screen-blit, palette, math, geometry and boundary tests.
- PPU hardware tests and SA-1 regression tests passed.

The portable trace comparison validates behavior, not PS2 speed.
Physical PS2 testing, the precise Secret of Mana jitter scene,
Trials's long-intro transition timing and additional SA-1 compatibility
work are still needed.
