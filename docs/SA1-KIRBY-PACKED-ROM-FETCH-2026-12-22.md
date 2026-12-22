# SA-1: coalesce complete S-CPU ROM fetch events — 2026-12-22

Base main: `1ef04445addb4ea6b8926d7f745f36ad8372ba26`.

The active S-CPU ROM/I-RAM polling executor now records consecutive
instruction fetch bytes as a single two- or three-byte ROM bus event.
There is no SA-1 synchronization between these fetches. All actual I-RAM
data reads retain their original independent synchronization timestamps.
The old event granularity is retained near the actual scanline end or
queue capacity, where a partially finalized instruction must be visible.
The bus finalizer marks grouped ROM occupation in three- or four-tick
chunks for fast or slow ROM respectively, including the odd-clock tail.

## Measured native EE benchmark

Strict headless PCSX2, Diag1, Kirby Super Star opening, neutral input.
EE Count-derived milliseconds, equal 120-source-frame windows:

| Source frame | Base | Grouped fetch |
|---:|---:|---:|
| 120 | 38.432 | 37.553 |
| 240 | 52.327 | 50.047 |
| 360 | 58.566 | 56.713 |
| 480 | 55.742 | 53.907 |
| 600 | 59.979 | 58.579 |
| Mean of first 480 | 51.267 | 49.555 |
| Mean of all 600 | 53.009 | 51.360 |

First 480 frames: 1.712 ms/frame less core work (3.34%). Mean observed
guest cadence 16.592 -> 16.964 FPS; core-only capacity 19.506 -> 20.180
FPS. The sampled bus-finalization cycle sum fell 21.09% in the four
matched windows; sampled step and IRQ work were nearly unchanged.
Rounded nested SA-1 time estimate 28.94 -> 27.35 ms/frame. The original
series baseline was 63.400 ms/frame and 13.559 observed FPS, so the
cumulative core-time reduction is 21.84%. These are native EE metrics
in PCSX2, not portable-host FPS or physical-console measurements.

All five 120-frame checkpoints match sampled core state, SA-1 registers,
scheduled/executed ticks, slice counts, poll retirement, exact bus
conflicts, direct S-CPU polling reads and GS pixel audit. No dropped
bus events or frameskip. The small bounded-cache executor experiment
was discarded (less than 0.1 ms improvement).

## Validation

* Host SA-1 timer differential: 80,000 cases; grouped ROM fetch
  differential: 72 cases; packed bus reference: 85,000 events and
  16,777,216 addresses; deferred bus: 4,900 slices per path, PASS.
* Native word-wait differential: 5,480 cases, zero failures.
* Native ROM differential: 5,808 cases, zero failures. The additional
  native host-recorder fixture did not finish within the observation limit.
* Portable ROM Lab self-test and 480-frame reference replay PASS;
  this verifies state only, not physical/native performance.
* Release compiled and booted, with 88 distinct virtual screen samples.
  This does not establish 60 FPS or full gameplay
  compatibility; other games, later gameplay, audio and physical PS2
  behavior have not been verified in this batch.

No DSP-4, RF-AUDS2, GSU, PPU, S-DSP, emulated frequency, overclock,
or frame-skipping changes. Private ROMs, BIOS and logs remain outside Git.
