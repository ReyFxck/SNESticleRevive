# SuperFX — native R5900 block backend

Base: `f1daf8b0bbd7707b13240807bcd445a3fe0e0739`.

This is a hybrid dynamic recompiler, not a replacement of the entire GSU
interpreter. At runtime it translates eligible guest blocks into actual
R5900 integer instruction words. Native leaf functions keep guest registers
in caller-saved EE registers; the scheduler accounts for exact original
guest clocks. Unsupported cases continue through the existing interpreter.
The generated code is never included in savestates.

## Scope

- Arithmetic, logic, multiplication, shifts, prefixes, immediates,
  selected branches and delay slots, LINK/LOOP/JMP.
- Guarded RAM reads/writes and ready ROM-buffer operations.
- Register allocation, deferred flag writes, bounded cache, hot-block
  admission, live-byte validation, and instruction cache synchronization.
- Existing exact kernels retained; unsupported operations (e.g. PLOT,
  RPIX, cache fills and bank changes) retain their original execution paths.
- Native startup smoke test checks actual emitted code on the EE and
  disables the backend if its results differ.
- Code arena: at most 768 KiB, plus translation metadata and hints.
  No JIT code allocation for builds with the backend disabled.

## Build and test

CI defaults: **diag1 enables JIT**; release and diag2 remain reference builds.
`CI_GSU_JIT=0` disables JIT in CI; `CI_GSU_JIT=1` also enables it for
release (deep diagnostic builds always disable it). Local make defaults
to `SNGSU_JIT=0`; pass `SNGSU_JIT=1` to enable it on the EE.

Host validation:

- `bash tools/superfxtest/test_jit.sh`: 65,536 randomized cases (32,160 native
  blocks, 199,876 guest instructions), cache reuse/invalidation.
- ASan/UBSan run passed (leak detector unavailable in this environment).
- Legacy GSU state differential tests passed at diagnostic levels 0/1/2.
- Star Fox US v1.2 replay: 9,900 matching full-core checkpoints:
  7,500 boot/campaign, 1,200 Corneria neutral, 1,200 Corneria movement.
- Synthetic full-core checks: 432 dispatch, 720 wide-loop, 144 pipeline
  pair, 1,536 polling checkpoints. Work counters matched across diag1/2
  for 1,232,292,839 retired guest instructions.

The host tests execute a model of the emitted R5900 machine words, not an
EE performance simulator. Native C++ paths were syntax-checked with
stub SDK cache declarations; no EE toolchain or PS2 is available locally.
The real ELF build and on-device performance remain to be validated.
Do not interpret host coverage as a percentage speedup.

Final replay native retirement coverage: boot/campaign 21.89%, Corneria
neutral 11.57%, Corneria movement 10.69%. Existing optimized interpreter
kernels account for additional work outside this metric.

## Diagnostics

Use diag1 and send the emulog/EE reports. Look for:
- `[snes-gsu-jit-selftest] PASS`
- `[snes-gsu-jit]`: retirement count, block executions, compiles,
  misses, rejects, and emitted words.
- `[snes-gsu-jit-cost]`: probes, sampled EE ticks and hit ticks,
  and compile ticks.

Compare the same scene, same settings, and same ROM against the reference
build. No cartridge ROM, user save, or generated ELF is in this overlay.

## Dispatcher revision — base 9274037

The first on-device log confirmed the native self-test passed but the
dispatcher cost outweighed its benefits (3.62 guest instructions per
native invocation; roughly 4.12 ms/frame through the sampled lookup/execution
path). This revision separates the hot path from the cold hash/compiler path.

- Packed PC hint checks opcode and budget at interpreter control-flow exits.
- Hot lookup validates actual fetched bytes, prefix, fetch timing, cache-line
  validity, and memory readiness directly; no hash-table scan or speculative
  byte window on a hit.
- Per-PC negative admission cooldown avoids retrying full lookups on every
  miss. Known rejections have a longer cooldown; valid hot hits bypass it.
- Consecutive native leaves use the same inlined dispatcher; this is not
  unchecked native cross-block patching.
- Eligible cached LOOP blocks execute a native back edge with a bounded
  iteration count. Up to seven guest registers can remain in EE registers
  across iterations; otherwise the loop remains native but spills each
  iteration. Refuse repetition if the body changes R12/R13 unexpectedly or
  has pending memory events. Startup checks the new native-loop ABI.
- New [snes-gsu-jit-dispatch] counters separate hot hits, cold lookups,
  throttled probes, repeated-loop runs and extra retired instructions.
- Additional hint/cooldown storage is 192 KiB; code arena remains bounded.

Host replay against the original interpreter: all 9,900 checkpoints match.
The previous and new host-model metrics (not EE wall-clock benchmarks):

| Replay | Old native coverage | New native coverage | Old full probes | New cold probes |
|--|--:|--:|--:|--:|
| Boot/campaign | 21.89% | 29.31% | 27,739,863 | 2,556,759 |
| Corneria neutral | 11.57% | 23.84% | 4,416,119 | 557,142 |
| Corneria movement | 10.69% | 23.62% | 4,338,094 | 570,867 |

The native loop is covered by dedicated synthetic tests (1,728 extra
retirements with forced admission; 1,512 with normal admission) but was not
used in these Star Fox replay windows. All legacy state differential tests
(diag0/1/2), 65,536 randomized cases, ASan/UBSan, dispatch/wide/pipeline/poll
full-core tests and exact work counts also passed. Native PS2 compilation
and performance still require CI and on-device validation.

## Memory and trace revision — base 39b1d8a

The previous ARMSX2 run showed that the cheaper dispatcher recovered
performance but still spent about 2.68 ms/frame in lookup/execution,
averaging only 3.99 guest instructions per native invocation.

This revision:
- Continues cached native blocks across buffered byte/word stores. The
  decoder accounts for residual write latency, fetch/ALU time and later
  bus waits. Pending addresses/data are kept in architectural state;
  pending writes are advanced by the emitted code, not committed twice.
- Allows cached blocks to enter with a known valid pending RAM write and
  no ROM event. Repeated LOOP/BRA traces can include RAM when their entry
  and exit pending latencies match. Register pinning retains six guest
  registers for RAM loops, seven otherwise.
- Follows static forward BRA targets within the validated cached byte
  window, including prefetched delay-slot operands. This is single-leaf
  trace formation, not general cross-block native patching.
- Emits non-flushing entry PLOT, including transparency, dither and
  pixel-cache color/coverage writes. Full rows, row changes and RPIX
  continue in the reference path. No change to the PS2 video backend.
- Reuses verified cached-byte proofs within an uninterrupted cycle slice;
  cache fills, invalidations and writes invalidate those proofs.
- Rejects short ordinary leaves (<5 guest instructions) and short
  memory/PLOT leaves (<4) under normal admission; repeated loops are
  exempt. Forced differential tests still exercise the shorter cases.
  This is a heuristic informed by previous measured dispatcher cost,
  not a verified EE performance threshold.
- Adds native self-tests for PLOT and store/load event ordering and
  [snes-gsu-jit-memory] diagnostic counters.

Host replay comparison to previous JIT (same input, not EE FPS):

| Replay | Previously retired / runs | New retired / runs | Old ops/call | New ops/call |
|--|--:|--:|--:|--:|
| Boot/campaign | 60,376,713 / 15,662,617 | 44,758,682 / 7,024,163 | 3.85 | 6.37 |
| Corneria neutral | 8,483,444 / 2,216,697 | 5,244,453 / 831,362 | 3.83 | 6.31 |
| Corneria movement | 8,290,192 / 2,184,400 | 4,797,193 / 769,837 | 3.80 | 6.23 |

Coverage is intentionally lower: reducing calls with poor amortization
is more important than translating every possible opcode. The final
replay matches 9,900 full-core checkpoints, and exercises 5,620 native
repeat runs in the opening/campaign window (144,940 extra guest ops).
No repeated native loops were selected in the Corneria replay windows;
existing specialized interpreter kernels remain eligible there.

Host unit tests compare both exact total clocks and canonical state:
65,536 randomized cases, 8,192 PLOT cases, 720 RAM/BRA loop cases,
self-modification, cache invalidation and branch-delay-slot tests.
ASan/UBSan and synthetic full-core checkpoints passed; work counters
match across diag1/2 for 1,232,292,839 guest retirements. No actual EE
toolchain is installed locally; native syntax checks used SDK stubs.
CI and hardware/emulator testing are required for performance claims.
