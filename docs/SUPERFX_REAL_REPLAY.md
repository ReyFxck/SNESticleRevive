# Super FX real-cartridge replay and dispatch overhead

This follow-up to **SUPERFX_BROAD_EXECUTION.md** uses a privately supplied
Star Fox US v1.2 cartridge dump for controlled testing. The 512-byte copier
header yields a raw CRC32 of 25FC1BF1; the headerless image is 8FC4E6D0.
No ROM, SRAM, savestate, screenshots or other copyrighted game data are
included in the patch or regression fixture.

## What changed

- Keep the exact kernels and general successor fusion from the broad build.
- Reject cached loop candidates at slice entry when the loop target is not in
  a valid line, the pipeline fetch has the wrong latency, the remaining loop
  count cannot support two iterations, or the available budget is too small.
- Remove the speculative retry after the first decoded instruction. It gave
  little benefit in the real workload and added checks to the hot interpreter.
- Account for fused slow fetches inside the actual fetch decision instead of
  calculating the cache location and validity twice.
- Skip the out-of-line runner when the GSU is idle with no pending bus event.
  Advance the exact same cycle budget and last-step clock accounting.
- Add two per-window direction buckets, one for a directional pad-1 command
  held and one for no direction held. The current frame is associated with
  core, GSU and PPU host ticks, retired instructions, uncached fetches and
  cache fills. No extra timer sampling or per-opcode logging was required.

No guest clock, frameskip, input, raster, DMA/HDMA, audio or rendering behavior
was changed by this follow-up. The broader optimization remains available
rather than being discarded wholesale.

## Real replay

The optional harness creates a deterministic boot-to-Corneria input sequence
and two independent 1200-frame replays from the same generated state:
neutral and alternating directional input. It validates the supplied ROM
identity, uses only temporary files, compares every checkpoint field except
host timing, and checks the directional counts against the exact GSU retirement
counter when diagnostics are enabled.

    python3 tools/romlab/test_superfx_starfox_replay.py OLD NEW /path/to/backup.smc

The portable host reached both the training area and the first Corneria
level. Directional control changes the ship position in the framebuffer.
The local replay did not reproduce the large movement-related slowdown in
ARMSX2; scene complexity and PS2-specific execution costs may differ.

### Real-game benchmark results

Seven alternating A/B repetitions pinned to one host core. Each repetition
runs 1200 frames of the same Corneria starting state; values are median
**host core throughput**, not FPS on a PS2 or ARMSX2.

| Build and replay | Broad build | Follow-up | Gain |
|---|---:|---:|---:|
| diag1, neutral | 1801.82 | 1848.21 | 2.57% |
| diag1, alternating direction | 1770.90 | 1843.79 | 4.12% |
| diag0, neutral | 2020.94 | 2180.42 | 7.89% |
| diag0, alternating direction | 2044.93 | 2143.32 | 4.81% |

A separate diag1 comparison with three variants measured 1748.63 -> 1851.56
neutral (+5.89%) and 1716.42 -> 1805.22 moving (+5.17%). The version that
moved uncached fetches into the slow helper was not selected. Earlier
experiments limiting general prefix fusion also lost performance.

In the original broad build the exact workload for Corneria was:
neutral 35,592,115 retired, 7,988,394 outside fetches, 217,727 line fills;
alternating direction 35,104,704 retired, 7,979,975 outside fetches, 214,110
line fills. In this particular replay movement does not increase total
guest work. This is why the PS2-side direction buckets are needed instead
of assuming movement always creates more polygons.

Validation:
- 9,900 identical real-game checkpoints in diag1.
- 9,900 identical real-game checkpoints in diag0.
- Differential GSU state tests pass at diag0/1/2.
- 300,000 equivalent GO-poll states across all diagnostic modes.
- 432 synthetic dispatch and 720 wide-loop checkpoints match.
- 1,232,292,839 instructions counted exactly in diag1 and diag2.

## Logs on PS2

Use diag1 and the same scene, with approximately five seconds neutral followed
by five seconds holding a direction, repeated a few times. The log line is

    [snes-gsu-motion] dir=0/1 frames=... slow=... max=... core=... gsu=... ppu=... retired=... outside=... fills=...

All timing totals are raw host timer ticks; the analyzer divides by frame count.
A held direction is not proof that the character really moved, e.g. in a menu.
The usual 120-frame window reports continue unchanged.

    python3 tools/romlab/analyze_superfx_log.py emulog.txt

No PS2 cross-compiler or actual PS2 is available in the host lab. Real PS2
throughput and the ARMSX2 movement-related issue remain to be established.

Thanks to @yan00png for the original Super FX restoration reference.
