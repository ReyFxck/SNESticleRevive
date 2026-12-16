# S-DSP and audio hot paths (round 2)

This round keeps the original 32 kHz DSP timing and RF-AUDS2 transport.
It does not change SuperFX, DSP4, frameskip, guest audio quality or the
SPC700 instruction set.

- Full eight-tap stereo echo FIR: an R5900 PHMADH leaf computes the
  two signed dot products from aligned histories and coefficients.
  Scalar one-tap and short-block paths remain in place. The feedback,
  rounding, clipping and ARAM writes are unchanged.
- Gaussian interpolation: contiguous constexpr coefficient quartets
  and reuse of a constant interpolated sample while pitch is zero.
- BRR: a 64-entry per-mixer decoded-block cache with exact source bytes
  and relevant predictor histories in the key. Filter 0 takes the
  existing decoder path. Mutable ARAM, aliases, and overlapping
  output are covered in the host tests.
- Envelopes: group runs without envelope ticks, retaining exact update
  boundaries and countdown.
- SPC700: coalesced deferred-cycle plain RAM word accesses; overlapping
  I/O and IPL ROM mappings retain the original access path.
- Resampler: share stereo chunk/lookahead scheduling while keeping
  independent channel history and bit-identical cubic interpolation.

On a clean rebuild, each optimized backend may be compared separately:
`SNES_SPC_VOICE_MMI=0`, `SNES_SPC_FIR_MMI=0`, or
`SNES_SPC_BRR_CACHE=0`. Each defaults to 1. Cache gain depends on
actual reuse; compare cold streams and repeated samples on hardware.

Validation before integration:
- Host mixer PCM/feedback regressions at 32, 44.1, 48, and 24 kHz,
  including fixed pitch, echo, lifecycle and an MMI wrapper model.
- 18,432 SPC700 differential cases with 3,002 I/O events;
  131,072 BRR blocks and 131,072 overlapping outputs;
  49,152 BRR cache key cases and 49,152 overlapping outputs;
  65,536 Gaussian interpolation cases covering every phase.
- 1,024 randomized streaming resampler cases with independent
  reference math, odd chunks, flush, mono and frame cadence.
- 8,192 FIR dot products in a local instruction model;
  CI checks the actual linked EE instructions using the same oracle.
- Existing RF-AUDS2 adapter and diagnostic queue tests pass, including
  retries, async queue occupancy, source reuse and transport failure.

Native timing and sound playback on PS2 hardware remain necessary;
host models do not establish an FPS gain or resolve audio starvation.
If audio cuts persist even in light games, capture the existing
`[ps2-audio]`, `[ps2-audio-queue]` and `[ps2-audio-rpc]` diagnostics
before changing buffer sizes or scheduling. No dynarec is introduced.
