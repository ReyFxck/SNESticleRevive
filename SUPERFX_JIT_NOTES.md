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
