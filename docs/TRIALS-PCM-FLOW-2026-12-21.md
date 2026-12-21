# Trials of Mana gameplay PCM flow, 2026-12-21

Baseline: `7514485278afd7e5840a626caab124af3d3074b1`.

The user's report points to in-game cuts even though music playback in the
frontend is normal. Both use RF-AUDS2, but the game's asynchronous PCM
adapter adds queue management, speed-dependent expansion and re-priming.

## Reproduced mechanism

In an isolated PCSX2 replay of a private gameplay checkpoint, the
baseline reported a single missing stereo frame (20.8 microseconds at
48 kHz), no missed SPU2 refills, and one adapter-triggered rebuffer.
SDL disk capture of the emulated SPU2 output contained an 85.52 ms silent
interval at 28.829 seconds. The counter does not represent the duration
of the subsequent intentional pause. A separate source-PCM instrumented
replay found no run longer than one zero stereo frame before or after
expansion; that replay did not exhibit the long cut.

Changes:
- Bound asynchronous PCM submissions by the cached IOP queue's free
  capacity; refresh occupancy using the small statistics RPC when full.
  Retain any unaccepted prefix/suffix semantics, including races.
- Accumulate at least 512 missing frames within a short low-occupancy
  refill window before re-priming. An isolated lost sample cannot cause
  the 3584-frame rebuffer pause. Real sustained starvation retains
  recovery; blocking playback and startup keep their original behavior.
- Suppress excessive *synthetic* PCM expansion when the EE queue exceeds
  2048 frames. The bounded proportional correction never drops below
  unity expansion or changes the unity PCM path. This avoids queue
  accumulation observed in the first occupancy-aware candidate.
- Add optional diagnostic SPU2 refill/start/pause counters and parser
  coverage. RF-AUDS2 itself, DSP-4 and video frame scheduling are unchanged.

## Native lab results

Same private checkpoint, virtual display, SDL disk output and scripted
wall-clock controller input schedule, 45 seconds per observation. These
are PS2 guest measurements under PCSX2, not physical console results.
Input is wall-time scheduled, not frame-exact once cadence differs;
the measurements are not a deterministic CPU/PPU speed benchmark.

| Metric through guest frame 1320 (11 diagnostic windows) | Baseline | Final |
| --- | ---: | ---: |
| EE PCM frames requested by submit RPC | 6,608,568 | 1,955,776 |
| PCM frames accepted | 2,051,071 | 1,954,816 |
| Zero/partial admissions | 4,976 / 1,726 | 0 / 0 |
| Stats RPC launches | 5 | 566 |
| Starvation count / silent frames | 1 / 1 | 0 / 0 |
| Missed SPU2 refills | 0 | 0 |
| Rebuffer pauses | 1 | 0 |
| EE backpressure waits | 0 | 0 |
| Largest sampled EE queue, full observation (frames) | 2,388 | 2,344 |
| Mean guest core time (ms) | 17.364 | 16.923 |
| Mean guest display FPS, capture run | 30.85 | 32.57 |
| Interior silence >=10 ms, full SPU2 capture | 1 (85.52 ms) | 0 |

The final capture progressed through frame 1440, with no missing frames,
missed refills, rejected requests or backpressure. Startup and shutdown
silence were excluded, as were runs shorter than 10 ms; the silence
criterion was both channels below 1e-6 absolute amplitude in 48 kHz
stereo float32 PCM. Shorter audible artifacts or discontinuities are
not ruled out. These timing observations under a diagnostic SDL capture
do not establish game speed or audio quality on a physical PS2.

Host regressions cover exact in-order transport through wraps and
partial/zero admission races, no repeated submits while full, one-sample
loss not triggering rebuffer, expiry of stale loss, severe-loss recovery,
and bounded reserve feedback including sustained half-speed and unity.
The lab parser unit tests also pass.

Private ROM/BIOS/checkpoint, capture and screenshots were not committed.
Only this game's gameplay was used for native validation in this batch.

A separate local Release build (diagnostics disabled, private checkpoint
loader only for lab use) booted from the same checkpoint and ran the
35-second controller replay. Its 43.34-second SPU2 capture included
startup/shutdown silence but no interior silence >=10 ms. Screen samples
changed during playback. Release does not emit per-frame performance
telemetry, so no Release FPS is inferred from this observation.
