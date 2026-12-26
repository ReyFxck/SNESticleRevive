# Super Mario World: presentation audit (2026-12-26)

Scope: official main at 54d6487. A tester reported approximately 30–33 FPS
on a physical PS2, including the right-hand starting level with red Koopas,
while an Android PS2 emulator held 60 FPS. Frameskip was reported disabled.
The separately modified GS-PPU implementation is not part of this baseline.

## Evidence and limits

- Historical diagnostic evidence (PERF_ACCURACY_ROUND6_2026-11-25.md):
  11,730 SMW frames, core 12.096 ms/frame, core capacity 82.67 FPS,
  start-to-start cadence 58.80 FPS and maximum interval 33.455 ms.
  Core capacity is not delivered FPS. This is historical, not a new PS2 run.
- New portable-core replay: 2,340 frames including title, map and the
  reported level; the replay matched exactly on two passes, with zero
  unsupported CPU/APU/SA-1 opcodes in the trace. Host-only p50/p95
  core time 0.244/0.347 ms. This cannot predict EE or GS performance.
- At 60 Hz, the budget is about 16.67 ms/frame. Missing a display
  deadline can produce a roughly 33 ms interval even when average
  core time is below budget. The present investigation does not establish
  which component caused the physical tester's missed deadlines.
- No native PCSX2 executable or PS2 toolchain was available in this
  local session. The local tests below are not a real-PS2 benchmark.

## Changes

1. For an opaque final gameplay sprite, clear its physical complement
   rather than the full framebuffer. Menu/blank paths and potentially
   discarding GS test states retain the full clear. Clear both borders
   and any uncovered area on every frame, including both draw buffers.
   The packet uses the existing tested half-open viewport geometry.
   At default 640x480 with 224 visible SNES lines, clear coverage goes
   from 307,200 to 20,480 pixels (-93.33%); this is pixel coverage, not
   a measured GS timing improvement.
2. Close empty FIFO lists without a DMA kick. For nonempty inline-only
   chains, synchronize the actual cache-line-aligned extent instead of
   requesting a full EE cache flush. Typical five/three-register lists
   contain 128/96 bytes before alignment. External/opaque references
   retain the conservative full-cache fallback; GIF drain ordering and
   synchronization are unchanged.
3. Diagnostics report the video settings fingerprint once per session
   or change (display frequency/mode, TV standard, filter, scanlines,
   viewport controls, frameskip and HUD). This helps compare equivalent
   workload and settings without frequent new logging.

No emulated timing, frameskip policy, audio backend, DSP-4 or enhancement
chip changes. No changes to VBlank wait/flip policy.

## Validation

`bash tools/videotest/test_screen_blit.sh`: passed both carrier formats;
38,149 opaque rectangle/packet cases per format, 28,224 original raster
border partitions, existing screen sampling, color and interlace tests,
and the new GIF FIFO cache-policy tests using recorded DMA/cache calls.
These tests exercise geometry and submission logic, not physical GS
rasterization or DMA timing.

For native follow-up use identical ELF/settings, NTSC 480i, disabled
frameskip/scanlines, nearest filtering and the simple FPS HUD. Compare
the title, map, and right-hand level using the diagnostic core and
front-end/cadence windows. Keep physical/PCSX2 measurements separate.
ROM, BIOS, input replay, screenshots and raw traces stay private.
