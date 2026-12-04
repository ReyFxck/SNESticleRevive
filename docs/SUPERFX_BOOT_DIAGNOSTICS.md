# Super FX boot diagnostic follow-up

Base: 24d4501. The Star Fox US v1.2 diagnostic log from 2026-12-04
shows four GSU jobs (all reached STOP), no subsequent GSU operations
after frame 240, forced blank (INIDISP=$80), and a persistent S-CPU IRQ
signal with PC sampled at $02:DCC5/$02:DCD0. The generic debug peek
returned FF for mapped ROM traps, so the previous instruction capture
could not identify the stalled code. It does not prove the ROM is corrupt.

Changes:
- Explicit S-CPU write of GO=0 clears cache valid flags and CBR even
  if GO was already zero. STOP still preserves CBR/cache. Nintendo
  SNES Development Manual Book II, cache operation, p. 2-6-13/14.
- Side-effect-free diagnostic peek resolves known Super FX ROM/RAM
  callbacks; logging does not acknowledge IRQ or advance the GSU.
- Bounded [gsu-job] start/stop/irq-ack, [gsu-bus] denied-access trace,
  and [gsu-state] IRQ source / GSU state summary.
- The previous Super FX timing contribution by @yan00png remains intact.
- No video, audio, CPU scheduler, HDMA, save layout or other chip changes.

Run diag2 from a cold game boot, let the black screen remain for 10-15s,
then capture the log. Confirm whether the game actually displays video;
a passing synthetic test is not evidence that the commercial ROM boots.

Validation: host GSU tests, ROM Lab self-test, and synthetic MC1/GSU2 ROM
bus tests including STOP IRQ acknowledgment in normal/deep diagnostic
builds. No actual PS2 game execution was available here.
