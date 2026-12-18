# SuperFX cache-range and texture-raster experiments

This round keeps the measured interpreter as the default; the two new
backends are independently opt-in (`SNGSU_FETCH_RANGE`, `SNGSU_TEXTURE_KERNEL`).
The changes do not affect DSP-4, RF-AUDS2, frameskip or the SNES CPU/PPU.

## Native comparison before this round

PCSX2, native PS2 Diag1 ELFs, same Star Fox startup source frames 121–1440,
59,583,592 retired GSU instructions, all 12 CPU/SPC checkpoints identical.
Times are Emotion Engine cycle counts / 294.912 MHz per source frame,
not the PC emulator's wall-clock FPS.

| Backend | Core ms/frame | GSU ms/frame |
| --- | ---: | ---: |
| Restored interpreter / O2 | 26.878 | 13.278 |
| Direct native traces | 27.872 | 14.224 |
| O3 compiler | 27.340 | 13.729 |
| Os compiler | 30.975 | 17.423 |
| Local prefix state | 28.321 | 14.755 |

The direct JIT, alternative optimization levels and local prefix state
are not selected by default. Their build commands remain available.

## Candidates

* A live fetch proof spans a fully valid 512-byte cache, a valid group of
  four lines, or an individual line. Uncached spans are bounded by the
  actual power-of-two mirror and excluded cache interval; CACHE/LJMP
  invalidate the proof. No stale copy of mutable RAM is retained.
* The raster kernel recognizes a cached generic texture-address,
  two-accumulator, GETC, LOOP/PLOT sequence, decodes register operands,
  rejects incompatible prefixes or cache lines, preserves the ROM
  latency and pixel writes, and leaves partial or final iterations to
  the reference decoder. It is not keyed to a game or guest address.
  Deep diagnostics keep the reference opcode implementation.
* Run `bash tools/superfxtest/test_raster_variants.sh`: default/range/
  texture/both, diagnostic levels 0/1/2, deterministic architectural
  state hashes, including 2,430 fetch boundary cases and 8,640 raster
  cases (two snapshots each). All 12 combinations matched locally.
* Private host-core replay: both candidates matched the default across
  8,700 frames with scripted input and 1,200 frames starting from a
  gameplay checkpoint. The raster backend executed 1,756,130 guest
  instructions in 28,162 entries in the latter run. Timings from this
  portable execution are not PS2 performance measurements.

Native variants: `diag1-gsu-range` and `diag1-gsu-texture`.
No commercial ROM, BIOS, save state or screenshot is included.

## Native candidate results, startup

Measured against the restored interpreter on 1,320 source frames.
Both retain 59,583,592 retired instructions and all 12 CPU/SPC checkpoints.

| Backend | Core ms/frame | GSU ms/frame |
| --- | ---: | ---: |
| Range | 27.275 | 13.640 |
| Texture | 26.888 | 13.301 |

The range candidate is slower on this workload; the texture kernel did
not execute in the startup window. Neither is promoted on this evidence.
The earlier result that appeared to be gameplay was actually startup:
the frontend explicitly refused SuperFX snapshots. Do not interpret
that as an in-stage EE measurement.

## SuperFX checkpoint support

The GSU now has a fixed 1 KiB versioned snapshot in the unused end of the
existing 256 KiB SRAM snapshot. Register state, status/ALT/operand latches,
cache and valid-bit mask, prefetch byte and cost, RGB indices and pixel
cache, buffered ROM/RAM events and clock debt are captured. Host
addresses, JIT code and diagnostics are not persisted. The existing
SnesStateT size and non-SuperFX state layout are unchanged. Live SRAM
is restored without copying the reserved bytes; if addressable cartridge
RAM would overlap the slot, the frontend refuses the save. Older
SuperFX checkpoints without the marker are rejected rather than resumed
with a reset coprocessor.

Restoration revokes S-CPU borrowed cartridge pages and rebuilds GSU
program-bank bindings, then refreshes the shared IRQ line. Snapshot
tests cover 512 cases and 4,608 continued master-clock slices, including
pixel and bus events and invalid marker rejection. All 12 A/B variants
passed. ROM Lab self-test passed. Tales of Phantasia and EarthBound
600-frame host comparisons were unchanged.

Private Star Fox checkpoint at frame 7500, 1,200 neutral resumed frames
vs uninterrupted execution: CPU, SPC, IO, DMA, PPU, SRAM, video and
all other reported non-timing fields except the DSP/whole-state hash
match. The legacy audio snapshot omits some DSP mixer transients;
DSP and whole-state hashes differed for 42 frames and then matched
exactly. Audio serialization was not modified in this GSU-only round.
The checkpoint must still be verified on the native PS2 build.

## Measured texture promotion and streamed ROM copy candidate

After adding GSU snapshots, the native PS2 laboratory loaded the same
private Corneria checkpoint in two builds. All 16 observed CPU/SPC
checkpoints and retired counts match; input was neutral after loading the
same snapshot. Exclude the first two reporting windows because they
include boot and the state-load transition.

| Native source window | Reference core/GSU ms | Texture core/GSU ms | Retired in both |
| --- | ---: | ---: | ---: |
| 241–600 (texture-active) | 31.040 / 16.635 | 30.062 / 15.586 | 19,402,770 |
| 241–1200 | 30.643 / 15.712 | 30.317 / 15.338 | 47,660,984 |
| 241–1920 | 30.704 / 15.490 | 30.534 / 15.287 | 81,116,952 |

The targeted window improves GSU time by 6.30%, whole core by 3.15%;
the wider window has smaller gains as the loop becomes inactive. Startup
was essentially unchanged (+0.023 ms GSU). Texture is now the default
interpreter option; `diag1-gsu-texture-ref` disables it for A/B.
The wider fetch range remains optional and is not built automatically.

Another independent candidate (`SNGSU_ROM_COPY_KERNEL=1`,
`diag1-gsu-copy`) recognizes a live cached GETB/GETBH word stream with
R14 increments/decrements, STW, pointer increments and LOOP. Reads and
stores retain each pending-bus event and the last byte latch. It admits
only complete taken iterations and conservatively bounds wait clocks;
the reference handles short slices, terminal iterations or other forms.
No ROM identities or addresses are embedded.

8,640 additional ROM copy edge cases (17,280 snapshots), including bus
aliasing, clock selects, invalid cache lines and pointer wrap, passed.
All 18 diagnostic/backend test combinations matched. The default
texture build and texture+copy build both matched the serialized
reference across 8,700 boot-to-gameplay frames and 1,200 resumed
gameplay frames in ROM Lab. The ROM-copy candidate still needs a
native EE measurement before promotion.

## Conditional edge-loop candidate and exact native source windows

A measured three-accumulator geometry loop has a conditional branch after
the first add, two more add pairs, and a LOOP/INC delay slot.
`SNGSU_EDGE_KERNEL=1` recognizes this generic opcode family from live
cache, with decoded registers, all ten conditional branches and signed
displacement. It refuses pending bus events and other forms. Taken side
exits publish the prefetched WITH delay slot and exact target to the
normal decoder. The final not-taken LOOP and short budgets also remain
with the interpreter. 9,600 randomized side-exit cases (19,200 snapshots)
and 24 diagnostic/backend combinations match the reference. The private
8,700-frame boot-to-gameplay replay plus 1,200 resumed frames match
every non-timing field. The candidate is opt-in pending native results.

The first native ROM-copy benchmark had different input-trigger timing
on the two workers, so its diagnostic windows contained different source
frames. Its times must not be used as a valid A/B. A successful SuperFX
snapshot load now resets the diagnostic window only, records
`[snes-gsu-checkpoint] loaded-frame=...` and includes `source-end` on
each GSU motion report. The source-frame comparison rejects unequal
CPU/SPC checkpoints, retired counts, direction-held counts and nonaligned
windows. The reset and logging are absent from Release. This is a
measurement fix, not a change to guest timing or behavior.

## Source-aligned native gameplay results

CI run 50334454237 (ee9bac6) was built and tested using the same
private Corneria checkpoint, source frames 7501–8700, neutral input.
All four candidates and the default compare 58,631,938 GSU instructions,
ten CPU/SPC checkpoints and identical direction-held counts. Times are
EE Count ticks converted to milliseconds per source frame, not output
FPS or wall-clock PCSX2 performance.

| Backend | Core ms/frame | GSU ms/frame | GSU vs default |
| --- | ---: | ---: | ---: |
| Texture disabled | 30.658 | 15.557 | +2.10% |
| Default (texture enabled) | 30.343 | 15.237 | reference |
| Streamed ROM copy | 30.772 | 15.653 | +2.73% |
| Conditional edge loop | 30.950 | 15.842 | +3.97% |
| Existing native JIT | 31.701 | 16.603 | +8.96% |

The first 360 frames are more texture-intensive: 16.737 -> 15.629 ms
GSU (-6.62%), 31.081 -> 30.011 ms core. Keep texture enabled. ROM copy
and edge kernels remain optional (their exact source-aligned performance
does not justify promotion); their build variants remain available on
demand rather than rebuilding them automatically in every push.

The native JIT executed 4,597,138 instructions (7.84% coverage) in 340,402
native entries, compiled 263 blocks and made 1,545,951 dispatch probes.
The EE user's manual, section 1.1 (features of the EE Core), specifies
a 16 KiB two-way instruction cache. Actual native disassembly from the
same CI run shows RunActiveCycles at 11,684 bytes without JIT and 16,020
bytes with JIT, excluding called functions and generated code. Static
size does not measure cache misses, but motivates testing a smaller
interpreter/dispatcher boundary.

The new opt-in SNGSU_JIT_COMPACT_DISPATCH variant makes the native
admission/execution dispatcher out-of-line rather than always inlining
it into the interpreter. No guest operations, validation, scheduling,
or timing semantics are changed. CI builds diag1-jit-compact separately.
This is an experiment, not a claim of an I-cache speedup.

The native comparator now automatically reports JIT coverage, probes,
non-GSU cost, core-only frame capacity and the remaining GSU budget at
60 Hz. At the measured 30.343 ms/frame, GSU accounts for 15.237 ms
(50.22% of core time); the other core work is 15.106 ms. If the rest
stayed constant, a 16.667 ms core deadline would permit only 1.561 ms
of GSU cost, i.e. a reduction of 89.76%. This is why marginal kernel
changes and a low-coverage JIT alone do not solve Star Fox.

The packed Release was also booted in the native PCSX2 laboratory and
observed progressing through Corneria after checkpoint load without
debug instrumentation. This is a visual smoke test, not a cycle
measurement. No physical PS2 measurements or complete-game validation.

Compact dispatch tests: all eight emitter configurations (normal/forced
admission across the original three trace modes plus compact) passed.
ROM Lab self-test, 8,700 boot-to-gameplay and 1,200 checkpoint-resumed
frame comparisons passed, as did laboratory parser and build-flag tests.
Native compact measurement remains pending.

## Compact and slice-only JIT experiments

Native A/B for 4c2616b, same 1,200 source frames and 58,631,938 retired
instructions: normal interpreter 30.361 / 15.237 ms core/GSU; compact JIT
31.535 / 16.417 ms. Compared with the previous normal JIT (16.603 ms
GSU on the same workload), compact reduces GSU time by 1.12%; it is
still 7.74% slower than the interpreter. Its RunActiveCycles symbol is
12,592 bytes (21.40% smaller than the inlined JIT), and the isolated
dispatcher is 2,880 bytes. Coverage is 7.83% with 1,545,850 probes.
Default stays interpreter.

A separate deep diagnostic replay of the same checkpoint found the
dominant sampled opcode classes were ALU, other/prefix, flow and
RAM-form. Stage scopes include nested calls and instrumentation cost:
they are useful for ranking work, not an additive time breakdown.
Existing store and PLOT loops were the dominant sampled trace families.

The next opt-in variant combines compact dispatch with
SNGSU_JIT_SLICE_ONLY. Native blocks can be attempted at the scheduler
slice entrance and following successful native blocks, but the
interpreter does not re-enter native dispatch when it reaches a branch.
After a native miss, it completes the remaining slice with the ordinary
decoder. All native guards and exact guest clock accounting are
unchanged. This directly tests the cost of speculative branch-site
admission separately from the code generator; it is not enabled by
default and native performance is pending.

All ten emitter configurations, including forced and normal slice-only
admission, passed. ROM Lab self-test and 8,700 boot-to-gameplay /
1,200 resumed frame comparisons passed.

Native slice-only A/B, f868c02, source frames 7501–8700, again
58,631,938 retired instructions and ten matching CPU/SPC checkpoints:

| Backend | Core ms/frame | GSU ms/frame | JIT coverage | Probes |
| --- | ---: | ---: | ---: | ---: |
| Interpreter | 30.377 | 15.237 | 0% | 0 |
| Compact + slice-only | 31.352 | 16.243 | 1.90% | 1,155,787 |

The slice-only variant improves on the existing JIT but still costs
6.60% more GSU time than the interpreter. Its 100,162 native entries
retired 1,113,221 instructions, i.e. reduced coverage rather than achieving
a cheaper broad translation. Keep both experimental JIT modes disabled by
default. A further portable 1,200-frame checkpoint replay with repeated
direction changes also matches all non-timing fields. No physical PS2
measurement is implied.

The three aligned interpreter runs agree on GSU time within 0.001 ms
(15.2371–15.2374); these results are repeatable in this PCSX2 workload.
The remaining work is broad compiled-region coverage/low-overhead
entry, not further unconditional admission of short native leaves. An
EE cycle budget of roughly 1.5 ms for the GSU would require around a
90% reduction, assuming unchanged non-GSU core cost. No claim of 60 FPS
or completion.

The f868c02 packed Release also passed the private Corneria visual smoke
test in headless PCSX2 (205 distinct screen samples in the observation
run); no cycle or FPS claims are derived from the screen samples.

### Timed ROM regions (experimental)

The existing native leaf ended whenever it wrote R14 and admitted
GETB/GETC only with a valid, completed ROM latch. A separate opt-in
`SNGSU_JIT_ROM_REGION=1` compiler now models the timed ROM request
within cached, register-only regions. It may continue through several
R14 writes, complete outstanding reads at their exact clock boundary,
and account for residual GETB/GETC waits. The EE leaf directly reads the
validated current ROM bank using its runtime base and mirror mask and
publishes the final pending address, bank, latch and delay. No RAM,
PLOT, changing ROMBR, uncached fetch, dynamic repeat, or linked-IR
region is admitted by this extension; unsupported cases fall back.
The cache key and hot-path guard include the incoming ROM delay.
Existing ordinary JIT leaves are retained whenever the new region does
not increase coverage. Release and Diag1 still use the interpreter.

Twelve host JIT configurations passed, including forced compilation
(1,248 timed regions, 26,208 guest instructions) and ordinary admission
(400 regions, 8,400 instructions) in the dedicated differential test.
The tests vary ROM bank, speed, incoming request, latch validity,
register wrap, POR, and multiplication mode; guest registers, flags,
timed events, RAM, ROM and exact consumed clocks are compared to
single-op execution. The portable full boot-to-gameplay 8,700-frame
replay, checkpoint 1,200-frame replay, and directional 1,200-frame replay
all matched the reference's non-timing state, and ROM Lab self-test passed.

CI emits a separate `diag1-jit-rom-region` artifact with the compact
dispatcher. The measured-unprofitable slice/compact matrix artifacts
remain manually buildable. No EE performance result is inferred from
the portable tests.

Native A/B, CI 50388896441 (5478bc4), same 1,200 Corneria source
frames 7501–8700, 58,631,938 retired instructions and ten matching
CPU/SPC checkpoints:

| Backend | Core ms/frame | GSU ms/frame | JIT coverage |
| --- | ---: | ---: | ---: |
| Interpreter | 30.377 | 15.237 | 0% |
| Compact JIT (previous experiment) | 31.535 | 16.417 | 7.83% |
| Compact + timed ROM regions | 31.473 | 16.358 | 9.09% |

The new regions retired 784,359 instructions in 48,700 entries (1.34%
of all GSU instructions). Overall there were 1,575,459 probes. GSU
time improves 0.36% relative to compact JIT, but remains 7.35% worse
than the default interpreter. Do not promote it.

### Wider immutable ROM regions and admission fix

Extend the managed ROM plan to uncached program fetches only when the
existing immutable program-ROM mapping guard succeeds. It still
refuses program RAM outside the cache, every RAM/PLOT opcode and
changing data ROM banks. Because each internal R14 write replaces the
pending address, a completion can read the live mapped R14 and the
architectural pending address/bank need only be written once on
exit. ROM-valid publication is likewise deferred until leaf exit.
The timed latch byte itself remains available to subsequent GETB/GETC.

The first wider-region differential run exposed an admission bug:
a short R14-ending leaf could pass the ordinary 7-op threshold but be
replaced by a slightly longer ROM region that failed the 10-op
threshold. The compiler now first checks that a candidate region can
actually be admitted. Ordinary leaves also share their original entry
contract across managed ROM delays; only managed leaves require matching
delay/eligibility bits. The original coverage assertions remain intact.

All twelve host configurations passed including 2,496 forced managed
regions (51,296 instructions), 800 normal managed regions (16,331
instructions) and all preceding terminal-R14 coverage tests. The entire
portable replay suite (8,700 + 1,200 + 1,200 frames) and self-test pass.
Native EE performance for the wider variant is pending.

Wider ROM-region native A/B, CI 50390168023 (f221f4e), exact same
1,200 source frames and 58,631,938 instructions, all ten CPU/SPC
checkpoints matched:

| Backend | Core ms/frame | GSU ms/frame | JIT coverage |
| --- | ---: | ---: | ---: |
| Interpreter | 30.377 | 15.237 | 0% |
| Cached ROM region | 31.473 | 16.358 | 9.09% |
| Wider ROM region | 31.446 | 16.344 | 9.25% |

Managed ROM regions now retire 873,897 instructions in 56,265 entries
(1.49%), not the 3.02% observed on the portable model. A small reduction
in the overhead of a slower experimental backend is not a meaningful
speedup to the default interpreter. Keep it optional.

### Register-resident prefetch PC (interpreter experiment)

The continuous decoder currently fetches and increments the architectural
R15 from memory for every instruction. `SNGSU_LOCAL_PC=1` retains
the live 16-bit prefetch PC in a host scalar across the decoder slice,
including resolved branches and writes to R15. Every register operand
that can name R15 reads the local PC; operand fetch helpers explicitly
publish/reload it, as do exact kernels, watchdog and exits. No serialized
state, guest cycles, cache validity or bus timing change. Deep profiling
continues to use the reference implementation.

Three diagnostic levels passed exact differential hashes (including
32,768 opcode/prefix/clock/revision fixtures, 56,320 operand-edge cases,
165,888 pair-edge cases, and 5,760 mid-slice kernel cases). ROM Lab
self-test and all 11,100 replayed Star Fox source frames matched the
reference. CI builds the extra interpreter backend separately as
`diag1-gsu-local-pc`; the previous ordinary JIT remains manually
buildable. Default Release and Diag1 are unchanged until measuring
the native EE result.
