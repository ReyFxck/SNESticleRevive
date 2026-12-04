# Restore proven frontend/audio baseline
Base: e49d09a16725b99064997e82b03fda5e63b06a98.
Compare diag1 Top Gear 2 runs at 8160 source frames (04:09:33 vs 15:22:41).
The new ELF is confirmed by its distinct hash and ps2-log-drain entries.
Scene timing is not identical; these are gameplay measurements, not a
deterministic benchmark.

| Metric | 6191708 | e49d09a |
|---|---:|---:|
| Slow core frames | 74 | 30 |
| Mean core Count ticks | 3990519 | 3972471 |
| Mean ticks after 1800 frames | 4198543 | 4150672 |
| Late presentation intervals | 94 | 117 |
| Audio underruns | 479 | 583 |
| Silent output frames | 78599 | 96039 |
| Race BG dependency validation (steady window mean) | 85242 | 67431 |
| Race HDMA exclusive mean | 651433 | 650175 |
| Queue-only PPU syncs (race window mean) | 10689 | 6626 |

Keep PPU/HDMA, raw raster, all display geometry and read-only queue telemetry.
Restore transport behavior of 6191708: 3584-frame prebuffer, frame-end
occupancy service, normal prefix retry, and no new post-mix service point.
Preserve capacity clamp and IOP queue stats. Restore synchronous SIO logging
to remove a diagnostic timing variable, but retain stack-local formatting.
The diag2 capture interval/cooldown changes remain; diag1 remains 120 frames.
The unused diagnostic queue helper/test is not invoked by runtime anymore.

This is a targeted rollback, not a proof that any one change caused the
regression. No PCM, DSP, resampler, IOP binary, or PPU hotpath change.
Host prefix-admission, concurrent adapter, color math, HDMA and BG/VRAM
dependency tests passed. PS2 target build and runtime require CI/device.

Test the diag1 artifact once, same route and frameskip off. If audio/pacing
improve, stop changing transport and establish a repeatable benchmark.
