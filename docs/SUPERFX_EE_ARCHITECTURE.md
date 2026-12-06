# SuperFX: EE architecture and deadline diagnosis

Base: ef2fa88 (Reduce SuperFX dispatch overhead and profile directional input).
Credits retained: Icer Addis, ReyFxck, @yan00png (GSU timing and bus reference),
and the existing contributors.

## Why this batch
The 2026-12-06 17:08:36 diagnostic log reported 5,160 SNES frames,
139,266,884 retired GSU instructions and 43.70% block/fused coverage.
Uncached byte fetches numbered 28,202,931. The final 120-frame window
had core capacity about 42.9 fps, approximately 30.36 actual presentations
per second, 117 late intervals with work over budget, and no reported
missing/duplicated raster rows. That is not evidence for a faulty GS
interlaced mode. A late frame can cost a second refresh interval even when
it only missed the first deadline by a little.

Directions held: 48 frames total, in three mixed reporting windows. The
weighted within-window core ratio was 1.001 and GSU ratio 0.996 (held/neutral).
The all-scene averages are confounded by the scene. This sample does not
prove movement is free or establish it as the cause of the slowdown.

## Production changes
- The GSU's current PBR resolves to a derived base and mirror mask on
  SetMemory, Reset, SetVersion, MMIO PBR write and LJMP. Uncached fetch
  no longer decodes the bank and revision on every byte. Power-of-two
  cartridge RAM also uses the paired immediate path when no pending events
  exist. Irregular, absent and invalid maps retain the previous reference
  fallback. No guest cache line/tag, prefetch cost, pending event, delay
  slot, bus rule, PPU geometry or clock rate is changed.
- The one-shot long-job diagnostic is a cold function; the job still
  runs past the diagnostic threshold. This is not a forced STOP or IRQ.
- New [ps2-late-attribution] record distinguishes core-alone overruns
  from frontend crossings, only for intervals already classified late.
  Measurements with inconsistent nesting are counted separately. The
  previous cadence, IRQ and report-cost records remain compatible.
- Log analysis also compares neutral and held directions within the
  same report windows and weights the neutral result to the held count.
- CI publishes native EE disassembly and symbol sizes for GSU, scheduler,
  and PPU, plus the actual compiler version and compilation mode, as
  Native-EE-release / diag1 / diag2 artifacts. Their creation is
  nonblocking and independent from the ELF deliverable directory.
- GSU-only optimization level can be selected by SNGSU_OPT_LEVEL=2 or 3,
  CI_GSU_OPT_LEVEL repository variable, and ROMLAB_GSU_OPT_LEVEL on host.
  Default remains O2. Other files and established safety flags are
  unaffected. The optimization-level choice participates in the build
  config cache signature.

## Measured candidates
7 alternating runs of 1,200 frames per input mode, same saved Corneria
starting state, private cartridge dump, fixed host CPU affinity. These
are **host-core fps**, not actual PS2 fps. Baselines vary slightly
between benchmarks. Relative differences below compare each paired run.

| Candidate | neutral median | moving median | decision |
|---|---:|---:|---|
| in-decoder slice loop | -3.96% | -3.14% | discard |
| GNU label dispatch + slice loop | -1.93% | -1.54% | discard |
| PBR binding and cold watchdog | -0.52% | +1.08% | retain, no established host gain |
| PBR binding plus extra refill/event rewrite | -1.46% | -1.82% | discard extra changes |
| GSU-only O3 vs O2 | -1.52% | -0.98% | optional only; default O2 |

All tested alternatives matched the replay checkpoints. A faster PC build
would still not prove an EE improvement; similarly, the simpler PBR
fetch may help the EE even though the host result is inconclusive.

## Validation
- 7,500 boot/campaign checkpoints and 1,200 neutral + 1,200 directional
  Corneria checkpoints against base: identical frame state traces.
- Differential harness in all three diagnostic configurations, including
  61,440 additional PBR/ROM/RAM/revision/address/speed combinations each.
- 100,000 whole/partial GO-poll span cases per diagnostic mode.
- Hardware accuracy tests for HDMA, Mode 7, DMA, OAM, APU and cadence.
- 432 synthetic dispatch and 720 wide-loop matching full-core checkpoints.
- Exact light/deep retirement counts for 1,232,292,839 instructions.
- All three diagnostic levels built on host; CI parallelism regression passes.

## Native constraints and next measurement
No R5900 toolchain or PS2 was available locally. The report is meant to
measure the native compiler's instruction count, code size, spills,
branch delay slots and the existing integer bit-plane packing before
changing code generation further. This change does not implement a native
JIT, MMI assembly or VU microprogram, and does not claim native FPS gains.
A full recompiler needs a separate invalidation, delay-slot, MMIO and
clock-accounting design. VU0 is not a drop-in replacement for a branchy
CPU interpreter. Avoid using it merely to make the VU busy.

Do not remove gsKit synchronization or change the field mode to mask late
frames. The existing host presentation path is left as is. See gsKit
upstream https://github.com/ps2dev/gsKit and VU instruction reference
https://www.ps2dev.com/files/vu-instruction-manual.pdf for native review.

For a target comparison: use diag1 from the same CI build, same game,
same mode and same scene; keep frameskip off during measurement. Compare
core/work/cadence rather than ARMSX2's PS2 VBlank alone. Collect the log
and Native-EE-diag1 archive. No ROM or save is distributed in the patch.
