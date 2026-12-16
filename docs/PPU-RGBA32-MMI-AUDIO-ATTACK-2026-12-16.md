# RGBA32 MMI math and sustained-lag audio attack

Parent: 2a8969b (normal BG dependency memo). PCSX2 Diag1, strict
VBlank configuration, no frameskip or cycle hacks. Profile windows of
120 rendered frames:

| Route (frame reports) | Core cycles/frame | CPU excluding SyncPPU | PPU | GSU | APU/mixer |
| --- | ---: | ---: | ---: | ---: | ---: |
| Tales name (720-840) | 5134143 | 39.8% | 43.0% | 0 | 3.0/4.0% |
| Tales gameplay (2400-3600) | 4688994 | 39.4% | 39.6% | 0 | 4.9/9.1% |
| EarthBound intro (1080-1440) | 6096962 | 19.5% | 60.7% | 0 | 2.0/11.5% |
| Star Fox intro (240-840) | 6395203 | 21.1% | 19.3% | 41.9% | 2.2/7.3% |

PPU rendering is already included in some CPU and HDMA measurements.
The split excludes nested SyncPPU from CPU, but CPU still includes
e.g. MDMA and interrupt service; these counters are not a strict
100% exclusive partition. Work minus core is 0.16-0.18 ms/frame
during these windows (including logging). VBlank waiting is not
active frontend work.

The default GS raw carrier is PSMCT32. The MMI path previously
required PSMCT16, so full-brightness math in the default build still
used scalar packed RGB arithmetic. New RGBA32 MMI uses native
unsigned saturated byte add/subtract, flooring half operands
independently and canonicalizing alpha. Eight-pixel uniform masks
use two four-pixel writes; transparent sub index zero retains fixed
color. The RGB5551 path and all mixed-mask/dim fallback paths remain.
Both formats must pass the EE startup self-test or native math is
disabled. Portable validation covers 4,096 four-lane test pixels,
65,536 indexed math pixels, and 4,194,304 direct/composed pixels.

Star Fox's prior 1080-frame native route reported 16 versus 28-30
underruns on the previous two builds, despite unchanged PCM transport.
The existing playback-rate estimator needs six intervals to forget a
fast scene. Two consecutive same-region one-frame/two-or-more-blank
observations now take a faster filtered attack toward the existing
half-speed floor. Isolated late frames, normal NTSC/PAL pacing,
cross-region cadence, original 32 kHz guest DSP samples, and the
normal-speed PCM identity path are unchanged. No new buffer latency
or RF-AUDS2 protocol change. Host audio-clock tests cover onset,
recovery, wrap/reset, PAL and same-region stable 60/30 cadence.
The measured native underrun effect must be tested separately.

Native A/B correction: repeated attacks during mixed 1/2-blank cadence
could pin the step to half speed, fill the EE FIFO, and cause blocking
backpressure (observed in Star Fox). The faster attack is now bounded
to at most three observations per transition from nominal cadence,
then the ordinary rolling estimate takes over. Mixed 1/2/2 pacing
has an explicit regression guard: it converges to 36 FPS worth of
samples rather than continuing to expand for 30 FPS. Full-speed
recovery rearms the next onset burst.
