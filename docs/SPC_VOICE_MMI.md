# Experimental R5900 S-DSP voice accumulation

The existing RF-AUDS2 transport remains unchanged. This first voice-mixing change optimizes the guest
mixer's main and echo voice accumulation, not the SPU2 transport, BRR decode,
envelope generation, PMON/OUTX, echo FIR, or final DAC stage.

The PS2 mixer dispatches aligned blocks of four samples to a leaf assembly
routine. Unsigned envelopes expand to halfwords for PMULTH. The intermediate
`(PCM * ENV) >> 7` may exceed signed 16-bit range; PMULTW retains its full
32-bit value for both volume products. Main accumulation wraps at 32 bits,
while each echo addition widens before clamping to signed 16 bits. The
old scalar implementation handles unaligned inputs and all remaining samples.

Build with `SNES_SPC_VOICE_MMI=0` for the scalar A/B reference (the existing
final echo MMI is unchanged in both modes). Default is 1 on main. No RF-AUDS2, SuperFX, DSP4 or frameskip changes.

Validation:
- `tools/pputest/test_mixer_feedback.sh` compares existing PCM/feedback hashes
  and checks the prefix/tail integration using a host-only scalar leaf model.
- `tools/cputest/check_ps2_voice.py` interprets the actual linked EE opcodes,
  checking full-range envelope samples, signed volumes, 32-bit wrap,
  echo saturation, delay slots and exact memory bounds.
- A local source-instruction model passed 4,096 cases, with 502 modeled
  instructions for a 68-sample main-only leaf and 865 with echo. These are
  instruction counts, not cycle timings or measured FPS. Native hardware A/B
  and transport starvation logs remain necessary.

See [the next audio hot-path round](SPC_AUDIO_HOTPATH_ROUND2.md) for FIR, BRR,
interpolation, envelope, SPC700 and resampler changes.
