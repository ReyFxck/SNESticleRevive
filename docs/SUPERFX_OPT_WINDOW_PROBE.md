# Mode 2 OPT cache probe and GS window color math

Follow up to SUPERFX_CHR_OPT_HOTPATH.md. Preserve @yan00png's Super FX
timing/reference contribution and all earlier CPU/GSU changes.

The 2026-12-04 21:12 diagnostic showed an average capacity of 35.02 FPS
over frames 360–1560, and one 29.1 FPS interval with windows active on all
visible lines (frame 3600, blending 14% and PPU 28%, inclusive timers).

## Production change: GS carrier color math

- Groups with no enabled sub operand or half rule process mixed main
  visibility directly, without the generic two-operand math loop.
- Subtraction from a wholly clipped black mainscreen saturates to black.
- Uniform fixed-sub-only groups evaluate the effect once and broadcast.
- Both carrier formats, masks, alpha, brightness and half semantics are
  byte-for-byte identical to the existing scalar model. No presentation,
  DMA, resolution, audio, CPU or HDMA timing changes.

Seven interleaved host microbenchmark medians (120,000 lines per test):
| Scenario | Before | After | Reduction |
| --- | ---: | ---: | ---: |
| Mixed window/fixed-color | 0.016801 s | 0.012473 s | 25.8% |
| Clipped subtraction | 0.021670 s | 0.007177 s | 66.9% |
| Mixed random masks | 0.064662 s | 0.063326 s | 2.1% |
| Uniform math | 0.019003 s | 0.017188 s | 9.6% |

These are host component timings, not FPS or measured EE gains.
Reproduce with `bash tools/videotest/bench_window_probe.sh OLD_HEADER_DIR`.

## Diagnostic-only experiment: decoded OPT line cache

The decoded line is keyed by exact BG/BG3 scroll, map layout and CHR base,
and stored separately for each physical scanline and BG. For Mode 2 8x8
4bpp without mosaic, it can skip both map and CHR fetch on a valid hit.
Validation uses the existing VRAM epoch, page stamps for map and offset
table, precise 32-word CHR chunk dependencies if a relevant page changed,
and clears on epoch wrap. It observes matching coordinates twice before
storing and backs off three probes following repeated invalidations. Other
modes, large tiles, mosaic and unsupported layouts retain existing paths.
No extra scratchpad allocation or savestate format change.

Host raster test: 12,288 warm/cold/disabled comparisons with changing
VRAM, offset source tile size, scrolling, and mosaic; exact output.
The adaptive version yielded 6,864 hits in the fixture (warm/cold/disabled
passes combined). Seven host medians: 9.669 ms enabled vs 7.739 ms disabled.
The experiment is therefore **off in the normal ELF** and on in diag1/diag2
and RomLab pending real target results. Existing BG cache hit/miss/bypass
and validate/restore/store counters report its work. No extra ELF variant.
If the EE trace shows no net benefit, disable the probe rather than
promoting it to production.

## GSU and correctness

A proposed specialized 2/4bpp full-row write passed the GSU differential
suite but was rejected after host mixed benchmarks regressed. The GSU
source in the previous ZIP remains unchanged; preserving performance is
more important than adding speculative changes.

PPU fixtures: 8,192 randomized dependency/backoff cases per configuration,
32,768 Mode 2/4 map tests per configuration, existing CHR/mosaic/HDMA/DMA
and VRAM stamp tests. GS color fixture: 24,576 targeted window lines plus
existing random mask, packed math, brightness and both-carrier tests.
Normal and diagnostic RomLab self-tests check full raster output, save-state
replay and CPU polling equivalence. PS2 cross compiler unavailable here.

## Target test

Use diag1 with identical ROM/settings and frameskip disabled. Compare the
same frames 360–1560 and the window-heavy scene near frame 3600 if reached.
Report the existing BG-line-cache and BG-line-cost counters, GS copy cost,
GSU/CPU/PPU breakdown and capacity. Normal ELF is the safe reference
without the OPT probe. Credits to @yan00png retained.
