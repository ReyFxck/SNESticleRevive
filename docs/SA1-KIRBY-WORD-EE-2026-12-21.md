# SA-1: native word polling and EE contention hot paths — 2026-12-21

Base main: `d654242988904b727942090d179424c15cac533d`.
One commercial workload only: Kirby Super Star, cold opening (480 source
frames, four consecutive 120-frame reporting windows, neutral input).
Native EE Diag1 in the strict headless PCSX2 lab, unchanged input,
BIOS, cartridge and emulator settings. No frameskip, overclock, DSP-4,
RF-AUDS2, S-DSP, GSU, PPU or guest-rate change.

## Retained changes

* Recognize 16-bit native-mode BIT absolute/test-and-branch polling in
  private S-CPU WRAM, including the low-bank mirrors. One or two tests
  can share a backward edge. Admit only physical I-RAM or the SA-1
  status/open-bus pair, validated code and live bus mapping. Each
  byte retains its own clock, arbitration event, open-bus value and
  SA-1 synchronization; normal branch/interrupt/overshoot behavior remains.
  Do not infer that an active SA-1 is asleep.
* The native recording S-CPU handles same-page trapped words with a
  single context spill. Both byte callbacks, mapping/speed lookups,
  packed bus events, abort budgets and driven data remain independent.
  Cross-page operands retain the old path. Classify each shared byte
  directly rather than call the generic recorder twice.
* In the dedicated SA-1 native backends retain the invariant line-clock
  base in gp during assembly execution. Restore the ABI global pointer
  before every C call and at exit; rebuild the clock origin on return.
  This eliminates one stack load on each ROM/I-RAM penalty lookup,
  not the timing or contention itself.

## Measured native outcome

Core milliseconds per source frame (EE Count, not host throughput).
The final tested combination is the last column.

| Frame | Main | 16-bit poll | Native clock + timed words |
|---:|---:|---:|---:|
| 120 | 43.149 | 43.168 | 42.326 |
| 240 | 68.849 | 68.725 | 68.066 |
| 360 | 71.562 | 70.891 | 70.340 |
| 480 | 70.038 | 69.530 | 68.938 |
| All 480 | 63.400 | 63.079 | 62.418 |

Combined reduction: 0.982 ms/frame (1.55%). Observed guest presentation
cadence across the four equal-frame windows: 13.558 -> 13.623 FPS
(aggregate, not an arithmetic average of FPS). Worst measured window:
71.562 -> 70.340 ms, 12.09 FPS presented in both builds.
The core-only capacity of the final average is about 16.0 FPS.
The rounded SA-1 share implies about 37.03 ms/frame; its proportion of
core work is still about 59%. The core deadline for 60 Hz is 16.67 ms.
The measured average would need another ~73.3% reduction, not a
few further opcode micro-optimizations.

Sampled CPU/APU state, APU ports, CPU/APU detail, GS pixel counters,
BG cache/depth, video counts, SA-1 sampled registers, IRQ, DMA,
scheduled/executed ticks, slices and conflict ticks match all four
windows, excluding wall times. No bus event drops. Word-poll reads
were 15,892 / 81,356 / 299,380 / 234,142. Audio queue/rate telemetry
varies; this is not a PCM comparison or a claim of corrected audio.

## Rejected experiments

* A guarded native short-instruction executor (register, immediate,
  branch and simple mapped reads) plus a scheduler fast-entry path
  passed 9,504 short native cases (2,982 admitted; zero failures),
  but 63.305 ms/frame was slower than the word-poll-only candidate.
  Neither is enabled or present in this commit.
* The initial trapped-word helper using the generic event recorder
  measured 63.384 ms/frame. Only the final combination with the inline
  recorder and register-resident clock was retained; their individual
  speed contributions were not isolated.
* Exact stable 16-bit SA-1 BIT/branch wait retirement was tried with
  no pending IRQ/timer/math/DMA and no remaining ROM/I-RAM contention,
  leaving positive budget for the normal interpreter. It retired just
  30,660 of 21,440,603 scheduled ticks in the first window (~0.14%),
  and had net regression (64.348 ms/frame). That candidate was removed.
  A broad idle skip would not address the active work in the later
  windows. There are over 1.29 million SA-1 synchronizations per
  heavy 120-frame interval. A substantially wider native execution
  path needs actual hot-region coverage and much cheaper synchronous
  entry/exit; these results do not establish a completed dynarec.

## Validation and limits

* ROM Lab self-test: PASS, including 12 synthetic 16-bit polling fixtures
  (WRAM mirrors, branch phases, changing bytes, IRQ). 480-frame portable
  reference replay with poll paths enabled: no checkpoint divergence.
* Host SA-1 tests: PASS (timer, address mapping, packed bus, preclassified
  events, deferred slices and VBR).
* Native EE cartridge differential: 5,808 cases, zero failures.
* Native EE host recorder: 4,860 cases, zero failures; compares exact event stream, clocks, registers,
  open bus, callback sequence, abort and write results; includes synthetic
  read/write words and a callback which remaps the high-byte page.
* Production Release compiled and booted in the same lab (77 distinct
  screen samples, observed only; no diagnostic FPS claim).
* No full gameplay, physical PS2, full-frame/PCM hash, other commercial
  cartridge or 60 FPS validation. Private ROM, BIOS and lab recordings
  remain outside Git.
