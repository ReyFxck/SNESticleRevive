# SD interlaced FRAME presentation

The default video.cfg mode ID 1 now uses a fixed 512x240 GS framebuffer
with NTSC/PAL interlaced CRT timing and GS_FRAME (FFMD=1). This is not 480p
or 240p. Each field starts from the same source row grid. The previous
640x480 GS_FIELD exact-blit path remains in mode ID 5 (480i Exact test).
Mode IDs and saved configuration compatibility are unchanged.

The old mode drew 224/239 progressive source rows into a full-height
framebuffer, then scanned alternating rows. The new mode eliminates that
extra vertical resampling stage and keeps the same 2560-VCK horizontal
window for the frontend and game. Default 4:3 transitions do not rewrite
DISPLAY registers. Font drawing uses independent horizontal/vertical
integer scales so the half-height source does not distort regular Latin
or CJK glyphs. CJK vertical minification is inherent to this source size.

Sources:
- https://github.com/ps2dev/gsKit/blob/master/ee/gs/src/gsInit.c
  (interlaced FRAME magnification and CRT initialization)
- https://github.com/ps2dev/ps2sdk/blob/master/ee/libgs/include/libgs.h
  (GS_FFMD_FIELD / GS_FFMD_FRAME)
- https://github.com/ps2dev/gsKit/blob/master/examples/modetest/modetest.c

## Validation

Host: tools/videotest/test_screen_blit.sh and test_direct_probe.sh.
The row sampling model checks 224/239/240 source heights and both parity
values, as well as font scaling; it does not emulate real PCRTC timing.

Target check: select 480i (default), 4:3, nearest, overscan 0,
scanline overlay off. Reproduce Top Gear 2 car selection, observe HUD/FPS
digits and Mega Man X menu. On ARMSX2 and a real PS2, compare the same scene
with mode 5 if errors persist. The diagnostic log should report:
  mode=1 interlace=1 field=1 fb=512x240 display=2560x480 mag=4/0
and menu/game transitions should report scanout unchanged (NTSC 4:3).
PAL uses the corresponding centred 576i signal.

If a defect persists, use the previous raster isolation hotkey
L1+R1+Select: compare the normal carrier, direct-color carrier and the
static framebuffer ruler. Distinguish a defect in game rows from a defect
affecting the frontend text/ruler. Do not infer the cause solely from
the displayed FPS or an emulator's deinterlacing algorithm.

Audio, SNES CPU, HDMA, frame scheduling and save code are unchanged.
No target ELF has been built in the host-only test environment.
