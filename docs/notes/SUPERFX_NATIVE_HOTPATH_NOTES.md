# SuperFX native hotpath — f5a7635

Base: `f5a7635ee47e7f4690266d226bc7375f60172dd4`.
This overlay contains changed and new source files only. Existing SuperFX
reference credit to @yan00png is retained. No game ROM is distributed.

## Default path

- One shared fused fetch block inside the GSU decoder instead of the
  separate FetchPairSuccessor function. Normal retirements continue in
  the same decoder, with the original timing/budget and STOP semantics.
- Publish retired/fused counters once per slice; preserve deep profiling.
- Restore inline completion of pending RAM-only fetch events.
- Reject ineligible cached loop candidates early and reuse their validated
  clock, position and opcode. Preserve GO poll stopping and IRQ timing.
- Aligned cache line/color-row copies, pairwise RPIX, masked PLOT spans,
  and packed complete-word stores. Keep wrap, arbitrary alignment, pending
  last byte and one-byte RAM mirroring exact.
- Move the PPU scanline OBJ scratch from the call stack to the renderer
  instance. No video mode, resolution or GS presentation changes.
- Extend CI native assembly report and operand-boundary tests.

## Optional research (off by default)

`CI_GSU_MMI_STORE=1`: guarded native aligned quadword writes and cache
copies. Every standard build also tries a tiny compile-only assembler
fixture; see mmi-probe.txt and mmi-store-assembly.txt in the EE report.
A passing assembler probe is NOT native runtime equivalence.

`CI_GSU_REGISTER_SPAN=1`: experimental register predecoder includes
IBT/IWT to R0–R13, with all operand/successor reads preflighted before
state changes. This is not a complete GSU dynamic recompiler.

`CI_VU0_SHADOW=1`: diag2 only, existing Mode7 shadow comparison. No
new VU execution is enabled in the main path. Native MMI and VU need
hardware/EE validation before enabling for ordinary gameplay.

## Validation

Host differential tests versus f5a7635: all three diagnostic levels,
with register predecoder off and on, passed. Expanded operand edges
56,320 cases per run. 300,000 GO poll comparisons; 17,960 GSU oracle
cases. Plane conversion: 98,304 original, 65,536 aligned, 524,288 plane
pairs, 11,264 pixel spans. Packed store: 16,640 alignment/guard cases.
PPU hotpath and hardware accuracy suites passed. VU portable model:
67,504 comparisons, not native VU testing.

Full-core synthetic checkpoints: dispatch 432, wide loops 720, pipeline
144, polling 1,536. Diagnostic work count: 1,232,292,839 retired GSU
instructions matched in diag1 and diag2.

Star Fox US v1.2 private user-supplied cartridge dump: 7,500 boot/menu
and 1,200 each neutral/movement Corneria checkpoints matched in diag1
and release. Host diag1 benchmark, same replay, 1,870.67 -> 1,911.28
FPS neutral (+2.17%), 1,830.43 -> 1,875.49 FPS movement (+2.46%).
These are unpaced host throughput numbers, NOT PS2 gameplay FPS.

Native EE baseline f5a7635 supplied diagnostic: core mean 21.277 ms,
GSU 9.79 ms, PPU 4.182 ms; 33.82 displayed FPS, 101.49 EE ticks/retired
GSU instruction. The old FetchPairSuccessor was called about 47.24
million times. Its stack traffic is targeted by this change, but the
new EE assembly and native runtime have not been measured here.
CI must compile the native ELF; no PS2 toolchain available locally.

## Next measurement

Build with default variables (no experimental flags). Run diag1 at the
same settings as the f5a7635 log: boot, Corneria, stationary then sustained
movement, same duration. Save emulog and the diag1 EE report
(ee-hotpaths.txt, sngsu-disassembly.txt, snppurender8-disassembly.txt,
snes-disassembly.txt, sngsu-symbols.txt, compile-mode.txt, mmi-probe.txt).
Compare core/GSU/PPU time, ticks per retired instruction, deadline misses,
and visible FPS alongside identical scene workloads. Do not compare
diag2 FPS to diag1.

Suggested commit: Optimize SuperFX native dispatch and packed memory paths
