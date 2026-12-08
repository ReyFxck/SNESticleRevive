# Palette coherence and color-math spans

The 02646a3 Top Gear 3000 capture showed two different loads:

- Frame window 1800: 22,080 of 26,880 lines in Mode 7, 62.5 FPS
  estimated capacity, and 10 frames above 105% of the nominal budget.
- Window 26520: entirely Mode 1, 63.2 FPS estimated capacity; CPU
  exclusive of PPU synchronization was 39%, with every line using
  the direct main-screen palette path.

Capacity is estimated from measured EE work and is not observed display FPS.
The new compositor uses one fixed-color cache lookup per flat eight-pixel
cell, and hoists the operand for uniform subscreen cells. If that operand
is black and no halving applies, the full-brightness path uses the direct
palette. Detailed/mixed-mask cells retain the original pixel calculation.

The backdrop entry now has coherence checks at both the CGRAM-to-CLUT
and CLUT-to-raw-LUT boundaries. A mismatch restores the actual programmed
color; it never forces black, modifies emulated CGRAM, or detects games by
name. This is a preventative repair, not proof that the reported second
planet background issue was reproduced.

Diagnostic builds report shadow-repairs in [snes-backdrop] and LUT
repairs in [snes-gs-pixels]. The latter compares eight spaced sample
pixels every 32 ordinary rendered lines to the independent scalar color
formula. It counts mismatches, index-zero samples, strongly blue backdrop
samples, and all strongly blue samples. The example prioritizes a mismatch
then a blue backdrop, then any blue pixel; RGB values are raw carrier
words (alpha is ignored). Flag bits 0/1/2/3 are main/sub/half/subtract,
and bits 4..7 are intensity. These samples measure the EE compositor
before GIF submission, not the texture as subsequently displayed by GS.

Host regression: direct probe (mixed and flat cells, both carriers,
full RGB channel oracle, simulated corrupted shadow, palette mutations),
screen blit, DSP4 adapter/map and ROM Lab self-test. The synthetic x86
benchmark is not a prediction of target FPS. Test the actual ELF on PS2
or ARM/PCSX2 before drawing performance conclusions. If the blue screen
persists, a save state from that scene plus diag1 (10 seconds on the
screen) will enable exact replay and comparison of those counters.
