# Restore the v1.1.0 SNES carrier

Hardware report dated 2026-11-26: v1.1.0 did not exhibit missing
horizontal lines. Audio and Chrono Trigger progression were separate
reported issues. This is a reported good boundary for missing lines,
not a claim that all v1.1.0 video or gameplay was bug-free.

Verified git references:
- v1.1.0: 5d85cf0 (2026-09-21)
- v1.1.1: 4277e60 (2026-10-02)
- 25be5e1: change the GS composition output to a 512-dot carrier
- 2661238: switch the frontend output texture between NES and SNES formats
- 061ab08: show the full 512-dot carrier
- db4567a: switch global logical transform and PCRTC gameplay aperture
- bd7e506: PAL/NTSC output and source cadence
- 3241845 / d33c747: direct scanline batching
- d49ddca / 06be5e5: palette DMA changes

The separated UI/game viewport from the preceding change is preserved.
Neither changing scanout/field mode nor changing the final blit previously
resolved the reported missing rows. This experiment restores the v1.1.0
256x256 PSMCT32 carrier (formerly 512x256 PSMCT16) across all producers,
without rolling back the SNES emulation or audio core. Both layouts occupy
256 KiB and use 1024 bytes per row. Mode 5/6 final 512-dot lines are
collapsed only for this carrier; current native-hires fetching and cached
512-dot data are unchanged. True hires detail is temporarily reduced.
The original 512-dot output remains buildable with
SNES_CARRIER_NATIVE_HIRES=1 in snes_carrier.h.

The GS FRAME and SCISSOR, direct multi-line XYZ end, full color-math
compositor, black-span packets, direct CPU probe, upload destination
BITBLTBUF/DBW/PSM, and frontend TEX0 all use the same width and format.
Normal CGRAM colors remain 32-bit instead of undergoing an extra
quantization step. No saved state format, emulated timing, audio, CPU,
HDMA, or memory-card behavior is changed.

Host regression suite covers the two formats independently; test
screen_blit.sh checks 65536 input colors per format, guarded output rows,
256 black-clear packets, and existing geometry. test_direct_probe.sh
also passed. No target SDK/real-console run performed here.

Target validation: test the same Top Gear 2 car selection and Mega
Man X text at defaults (480i, 4:3, nearest, overscan/offset zero).
The emulog layout should report carrier=256x256 psm=0. If the issue persists,
the next historical differences to isolate are batching/CLUT and
GS memory allocation changes; a pure carrier change does not prove
a PCRTC/field or PPU bug.
