# PS2 presentation and audio handoff follow-up

## Evidence from Top Gear 2 (emulog(5).txt)
All video-layout records report mode=1, interlace=1, field=0, 640x480;
gameplay uses MAGH=4, MAGV=0, overscan=0, filter=0. This build still used
the legacy blit, not the opt-in exact, fixed-window or frame tests.
The report of HUD pixels moving in horizontal bands during track motion
is consistent with interlaced field reconstruction, but is not proof.
The game is progressive according to the SNES PPU logs. Core GS stage/copy
checks and source raster activity cannot test the final physical scanout.

First and last audio windows, 66.7287s to 350.3776s:
- underruns 102 -> 912 (+810), silent frames 48903 -> 128000 (+79097;
  about 1.65 seconds spread over 283.65 seconds).
- missed-refill count remains zero; submitted/accepted PCM equal in the
  last window and no zero/partial admission at that point.
- 142 core timing windows, only five slow frames counted, measured core
  capacity 70.5 to 135.5 FPS. This does not establish the same performance
  on real hardware.
These counters indicate real queue starvation rather than dropped RPC
submissions; they cannot establish every cause or how audible each was.

## Presentation
Mode 1 now uses the existing bounded fixed-point final sprite, without
requiring the user to select a test mode. Mode 8 (480i Legacy blit) preserves
the previous baseline. Other IDs retain their meanings. Mode 7 (480p
Progressive) uses gsKit's DTV 480p progressive FRAME mode with the existing
640x480 buffer allocation and exact blit. Host remains 60 Hz; PAL content
cadence still follows the existing scheduler. No change to SNES raster,
HDMA, or GS scanline rendering. 480p needs a compatible component/RGB
display or emulator; do not select it on composite-only hardware.
Modes are saved and applied at restart as before. Video logs include
blit=legacy/exact for verification. Ref: gsKit examples/basic and
examples/modetest, and PS2SDK libgs FFMD definitions.

Target A/B: on ARMSX2 test default mode 1, 480p mode 7, 480i Frame test
mode 4, and legacy mode 8 if useful. Use 4:3, nearest, overscan=0, X/Y=0,
scanlines off, same ROM scene, fixed emulator deinterlacing. Test 240p
as another control if supported. If missing lines disappear in progressive
mode, inspect field handling; if they persist there, examine source
carrier and final blit. None of these tests substitutes for real PS2.

## Audio
Previously BGM stopped feeding while the device remained running; ROM
loading or menu inactivity drained the ring and new gameplay inherited
the starved stream. Menu transitions now stop and flush the old stream
before starting the other producer, and preserve the adapter's existing
3584-frame prebuffer at restart. Reset IOP diagnostics per new stream so
menu/loading underruns do not contaminate game measurements. Same-rate
ROM switches reset the resampler history. The SPC700/S-DSP clock remains
32 kHz nominal; no clock, DSP, or IOP binary change. Long-term drift or
later queue starvation still needs target measurement.

## Tests
- tools/videotest/test_screen_blit.sh: 72 geometry cases / 59,100 samples,
  32,896 black-span cases, 7,869 display-origin cases.
- tools/rfauds2test/build.sh: existing transport tests plus rebuffer after
  a starved menu stream, no premature start with 798 frames, reset stats
  and complete PCM preservation after restart.
- tools/pputest/test_mixer_feedback.sh and test_hardware_accuracy.sh pass.
Host tests are not an ELF cross-build or console validation.
