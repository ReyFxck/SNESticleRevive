# SA-1: bounded cached word-poll executor — 2026-12-28

> **Historical record:** the standalone SA-1 synthetic test/benchmark directory (`tools/sa1test`) and its CI steps have been retired at the maintainer's request. Commands and synthetic results below describe past revisions only. Future SA-1 performance work should prioritize matched commercial-game scenes with native PS2 Release/Diag1 ELFs under the headless PCSX2 lab, with physical PS2 confirmation when available. Do not treat synthetic or portable-core timings as PS2 FPS or restore the retired suite.

Baseline `6dce07182047a77aa8d4f6603c5aee5c2b6d67c4`.

The cold opening of Kirby Super Star (neutral input; native EE Diag1 ELF
under strict headless PCSX2) is still dominated by the synchronized
S-CPU/SA-1 bus. Baseline 120-source-frame windows:

| Frame | Core ms/frame | Core-only capacity FPS |
|---:|---:|---:|
|120|38.028|26.2|
|240|51.210|19.5|
|360|57.969|17.2|
|480|55.111|18.1|
|600|59.831|16.7|

Mean first 480: 50.580 ms/frame, 19.77 FPS core-only capacity and
16.60 FPS actual guest presentation cadence. The rounded SA-1
inclusive share is 54–55%, and there were 1.29–1.43 million
advancing syncs in the heavier 120-frame windows. This includes real
contention and the host overhead of tiny slices; the SA-1 share
overlaps the S-CPU share.

The existing cached word-poll scheduler now tries a bounded inline
execution path before entering the general decoder. It retains the
same physical mapping, live I-RAM word, exact per-byte bus penalty,
old-cycle accounting, overshoot, PC, branch, status and open bus.
The 192-unit budget and 96-unit headroom restrict all direct row
accesses. Unrecognized phases, stale mappings, signals, other CPU
modes and longer slices fall back unchanged. No guest time is
discarded and no game-specific address or ROM identity is used.

Validation before native CI:
- 60,000 randomized host differential cases against the previous
  decoder, 41,264 cached admissions and 18,736 fallbacks, zero
  differences; ASan/UBSan (leak checking unavailable in this sandbox)
  also passed.
- Existing SA-1 test suite (timer, packed bus, deferred bus, VBR) passed.
- Native ROM fixture now also tests the short cached kernel and
  requires nonzero admission coverage.
- Portable ROM Lab self-test and 480-frame reference replay passed.
  Portable throughput is not a PS2 performance result.

Native candidate timing is pending CI and paired replay. No claim of
60 FPS, full gameplay or physical hardware validation. No change to
guest clocks, frameskip, DSP-4, RF-AUDS2, PPU, GSU or audio.
Private ROMs/BIOS/logs remain outside Git.

## Paired native result of the short BIT kernel — ad899c8

Identical neutral-input lab configuration and equal source-frame windows:

| Frame | Baseline ms/frame | Cached BIT ms/frame |
|---:|---:|---:|
|120|38.028|38.007|
|240|51.210|49.876|
|360|57.969|56.886|
|480|55.111|53.995|
|600|59.831|58.896|

Mean first 480: 50.580 -> 49.691 ms/frame (-1.76%),
19.77 -> 20.12 FPS core-only capacity; observed guest cadence
16.60 -> 17.08 FPS. All five sampled SA-1 registers, scheduled/executed
ticks, slice counts, word-poll retirement, conflict counts, CPU/SPC state,
GS pixel and video counters match. No dropped bus events. Full CI passed
(run 52373928492). Release and Diag1 artifacts were built.

## Additional native LDA absolute wait

A separate portable instruction census (coverage, not target timing)
counted 16,821,373 SA-1 instructions during the same opening. An
additional 16-bit LDA absolute / BPL wait contributed 1,274,684 loads
and an equal number of branches, ~15.2% of all SA-1 instructions.
This shape was not admitted by the BIT-only decoder.

Admit a single immutable-ROM LDA absolute / BPL, BMI, BEQ or BNE
backward wait, only in native 16-bit accumulator mode, reading a
contiguous physical I-RAM word. Preserve the accumulator, N/Z, V,
branch and open-bus state, every bus byte's contention and exact
overshoot. Retain the existing 192-unit and 96-unit headroom limit;
otherwise the R5900 interpreter executes normally. Never combine a
load with a BIT pair. The native fixture exercises all four branch
conditions, both I-RAM mirrors and phases and multiple clock budgets.
The Release CI job now builds and uploads that synthetic fixture for
independent native replay (no ROM or BIOS included).

Host: 60,000 BIT and 30,000 cold + 30,000 cached LDA comparisons against
an independent instruction-level reference, all passed, including
ASan/UBSan. Native LDA timings and fixture execution are pending.

### Native outcome: LDA experiment rejected

The second revision (`1c0b787`) was tested using the same neutral-input
native lab. Mean first 480 frames: **49.910 ms/frame** and **16.92 FPS**
observed cadence, versus 49.691 ms/frame / 17.08 FPS for `ad899c8`.
Sampled architectural state, conflict counts, slices and clock values
matched; native poll retirement grew by only 115 ticks and nine slices
over the entire comparison. The portable dispatch census dramatically
overestimated the opportunity in the native workload. Native synthetic
word-poll comparison passed 9,800 cases (3,456 load-poll admissions),
and the ROM/native differential passed 5,808 cases with zero failures;
the subsequent host recorder suite did not finish within the observation
limit. The LDA executor and its extra hot-path check were removed.
It is not retained merely because portable tests passed.

## Single pending I-RAM bus event

Instead of the rejected LDA trial, the scheduler now materializes one
pending slow I-RAM access inline when the event prefix, event count and
clock are exact. Empty queues and future events need no general decoder;
all other events continue through the original finalizer. The same
four/five tick occupancy and stronger overlapping penalties are
preserved. This directly addresses the measured native bus-finalization
cost in the tightly synchronized polling workload. No event is dropped
or reordered.

Host differential: 30,000 randomized event streams, including every
intermediate row and finalization index, 127,544 inline admissions and
94,521 fallback calls, no differences. ASan/UBSan passed, as did the
60,000 BIT cases. An independent native test compares finalization of
a slow I-RAM read overlapping a fast event at clocks across the full
row. Native timing of this finalizer is pending the paired replay.

### Native outcome: single-event trial rejected

The matched native replay of `e2f3611` produced 66.652, 101.122 and
99.579 ms/frame for the first three 120-frame windows, compared with
38.007, 49.876 and 56.886 for `ad899c8`. The architectural SA-1
and CPU state matched, but target timing regressed substantially.
The inline finalizer and its experimental tests are removed; the
verified BIT executor and original general finalizer are restored.
The CI synthetic fixture artifact remains available. These performance
figures are EE-cycle measurements in PCSX2, not physical hardware.

A private checkpoint now enables paired native replay in the first
Green Greens stage. Baseline first 480 frames: 51.860 ms/frame core
mean, 15.26 FPS observed guest cadence. Subsequent test results are
reported separately. No private game data, BIOS, or checkpoint is
committed.

## Native paired schedule dispatch follow-up

The paired S-CPU/SA-1 scheduler precomputes the exact cost, fetch horizon
and event count of each admitted host phase once. The read-only inner
loop no longer repeats load/branch cost calculations on each retirement.
The 16-byte phase stride is retained; the packed values and flags fit
their architectural widths. The trace-cache key, per-byte bus events,
IRQ guards and original fallback remain unchanged. The separate native
SA-1 block compiler remains opt-in after its gameplay regression.

Native Release objects from CI runs 52414201068 and 52433319422:
SA1PairedRunNormal fell from 546 to 528 static machine instructions
(with two multiplication instructions removed), Warm from 566 to 544,
and Record from 598 to 584. This is static code-size evidence, not
a measured FPS result.
Evaluate the same Kirby gameplay checkpoint with a native EE ELF before
ascribing any improvement.


## Native block JIT replay — 2026-12-29

Rechecked the opt-in native block compiler on the user-supplied Kirby
Super Star image using the strict headless PCSX2 configuration. Seven
120-source-frame neutral-input windows (frames 120–840), identical ROM,
and the same diagnostic level. No ROM, BIOS, screen capture or private
save/log is included.

| Diag1 configuration | Mean core ms/frame | Mean observed guest cadence (FPS) | Native attempts | Native hits | Guest machine cycles/hit |
|---|---:|---:|---:|---:|---:|
| Main interpreter (`ac817cb`) | 43.031 | 19.838 | 0 | 0 | — |
| Original native blocks (`f7f68d0`) | 45.859 | 19.138 | 2,167,751 | 632,822 | 4.819 |
| Longer-slice admission (`1940735`) | 44.833 | 19.531 | 1,194,978 | 148,324 | 13.588 |

CPU/SPC state, SA-1 register/tick reports, bus conflict/drop counts,
GS pixel reports and video counters matched at all seven sampled
windows, for both native versions. These are sampled states, not a
proof of exhaustive instruction correctness. With a separate normal
input run the original native image also continued producing frames.

The direct JIT's fixed lookup, entry and spill cost outweighed instruction
savings: many short calls retired only a few guest machine cycles. The
opt-in path now attempts native execution only with at least 48 master
clock units remaining, and compiles ordinary leaves of at least three
guest instructions. Shorter work falls back to the existing assembly
dispatcher. This cuts attempts by 44.9% and improves the original native
mean by 2.24%, but remains 4.19% slower than the default interpreter.
It is not enabled in Release or ordinary Diag1.

The separate `diag1-sa1-verify` variant samples native leaves, snapshots
architectural CPU state and cartridge RAM, replays each admitted instruction
through the R5900 interpreter at the original clock, checks state/memory/
conflict counts, and commits only the interpreter result. It samples up to
16 executions per compiled slot and disables a divergent slot. It permits
short leaves for coverage; do not use it to measure performance. The first
five windows produced 1,777 sampled comparisons and zero differences;
the reported architectural states also matched the default at all five
windows. It is still a diagnostic, not proof of all gameplay correctness.

The two isolated CI artifacts can be built with
`bash .github/ci/build-variant.sh diag1-sa1-jit` or
`bash .github/ci/build-variant.sh diag1-sa1-verify`. Normal CI and Release
keep their existing variant set and JIT-disabled defaults.
Native CI runs: 52542005372 (original/verify) and 52542754751 (longer
slices/verify). No change to emulated timing, frameskip, DSP-4 or Super FX.
Next work should target the lookup/admission overhead and longer verified
blocks, rather than adding opcodes or promoting the JIT solely on coverage.


### Native JIT leaf coverage and negative admission — 2026-12-29 (follow-up)

Only real Kirby Super Star native ELF replays were used for this round.
No standalone synthetic test suite was restored. Seven matching
120-source-frame neutral opening windows (120–840), strict PCSX2 configuration:

| Diag1 configuration | Mean core ms/frame | Mean guest cadence | Native attempts | Native hits | Native guest machine cycles |
|---|---:|---:|---:|---:|---:|
| Default interpreter | 43.031 | 19.838 | 0 | 0 | 0 |
| Previous opt-in JIT | 44.833 | 19.531 | 1,194,978 | 148,324 | 2,015,393 |
| Compact cache, binary ADC/SBC, immutable ROM reads | 44.162 | 19.648 | 1,180,156 | 145,150 | 2,095,502 |
| Bounded negative hints | 43.553 | 19.755 | 391,232 | 136,587 | 1,938,162 |
| Wider leaves and register liveness | 43.497 | 19.755 | 390,963 | 147,241 | 2,062,539 |

The last version is 2.98% lower core time than the previous opt-in JIT,
and reductions in unsuccessful lookups bring it within 1.09% of the
interpreter time; it still does not beat the interpreter. No guest
clocks were relaxed. The two CPU state reports, SA-1 bus/clock counters,
pixel and video reports matched all seven sampled reference windows.
The real-game verifier reported zero differences in 2,479 sampled
leaves with compact-cache expansion and another 1,857 with wider
leaves. These are real-workload samples, not exhaustive ISA coverage.

Implementation:
- Densely packed cache metadata, separate aligned executable arena,
  early collision rejection, and a 64-visit negative-PC cooldown.
  A stale negative hint can only select the existing interpreter.
- Binary ADC/SBC with carry/overflow, immutable ROM reads, additional
  direct-page indexed, absolute indexed, and 24-bit long addressing,
  STZ, accumulator shift/rotate, and guarded indexed I-RAM/BW-RAM.
  Decimal, cross-mapping, protected and unsupported operations fall
  back to the original R5900 interpreter.
- Up to ten instructions per leaf, a bounded 512-word slot, and
  register liveness avoids materializing unused guest registers.
- An independent native-back-edge branch (`76f1e4e`, CI 52552429520)
  also matches the opening samples, but identical retired machine
  counts and essentially identical time (43.492 ms/frame) do not
  demonstrate useful loop coverage in this particular workload.
  Its unproven additional path is not promoted to main.

A separate private Green Greens/tutorial checkpoint was used to
exercise normal input. On the neutral replay of that checkpoint,
sampled states after load diverged (wall-time input/load scheduling),
so the observed 32.184 vs 32.420 ms/frame and 29.846 vs 29.564 FPS
measurements for the interpreter versus negative hints are indicative,
not a matched performance claim.

The standalone JIT remains opt-in. The paired S-CPU/SA-1 scheduler
still does most of the work in polling-heavy scenes; native leaves
alone do not remove the paired bus cost. The next measured target is
admission/replay of those paired schedules, not a claim of 60 FPS.
CI runs 52548790476, 52549978975 and 52551599207 built both opt-in
native diagnostic variants successfully. No BIOS, cartridge, save,
screenshots or private logs are committed.
