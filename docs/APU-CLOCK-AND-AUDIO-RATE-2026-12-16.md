# CPU/APU port timing and PS2 audio pacing (2026-12-16)

## Tales of Phantasia
A comparison against an independent SNES implementation showed a divergence during the game's SPC upload: the CPU supplied byte 0x59 for SPC address 0x460e, but the SPC read the next byte before consuming the previous one. The frame-relative synchronization clocks could also lose their phase at frame boundaries.

The CPU and SPC now synchronize using their continuous cycle counters. CPU-to-SPC port writes are queued at their emulated timestamps, are delivered in order when the SPC reaches the timestamp, and survive frame boundaries and save/restore. This does not change guest instruction timings, DSP-4, or frame presentation policy. Old SNES save states are accepted; new states include the pending port queue and are not backward-compatible with older binaries.

## PS2 output
RF-AUDS2 now estimates the source-frame cadence from VBlank readings and smoothly expands stereo PCM at the audio output only, down to half normal playback rate. Normal-speed PCM is bit-exact. At reduced game speed, pitch can fall; this is not pitch-preserving time stretch. The SNES mixer, guest clocks and menu audio are untouched. Rate, source and expanded frame counts are visible in diagnostic logs.

## Validation
- Portable diagnostic core: Tales 18,000 uninterrupted frames, including attract-loop repetitions; name-entry screen reached in a separate input replay.
- Star Fox and EarthBound: 6,000 frames each without a detected guest stall.
- RF-AUDS2 adapter and rate tests (unity/half speed, stereo, transitions, reset), SPC port queue and wraparound tests, old/new state payload tests, hardware accuracy tests passed.
- Portable validation does not measure audio on a physical PS2 or guarantee game-wide compatibility. PS2 builds and actual underrun counts need separate measurement.
