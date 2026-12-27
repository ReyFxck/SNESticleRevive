# Integrated native optimization and validation round (2026-12-27)

Base main: 42e3dde704c543c58552c30c290f62999f8c8289.

## Active architecture correction

The prior fork audit described the historical separate GS tile/quad tier
from a stale working-tree copy. At this base, neither snppu_gs.c nor
snppurender_gs.cpp exists in the actual build/source tree. The active
SNPPUBlendGS produces raw carrier rows in the EE scratchpad and sends
them through GIF DMA in groups of three. Do not restore the removed
quad tier or route raw rows through VIF merely to claim VU1 utilization.
That would change the already validated renderer and could add transfers.
The VU1 work below is an independent, bounded prototype.

## Changes

- **GS carrier:** preserve the existing raw-image transfer and ordering;
  cache the previously programmed batch height. The usual three-line
  upload now patches only TRXPOS, not the three other uncached fields.
  The original one-line template records its initial height, and any
  shortened batch still updates TRXREG, image NLOOP, and DMA REF QWC.
- **SA-1 shared-bus:** on ROM/IRAM-only scanlines don't clear untouched
  BWRAM occupancy. Avoid publishing the same finalized event cursor
  when no event became eligible. This preserves the existing direct
  memory paths and contention timing; it is not a new SA-1 dynarec.
- **SPC700:** give the compiler constant denominators for the hardware
  prescalers (16/128 * 21). Avoid variable divide/modulo when the timer
  advance crosses only one target edge. Keep arbitrary tick values,
  target wrap, TEST gating and save-state format. No RF-AUDS2 change.
- **HDMA:** combine two sequential, mapped, allowed indirect-address
  reads. Trapped accesses, forbidden addresses, page/bank wraps and the
  final terminating channel's high-only read retain the bytewise path.
  Publish the final open-bus byte and debit exactly the original clocks.
- **Diag1 hardware PMU:** sample at core-frame boundaries; report 30
  frames per event pair, rotate I/D cache misses (6/6), BTAC/branch
  misses (4/3), single/dual issue (2/2). Counter control is stopped
  before readings, reset and restarted each frame, and excluded from
  ordinary release, host builds, deep and legacy-profile builds.
  Report event IDs, counts, core Count ticks, and zero/unsupported
  status. Nonzero counts alone do NOT authenticate physical hardware.
  The existing separate subsystem timing remains inclusive.
- **Super FX:** expose the existing compact-table native JIT as
  diag1-jit-cache, keeping regular release and Diag1 on the interpreter.
  PC-indexed hint/cooldown/hotness tables shrink from 384 KiB to 48 KiB
  (87.5%); the code arena from 768 to 128 KiB; cache slots from 4096 to 1024.
  Retain all byte/event guards. Cache collisions may cause misses,
  not guest-state changes. The new A/B image has safe frameskip disabled
  at build time; no skipping is used as an optimization. Existing
  menu defaults and other build variants are not changed.
- **VU1:** tools/vu1test contains an original VU1 microprogram and a
  standalone ROM-independent PS2 ELF. It accepts 16-byte fixed-point
  quad descriptors and generates exact 32-byte REGLIST payloads;
  a GIFtag plus 2*N output qwords fit within VU1 data memory at QW512.
  Test-only, no XGKICK, no game rendering or GS writes. The native probe
  uploads via VIF1, runs the microprogram, waits for FLUSHE and compares
  every output qword against an independent EE implementation. It reports
  raw EE Count ticks including submission and wait. The CI assembles
  and links the standalone probe; execution is required on a PS2/PCSX2
  before any game-side integration. A future XGKICK path must separately
  validate Path1/Path3 ownership, state, alpha and exact frame images.

## Local validation

The executable/toolchain for native PCSX2 was not available in this
workspace. All timings below are portable ROM Lab on the host, not PS2
FPS. Tests use privately held files; no ROMs, BIOS, PCM or save-state
files are committed.

- Star Fox moving Corneria, 1,200 frames: all checkpoints identical.
- Super Mario World Koopa replay, 600 frames: all checkpoints identical.
- Trials of Mana, 1,200 frames: 640,000 stereo frames, identical
  pre-output PCM hash and no difference in PCM discontinuity statistics.
  This is not a physical-SPU2 click detection test.
- Both ROM Lab self-tests PASS.
- Hardware-accuracy suite PASS: HDMA mode/direction/address, wrap,
  active list, repeat/stop oracle (510 cases/32,768 scanlines),
  DMA A-bus map (16,777,216 addresses), SPC timer/memory (312,521
  assertions), APU physical memory (1,181,742 assertions), etc.
- SA-1 suite PASS: packed-bus differential (16,777,216 addresses,
  85,000 events), deferred bus (4,900 slices per path), I-RAM and DMA,
  VBR mappings, all arithmetic/IRQ tests. No SA-1 commercial gameplay
  replay was available locally; this is synthetic hardware coverage.
- Compact JIT configuration (force=1 and normal=0): 65,536 randomized
  cases, arithmetic, native cache/chain, R14/ROM/RAM event and
  generation tests pass for the host R5900 code executor.
- VU1 portable packet model: 139,264 quads, 176 packet lengths, exact.
  This does not execute the VU1 microcode.
- Incremental build isolation test PASS.

Five alternating host replay pairs:

| Replay | Baseline median host fps | Candidate median host fps | Median paired change |
| --- | ---: | ---: | ---: |
| Star Fox | 1014.68 | 1007.01 | -0.89% |
| SMW | 3568.80 | 3557.50 | +0.94% |

Both changes are small relative to session/pair variation, with no
demonstrated speedup on the host. These measurements exclude the native
GS transfer and PMU paths. Do not claim an EE improvement until native
cycle and hardware counter results on comparable scenes support it.
The compact native JIT is an opt-in artifact, not a performance claim.
No DSP-4 changes, no RF-AUDS2 modifications, no imported Snes9x code.
