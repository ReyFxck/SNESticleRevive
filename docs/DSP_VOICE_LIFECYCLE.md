# S-DSP voice lifecycle correctness

This incremental patch follows PS2-Video-DSP-Correctness. It changes the
shared mixer, not the PS2 GS, the RFAuds2 transport, CPU/HDMA, or the save
state layout.

References:
- https://snes.nesdev.org/wiki/S-DSP_registers
- https://snes.nesdev.org/wiki/DSP_envelopes
- https://snes.nesdev.org/wiki/BRR_samples

## Changes
- Fixed GAIN immediately refreshes the envelope at each mixer block; GAIN=0
  is silence, not paused BRR decoding. Release takes priority over GAIN.
- GAIN rates 0 and sustain rate 0 hold the envelope indefinitely.
- KON resets envelope level, interpolation phase and BRR filter history,
  including a retrigger of the same address and a sample located at zero.
- Envelope release alone does not latch ENDX. BRR end headers do.
- Reset invalidates the cached sample-rate lookup tables.

## Regression evidence
The new semantic tests run against the actual mixer and DSP and synthetic
BRR data. The preceding mixer fails every new test group: direct GAIN
change/continuity, stopped GAIN and sustain, retrigger, and KOFF release.
The corrected mixer passes them all, plus both older echo/mute tests.

The six old PCM/feedback reference hashes intentionally change as a result
of these semantics. New reference hashes guard against future unintended
changes, but are not a hardware PCM oracle. The 24 kHz output configuration
is now explicitly covered by two further hashes.

| Rate | Previous basic | New basic | Previous extended | New extended |
|---|---|---|---|---|
| 32000 | 62FA954A37C83057 | A3FC2067163528C1 | EF0951F459842211 | 31AAB3F8E2149647 |
| 44100 | 0D19ED458CD96149 | 4E9EF6495094EC5A | A1F6512DEEDC7F0A | F9E9AA0B05E476AF |
| 48000 | CD9D6A629D9DBC95 | 030E2EA7475FFF79 | CEB20D72D82A1D00 | D6AEDCBA2B6A15FF |
| 24000 | not covered | B6992EB49FF2FBDC | not covered | 557114783CE77A99 |

Host validation: test_mixer_feedback.sh, test_hardware_accuracy.sh,
test_spc_brr_hotpath.sh and test_hotpath.sh pass. PS2 cross-build and
real hardware audio validation remain to be done.

## Deliberate limits
Register writes remain block-granular. Exact five-sample KON delay,
shared DSP rate counter/pipeline, noise generator, physical ARAM echo,
and serialized echo/noise state are not corrected here. No claim that
audio popping has been eliminated.
