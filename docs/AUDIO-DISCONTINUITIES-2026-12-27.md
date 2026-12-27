# Audio discontinuity audit — 2026-12-27

Base: `8aa7f24b15d32598e168f8d9b57bcafc7efb8b9c` (fixed Preview 1 binaries remain unchanged).
No RF-AUDS2 library/IRX, cartridge DSP-4, PPU, frameskip or guest CPU clock changes.

## Confirmed independent defects and corrections

1. The full mixer discarded a decoded non-looping BRR tail at an arbitrary
   caller/chunk boundary. Preserve the decoded final block until playback
   reaches the next BRR boundary, including across mixer calls; zero any
   remaining envelope/output after termination. The silent mixer's traversal
   observes the same tail. A spare channel byte encodes the tail without
   changing the serialized state size; older builds may not understand new
   tail state.
2. Register writes waited for the next 68-sample block. Split a block at the
   next timestamped write, preserving the queue's strict greater-than cycle
   comparison. Correct non-native-rate cycle conversion; clamp negative
   frame-relative SPC timestamps to the start of the frame.
3. SPC DSPDATA reads consumed the timestamped queue and advanced the *mixer*
   before rendering its previous samples. Maintain a constant-time readback
   projection with the same register-only side effects, retaining the queue
   for mixer writes. ENVX/OUTX still reflect the last rendered state, not the
   hardware's per-cycle pipeline. A dedicated 8192-entry DSP queue fits the
   maximum theoretical writes in one PAL frame, adding about 60 KiB relative
   to the old 512-entry ring; CPU-to-SPC queue and save layout are unchanged.
4. Echo feedback narrowed a signed sum to int16 without saturation, making
   strong positive feedback wrap negative. Saturate and clear the low bit as
   in the independent SNES DSP reference. Private echo storage and FIR
   arithmetic are still approximate.
5. Short time-expansion packets could crossfade the first source sample with
   history. Reserve the first sample; preserve both endpoints including
   one-frame inputs. Only the gameplay adapter changes; RF-AUDS2 untouched.
6. The final DAC shifted the Q7 volume product by six (extra +6 dB), while
   the portable mixer multiplied an unbounded main accumulator, risking
   signed overflow. Use a clamped main accumulator and normal Q7 gain.
   Align scalar arithmetic with the R5900 MMI leaf; handle the 0–7-sample
   tail separately, with no vector overread/store. Combined-product rounding
   remains an approximation of the hardware's separately rounded volumes.
   The audible level can be lower than the previously over-amplified build.

## Synthetic regression (no commercial data)

| Fixture | Previous | Corrected |
| --- | ---: | ---: |
| One-shot BRR: chunk-dependent stereo frames (64 total) | 15 | 0 |
| Volume command expected at sample 20, applied at | 68 or later | 20 |
| Positive echo: negative frames after warmup (492 total) | 235 | 0 |
| Short 16-frame expansion: first left sample (expected 10000) | 8750 | 10000 |
| One near-unity voice DAC peak | 32767 (clipped) | 28017 |
| Eight positive voices without negative overflow | FAIL | PASS |

7000 queued writes, complete register-readback comparison, and DAC signed
extrema/output guard tests passed. 4096 additional short nonconstant
stereo expansion tests passed. ASan/UBSan passed. Existing scalar/cache/
modeled MMI, resampler, SPC700 instruction and timer tests, adapter
transport/rate tests, independent libgme envelope onset and ROM Lab
self-test passed. PCM hash goldens changed intentionally based on the new
arithmetic/timestamp contract. The linked R5900 DAC checker now verifies
normal Q7 gain (2000 modeled instruction cases) in the PS2 build CI.

## Trials of Mana, portable real mixer replay

Same privately supplied PT-BR ROM, reset, identical sparse controller replay
through the Duran arena, 12,000 frames per variant; each replay repeated
for deterministic state and PCM hash verification. No ROM, PCM, checkpoint,
screenshots, or input from the game are committed. The new ROM Lab option
`--audio-audit` runs the normal full mixer at native 32 kHz, not the silent
comparison mixer of the default tool. Only aggregate counts/hash are emitted.

| Metric | Previous | Corrected |
| --- | ---: | ---: |
| Emulated frames | 12000 | 12000 |
| Stereo PCM frames | 6400000 | 6400000 |
| PCM samples exactly at int16 extrema, both channels counted | 48263 | 0 |
| Stereo frames with adjacent step >=16384 (either channel) | 9172 | 110 |
| Maximum adjacent step | 38898 | 20724 |
| Both-channel zero frames (includes intentional silence) | 133415 | 395683 |
| Longest zero run, includes startup | 121743 | 121725 |
| Portable core median ms/frame | 0.365 | 0.362 |
| Portable core p95 ms/frame | 0.483 | 0.453 |

The final framebuffer, sampled final CPU/SPC PCs and APU ports match
between the two variants. Candidate counters: 126722 write-boundary splits,
5 non-draining register reads, 327 decoded final BRR blocks, and 52
echo-feedback saturations that would otherwise narrow out of range.
The aggregate step threshold is **gain-sensitive**, not a count of audible
clicks. Zero-frame count includes legitimate silent/quantized signals.
The portable timing is not PS2 performance; extra split blocks may cost
more on EE/MMI hardware. No real-PS2 or PCSX2 audio capture was possible
in this execution environment (the PCSX2 executable is not installed).
The user's reported click is **not confirmed resolved**: remaining work is
sample-accurate SPC/DSP synchronization including ARAM echo and envelope
phase, plus real PS2/PCSX2 output capture across source PCM, rate adapter,
RPC/IOP and SPU2. Retain the current underrun recovery policy.

Independent reference for the DSP feedback clamp and native Q7 DAC scaling:
https://github.com/snes9xgit/snes9x/blob/master/apu/bapu/dsp/SPC_DSP.cpp
(behavior reference, not copied implementation).
