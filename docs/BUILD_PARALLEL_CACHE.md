# Faster builds without changing emulator optimization

## Main Builds CI
The seven variants run as a matrix on independent runners (up to four at a
time). Host
regressions are an independent job; no test was removed. Release still performs
all three native ELF verification scripts before packing. Artifact names and
filenames are unchanged. A failed sibling does not cancel other builds.
Actual concurrency is subject to GitHub runner availability/account limits.

Each variant uses build/ci-<variant> for its own .o/.d files. The CI restores
an additional object snapshot from the preceding commit, independently for
each variant. The snapshot contains only C/C++ .o/.d pairs plus a manifest;
no packed ELF, ROM or BIOS. Before reusing any object, the build generates
the current compile-mode stamp with the exact variant flags. The cache
checks that stamp, build rules, SDK/compiler bytes, source inventory, and
the contents of every prerequisite in the object's GCC dependency rule.
Verified objects receive fresh mtimes, so a fresh checkout does not trigger
unnecessary compiler calls. Changes to a source or header invalidate its
dependent objects; changes to build flags, toolchain, or build rules cause
a full rebuild. New/removed tracked source files also conservatively
invalidate the snapshot because they can change header lookup.

Generated inputs, assembler sources, and the two timestamped banner
objects are deliberately rebuilt. Linking, stripping, CPU/echo/voice
verification and ELF packing still run as before. The log distinguishes
restored objects from actual compiler calls.

The SDK/packer
cache remains in place. The compiler cache is separately restored per variant
from prior commits and saved under the new commit. Compiler identity is
content-checked; flags and header dependencies are checked by ccache. No
unsafe cache sloppiness is enabled. A cold cache will not accelerate the first
compilation, and SDK setup can still take time.

C/C++ optimization flags are unchanged (including the native mixer -O1).
Only mainloop_init.cpp and mainloop_menu_runtime.cpp receive the changing
banner timestamp/version macros; the other translation units no longer
receive them, which permits cache reuse on later pushes. Local incremental
builds keep their original build timestamp until the banner TU is rebuilt.
The config marker includes actual flags, includes, source list and tool paths.
Each variant uses independent objects and diagnostics flags.

## Jobs
Plain make fast/iso selects up to four workers; make -jN inherits GNU make's
jobserver instead of resetting it. make JOBS=N also works. The optional
LOAD_LIMIT=N is disabled by default; a low system-load threshold could throttle
workers even when CPU time was available. make serial still selects one.
CI_BUILD_JOBS can be set as a repository Actions variable (positive integer);
otherwise the CI script uses min(nproc, 4). More workers can consume more
memory, especially when the MesenCE MapperFactory.cpp is compiling.

## Measuring
The build log reports effective job count, compile/link/strip time, native
verification duration, pack time, ccache hit/miss counts and the ten slowest
translation units. Compiler logs have unique relative paths to avoid races
when sources have the same basename. The ROM Lab portable build also supports
ROMLAB_JOBS=N and checks each compiler exit status before linking.

Local verification: actual Makefile recipes against a mock cross-compiler
showed inherited -j3 and JOBS=3 overlap, JOBS=1 serial mode, unchanged rebuild
with zero compiler calls, and safe rebuild when diagnostics change. Native PS2
toolchain and ccache are not available in the local test environment: CI must
validate the full cross-compile/cache path. ROM Lab serial and parallel native
host builds both succeeded and matched 160 frame checkpoints. One local timing
sample: 12.29s serial, 7.25s with four workers (not a PS2 CI prediction).

## Cross-check on the real EE compiler (2026-12-21)

A local Diag1 build using PS2DEV/GCC and eight workers, with ccache disabled,
produced an actual packed MIPS ELF. Between runs the whole build directory was
removed and tracked source mtimes refreshed to simulate a clean CI checkout.

| Case | Restored objects | Compiled objects | Compile/link/strip |
| --- | ---: | ---: | ---: |
| Cold | 0 | 225 | 22 s |
| Identical fresh checkout | 214 | 11 | 3 s |
| Fresh checkout, one SA-1 source changed | 213 | 12 | 3 s |

These are local toolchain timings, not a promise of hosted GitHub Actions
wall-clock time. The snapshot occupied 9.6 MiB before compression. The
separate nine-case cache regression test covers source/header changes,
configuration and toolchain changes, new headers, damaged objects and
dependency files, and byte-for-byte agreement with a clean fixture build.
