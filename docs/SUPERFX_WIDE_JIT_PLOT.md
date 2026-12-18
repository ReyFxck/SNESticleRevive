# SuperFX wider native admission and pixel-row spans

Base: d84cbeb (structural interpreter, linked experimental JIT).
The previous native Star Fox replay retired 59,583,592 GSU instructions
over frames 121–1440, at 13.392 ms GSU / 26.995 ms core per frame with
the interpreter. The linked JIT was 13.631 / 27.208 ms and covered only
7.45% of the full (including startup) instruction stream. Exact-store
and LOOP/PLOT kernels already account for about 14 million instructions
in the same scene; they keep priority over native code at slice entry.

## Wider native backend (SNGSU_JIT_WIDE=1)

- Admit cold translations at control-flow boundaries with at least 24
  remaining clocks, and at shorter slice entries. Share the per-PC
  cooldown with the existing dispatcher; no cold lookup per ordinary
  opcode. Lower leaf admission floor to 5 memory/ROM-event or 7 other
  guest opcodes; compare resulting dispatch cost, not only coverage.
- Translate terminal R14 writers (register moves, immediate/loaded
  values, arithmetic, INC/DEC). Finish the leaf and publish the timed
  R14 ROM-buffer update after all preceding native clocks; never chain
  or repeat through the new event.
- Admit uncached ROM blocks with one pending transfer or with multiple
  RAM operations only when actual program ROM and Game Pak RAM host
  mappings are disjoint. ROM-address proofs are still byte-checked;
  program RAM and aliased mappings retain the prior restrictions.
- In memory-intensive native leaves, keep the RAM bank and mask in
  caller-saved R5900 registers. Retain Z/S in a caller-clobbered
  auxiliary register where available, read mapped registers directly
  for terminal branches, and avoid reloading the cached carry flag.
- Do not change guest bus latency, the scheduler clock domain,
  unsupported-device handling, RF-AUDS2, DSP-4 or frameskip.

## PLOT and native MMI A/B

SNGSU_PLOT_SPANS covers non-flushing full/partial contiguous rows,
including a new primary row when the secondary cache is empty. Preserve
stale pixel bytes/flags and exact pending-write timing. Transparent
spans can debit one pending bus event in aggregate. Simultaneous ROM
and RAM events and potentially flushing rows take the reference path.
The existing optional MMI aligned store kernel is enabled alongside
this candidate for native A/B. VU0 is not used: these short,
control-flow-heavy operations require exact integer bus/flag state,
not an unvalidated floating-point vector approximation.

## Validation

- 12,288 new PLOT row cases (24,576 snapshots) per diagnostic level,
  with matching reference state in all three levels.
- Existing host native code executor tests pass (65,536 fuzz cases,
  scheduled slices, native loops, chains, cache changes, PLOT);
  explicit R14 event fixture: 1,536 forced / 531 normal native runs;
  disjoint ROM/pending RAM fixture: 640 forced / 505 normal runs;
  program RAM remains refused.
- Host Star Fox replay, 1,440 frames: identical guest traces, identical
  60,015,556 retired instructions. Old host JIT: 6,206,249 native
  (10.34%); wider host JIT: 10,938,238 native (18.23%). The host code
  executor is not the actual R5900 and its timing is not PS2 FPS.
- 8,700-frame input replay with full-core checkpoint parity.
- Release and ordinary Diag1 remain on the already validated structural
  interpreter; diag1-gsu-span combines PLOT spans and MMI stores;
  diag1-jit adds the wider recompiler to the same experimental options.
  Promotion depends on equivalent actual EE cycle measurements.


## Native EE A/B and admission retuning

Commit cadd527 was tested in the same private headless PCSX2 lab and
frames 121–1440. All four backends matched 59,583,592 retired GSU
instructions and all twelve CPU/SPC checkpoints:

| Backend | GSU ms/frame | Core ms/frame |
| --- | ---: | ---: |
| Structural interpreter | 13.3917 | 26.9954 |
| Previous linked JIT | 13.6314 | 27.2085 |
| PLOT spans + MMI | 13.2776 | 26.8505 |
| Aggressive wide JIT + PLOT/MMI | 14.5447 | 28.1249 |

The PLOT/MMI pair improves the GSU by 0.85% and the core by 0.54%;
both are enabled for normal builds based on this measured pair, not
individual attribution. The diag1-gsu-span-ref variant isolates the
previous structural interpreter. Physical hardware validation remains
outstanding.

The aggressive JIT more than doubled native dispatches (370,312 to
869,499) despite only increasing native instructions from 4,471,343
to 7,353,311 (startup included). Native throughput, not coverage
alone, is the promotion criterion. Retune admission: restrict new
branch-target probes to 40-clock budgets and unhinted sites, restore
7/10-op ordinary leaf minima (including R14 cases), use 32-clock cold
slice entries, back off negative probes, and add a bounded 32 KiB
alternate budget-hint table. Keep the longer matching leaf as the
primary when a smaller valid leaf is admitted. Alternatives still
undergo all existing runtime guards.

Host test: 64 direct alternating long/short hint hits in both
admission modes, exact 8,700 frame checkpoints again. Over the
1,440-frame host replay, tuning reduced runs from 1,258,755 to 684,195
(-45.65%) and cold probes to 130,887, while retaining 8,471,532
native instructions (14.12% coverage, vs 10.34% baseline host JIT).
The wide JIT remains opt-in pending the revised native measurement.

## Local pipeline and guarded conditional traces

Native A/B of commit 903bee6 (same 1,320 frames, same 59,583,592
instructions and all twelve checkpoints): retuned JIT 14.2319 ms GSU,
27.8209 ms core, 6,411,559 native instructions, 513,466 dispatches.
It reduces dispatch overhead compared with aggressive wide admission,
but still loses to the PLOT/MMI interpreter (13.2776 / 26.8505 ms).
JIT remains off in Release and ordinary Diag1.

Two additional independent experimental builds:

- `diag1-gsu-pipeline` (`SNGSU_LOCAL_PIPELINE=1`): during the dispatch
  loop the prefetched opcode and its cost are local scalars. Operand
  helpers now accept these values explicitly; cache refill returns a
  byte without taking the address of the local clock. Publish at STOP,
  slice return, watchdog reporting, native handoffs and existing exact
  kernels. Deep profiling remains on the member-backed path.
- `diag1-jit-trace`: local pipeline plus conditional native joins
  (`SNGSU_JIT_CONDITIONAL_CHAIN=1`). Join previously validated cached
  leaves at Bxx branches, preserving the delay slot and both potential
  next PCs. The generated guard either continues with the same register
  allocator or spills exactly A's live registers and flags, returns the
  side-exit marker, and debits only A's clocks. Both cache proofs,
  prefixes, bus timing, remaining budget, and mapping are verified.
  No new unbounded trace cache or speculative guest memory writes.

All three diagnostic levels matched the local-pipeline differential
suite. The conditional emitter fixture covered all ten Bxx conditions,
29,440 slices per admission mode, with 6,117 normal and 13,492 forced
side exits, including pending writes and cache changes. The 65,536
randomized force-mode cases passed. Both candidates matched every
non-timing field of all 8,700 full-core Star Fox input-replay frames.
On the 1,440-frame host replay, conditional joins produced 25,861
completed joins and 10,928 side exits; native instruction coverage is
unchanged (8,471,532), dispatches decreased 684,195 -> 661,373.
Host counters are not actual EE performance. Native A/B is required
before enabling either candidate by default.

## Native results, reference restoration and direct traces

Commit dff7754, identical 1,320-frame EE workload and all 12 checkpoints:

| Backend | GSU ms/frame | Core ms/frame |
| --- | ---: | ---: |
| Validated PLOT/MMI interpreter (cadd527 A/B) | 13.2776 | 26.8505 |
| Member-backed refactored interpreter | 13.8302 | 27.4295 |
| Local opcode pipeline | 14.0827 | 27.6314 |
| Linked conditional JIT + local pipeline | 14.3509 | 27.9509 |

The local pipeline is a regression; do not promote it. Native EE
assembly reports show its RunActiveCycles growing from 3,044 to 3,164
static instructions, including 62 more static stores (not runtime
frequency). The shared helper ABI also regressed with the flag off;
restore the original member-backed CodeReadSlow/Pipe/PipeWord and
CanPairFetch calling conventions, direct member access, and non-JIT
object layout when local options are disabled. Keep local prefix and
ALU state independently selectable, default off. No decoder is copied.

New opt-in direct traces: decode the selected successor in the same
already-valid cache byte window, without requiring a compiled second
entry. Keep A's existing leaf for short budgets; validate the full
byte span before entering the fused trace. A single guarded native
body retains register mappings across the join, and exact side exits
charge only A. A saturating per-entry wrong-path counter falls back
to the original leaf after repeated unprofitable guards. No change to
guest timings, mutable ROM/RAM rules or cache invalidation. Direct
traces and ordinary chains share the previous bounded code arena.

The new PS2 comparison variants are diag1-gsu-prefix (prefix only),
diag1-jit-direct (direct trace, original member-backed interpreter),
diag1-gsu-size (only GSU compiled with -Os), diag1-gsu-o3 (only GSU
compiled with -O3). The previous experimental variant names remain
available in build-variant.sh; default Release stays -O2, no JIT.

All three reference-mode differential suites passed after restoring
the old ABI. Native emitter tests exercise the new direct trace in
29,440 scheduled comparisons per mode. Host direct joins: 11,620
normal/20,120 forced in the dedicated fixture, with 4,159/4,511
corresponding direct exits. Final reference, local-prefix and direct
JIT each matched all non-timing fields across 8,700 input replay
frames. On the 1,440-frame portable replay, direct traces increased
native instructions to 8,504,343 (from 8,471,532), reduced dispatches
to 655,375 (from 684,195), with 39,586 direct joins / 6,304 direct
side exits. Native performance must be evaluated separately.
