# Native GS carrier color-math optimization

Parent: d8c1cfc (normal Mode 0/3 BG cache).

The PCSX2 Diag1 name-entry fixture in Tales now costs 5.26M EE cycles
per core frame. Its output stage still spends about 4,234 cycles per
line expanding indexed colors (19,440 direct and 7,440 math lines per
120-frame window). EarthBound's busy Mode 3 intro devotes approximately
11,227 cycles per line to expansion and math, all non-direct.

This change keeps the existing calibrated color rules:
- Full-brightness duplicated PSMCT16 output is derived directly from
  the saturated 10-bit RGB lanes. Each 8-bit component is quantized
  exactly as the previous RGBA round trip.
- Half-add never saturates (two independently halved components are at
  most 127 each); additive/subtractive mixed and dim paths remain exact.
- At full intensity, uniform main/sub/half masks can apply four
  independent packed RGB operations at once using EE MMI word
  arithmetic. The GS renderer verifies all four combinations (add/sub
  and full/half) against 2,048 scalar sample pixels when constructed.
  If native verification fails it uses the scalar implementation.
- Direct palette expansion recognizes 16-pixel flat runs and uses one
  broadcast for 64 output bytes. Mixed and detailed cells retain the
  original 8-pixel/scalar fallback. No frame or scanline is skipped.

No VRAM, CGRAM, PPU register, CPU/APU timing, audio, DSP-4, or state
format changes. The existing palette tables and raw DMA layout retain
their sizes. Math uses actual resolved palette entries, including
CGRAM 0 / fixed-color distinction and per-scanline palette updates.

Validation: host regression compares 4,194,304 direct/composited
pixels (RGBA32 and duplicated native carrier) against independent
scalar math, with 2,048 packed-lane and 32,768 indexed math checks.
The test covers random and uniform masks, all brightness levels,
both arithmetic operations, fixed color, palette updates, backdrop,
flat regions and detailed pixels. The MMI instructions require
separate PS2/PCSX2 validation; host tests cannot execute them.
