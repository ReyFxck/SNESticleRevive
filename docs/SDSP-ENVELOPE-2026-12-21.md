# S-DSP envelope precision and replay (2026-12-21)

Baseline main: `8c4931936e6b699ead99674aac04a038df679118`.

Replace rounded duration estimates with native 32 kHz envelope periods and
11-bit level arithmetic. Maximum attack advances by 0x400, ordinary attack
by 0x20, and exponential decay reaches zero. Sustain selects the proper
level band; ENVX cannot overflow 127. GAIN increments, release and
non-native tick scaling share the same period table. Save-state layout
and constant-envelope runs remain unchanged.

## Independent check

An original synthetic looping BRR fixture and SPC700 register-write program
are compared against system libgme (snes_spc). No commercial game data is
needed: run `python3 tools/pputest/test_sdsp_reference.py`. The metric is
the number of samples after audible onset until the signal first exceeds
90% of its subsequent peak, at 32 kHz:

| Attack setting | Old | New | libgme |
| ---: | ---: | ---: | ---: |
| 15 | 58 | 2 | 1 |
| 14 | 170 | 170 | 168 |
| 13 | 284 | 284 | 280 |

This is not a complete PCM comparison: output gain, key-on latency and
counter phase differ. The private Trials checkpoint has five voices using
ADSR1 0xff, so maximum attack is relevant to the reported problem.
Hardware reference: Snes9x's snes_spc implementation,
https://github.com/snes9xgit/snes9x/blob/master/apu/bapu/dsp/SPC_DSP.cpp
(independent behavior reference, not a source-code import).

## Strict headless PCSX2 replay

Only Trials of Mana; same private checkpoint and scripted controller
sequence, both variants built using the private checkpoint loader.
150 ms host capture buffer, SDL disk capture. Diag1, 12 windows of 120
rendered frames. EE cycle-counter timing is not a physical-PS2 benchmark.
Inputs are wall-time based: exact frame-by-frame equality is not implied.

| Metric | Old | New |
| --- | ---: | ---: |
| Mean core work (ms/frame) | 16.911 | 16.910 |
| Estimated mixer work (ms/frame, rounded profile shares) | 1.411 | 1.411 |
| Core capacity range (FPS) | 58.1–60.0 | 58.1–60.0 |
| Mean displayed cadence (FPS) | 32.87 | 32.73 |
| Rendered / skipped | 1440 / 0 | 1440 / 0 |
| Reported underruns | 0 | 0 |
| Diag1 interior stereo silence runs >= 1 ms | 0 | 0 |
| Release interior stereo silence runs >= 1 ms | 0 | 1 (36.9 ms) |

Silence means both channels <= 1e-6, excluding the leading and trailing
silent segments, in the 48 kHz float32 SDL capture. Such gaps have varied
between previous runs and might be in the capture path, not the S-DSP.
The Release result does not establish a regression or a fix for clicks;
the source still requires isolation at the guest PCM boundary. Both
variants showed screen progress; Release does not expose internal timing.
No diagnostic loader, checkpoint, save, ROM, BIOS or PCM data is committed.

## Regression coverage and limitations

- `bash tools/pputest/test_mixer_feedback.sh`: passed the cache, uncached
  and modelled MMI mixer checks, envelope tests and stereo resampler tests.
  Existing 32 and 24 kHz fixed-gain regression hashes unchanged; six
  44.1/48 kHz hashes updated for new release tick scaling.
- New tests check maximum attack, top sustain, exponential zero, rate
  periods, and release at 48 kHz. Independent libgme test passed.
- The legacy one-countdown-per-voice approximation remains, rather than a
  shared counter phase. KON latency, true 11-bit volume multiplication,
  noise, exact DSP-write timing and shared ARAM echo are not addressed.
  Below 32 kHz this mixer still updates at most once per output sample.
- No RF-AUDS2, cartridge DSP-4, frame skip, SA-1, GSU or PPU changes.
