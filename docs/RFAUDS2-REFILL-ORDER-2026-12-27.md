# RF-AUDS2 chronological refill and PCM diagnostic

Upstream fix: [933bf54](https://github.com/ReyFxck/RFAuds2/commit/933bf54606d0d39e0dfae5fa32b4638a64b9306d).
The original pending mask prioritized physical half 0, even when half 1
was scheduled next and both were waiting. The worker consumes PCM in FIFO
order, so after a missed refill it could assign newer audio to the half
played first. Production state machine reproducer:

- Before: real blocks 0, 1, 2, silence, **4, 3**; one missed refill.
- After: real blocks 0, 1, 2, silence, **3, 4**; one missed refill.

A million deterministic DMA/worker interleavings (1000 schedules) exercise
the exact vendored state machine, including IRQs between take and publish.
Before: 1000 schedules with reordered PCM; after: 0. In the corrected
simulation 164837 real blocks played, with 84614 intentionally stressed
missed deadlines. These are synthetic events, not real playback rates.
The fixed test passes with ASan/UBSan (leak checking disabled due to the
host execution environment); the upstream full host suite and IRX build
passed. No ABI/transport protocol change. Both embedded copies are updated
from the upstream CI artifact; the old provenance ref was stale.

The Diag1/Diag2-only `[ps2-audio-pcm]` line reports cumulative maximum
absolute adjacent stereo sample step, count of stereo frames stepping at
least 16384, and corresponding packet-edge-only statistics, each as
input/output. Input is gameplay PCM at 48 kHz before host-rate expansion;
output is after expansion and immediately before enqueue to RF-AUDS2.
The existing `[ps2-audio-rate]` line supplies sample counts. These counters
are gain-sensitive, not actual click counts. An increase after expansion
implicates that path; similar input/output statistics with audible clicks
still require independent capture of SIF/IOP/SPU2 timing and audio. Zero
underruns do not guarantee that the SPU2 DAC received continuous PCM.
Release does not scan PCM for these metrics. Counters reset on stream clear.

The PS2Tek AutoDMA description confirms the current 256-left/256-right
sample packing. DMA IRQ timing and hardware playback cursor behavior are
not certified by host tests. No physical PS2 or PCSX2 playback is available
in this execution environment. This does not establish that the remaining
reported zero-underrun clicks are fixed. DSP-4, S-DSP, emulated timing,
frame scheduler and gameplay rate policy were not changed.
