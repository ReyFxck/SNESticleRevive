# SA-1 ROM contention and S-CPU/PPU hot paths — 2026-12-21

Baseline: main at `82b65304cecfeca9a4397550f82ffafc254994b5`.
One workload: Super Mario RPG, opening sequence. Native EE Diag1
under the existing strict, headless PCSX2 lab; identical private checkpoint,
1,320 emulated frames, eleven 120-frame reporting windows. No frameskip
or emulated clock changes, no changes to RF-AUDS2, DSP-4 or Super FX.

## Changes and invariants

* A second SA-1 R5900 interpreter image compiles out the direct ROM
  contention lookup only when the finalized ROM penalty row is empty
  or the nonnegative effective SA-1 line clock is at or past its exclusive
  dirty end. Bus rows do not change during the dispatch. The ordinary
  SA-1 interpreter continues to handle potentially contended slices, and
  I-RAM, BW-RAM, generic memory accesses and base opcode costs retain
  their normal timing. This is static specialization, not a dynarec.
* Schedule eight indexed palette lookups independently on EE in the
  direct and stable bound-palette PPU paths. Aligned 16-index groups
  use aligned 64-bit loads. Keep the original scalar behavior on hosts.
* Preclassify the I-RAM access in an admitted S-CPU polling loop, then
  append its packed event at the original timestamp. Reuse that timestamp
  for SA-1 synchronization. The generic path remains available when the
  mapping is not suitable; overflow/drop accounting is shared.

## Matched native measurements

Core processing milliseconds per emulated frame (not display cadence).
Each successive build adds only the indicated change.

| Window end | Baseline | SA-1 | + PPU | + S-CPU |
|---:|---:|---:|---:|---:|
| 120 | 29.668 | 28.579 | 28.355 | 27.962 |
| 240 | 24.024 | 23.307 | 23.099 | 22.836 |
| 360 | 24.618 | 23.893 | 23.592 | 23.324 |
| 480 | 25.260 | 24.555 | 24.163 | 23.908 |
| 600 | 20.938 | 20.478 | 20.151 | 19.994 |
| 720 | 14.173 | 14.113 | 13.900 | 13.900 |
| 840 | 13.574 | 13.537 | 13.357 | 13.364 |
| 960 | 14.922 | 14.799 | 14.602 | 14.574 |
| 1080 | 18.735 | 18.311 | 18.106 | 17.954 |
| 1200 | 18.459 | 17.966 | 17.782 | 17.604 |
| 1320 | 20.652 | 20.188 | 20.189 | 19.967 |

First 600 frames: 24.902 -> 24.162 -> 23.872 -> 23.605 ms
(5.21% combined reduction). All 1,320 frames: 20.457 -> 19.580 ms
(4.28%). Worst sampled window: 29.668 -> 27.962 ms (5.75%).
The latter corresponds to core-only capacity of about 35.8 frames/s,
not observed display FPS. A 16.67 ms budget still needs another
40.4% reduction in that window. Observed display cadence remains
approximately 30 FPS in most of the heavy windows and reaches 59.94
in the lightest sampled window; the last window changes 35.26 -> 35.96.
At frame 480 GS copy cycles/line change 3488 -> 2985.

Sampled CPU/APU/SA-1 register and clock state, SA-1 IRQ/DMA/bus/idle
counters, poll counters, GS pixel counters, BG cache/depth and video
counts match in all eleven windows. No skipped frames, no dropped bus
events and no pixel diagnostic mismatch. These counters are not a
full rendered-frame hash or a PCM equality check.

## Validation

* Native SA-1 differential harness: 5,808 cartridge execution cases
  and 2,730 host recorder cases, zero failures. Includes clear and
  contended ROM rows, post-row boundaries and I-RAM-only paths.
* Host SA-1 suite: timer, address mapping, packed events, 350 additional
  preclassified append cases, deferred slices and VBR passed.
* PPU hotpath suite: 4,194,304 composed/direct and 4,194,304 paired
  samples, 4,161,536 partial, 262,144 fixed and math checks passed.
  Native boot self-test also compares 2,048 indexed lookup outputs.
* Host ROM lab self-test passed, including active polling.
* Clean production Release compiled and booted in PCSX2 (observed-only,
  75 distinct screen samples; no diagnostic timing recorded).
  The private checkpoint loader used for replay is not included in
  production or this commit.

## Remaining limitations

The additional native text is 53,968 bytes in the measured build
(4,733,995 -> 4,787,963); I-cache pressure may differ on physical EE.
No physical PS2, full playthrough, other ROM, full-frame hash or PCM
comparison has been validated in this round. Lab audio underruns still
exist (71 baseline, 67 candidate; not proof of an audio fix). No claims
of 60 FPS in heavy SA-1 scenes or of a resolved audio-click issue.
All private ROMs, BIOS, replay inputs and raw lab captures stay outside
the repository.
