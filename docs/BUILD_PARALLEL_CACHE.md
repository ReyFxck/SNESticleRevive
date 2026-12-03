# Faster builds without changing emulator optimization

## Main Builds CI
The three variants run as a three-entry matrix on separate runners. Host
regressions are an independent job; no test was removed. Release still performs
all three native ELF verification scripts before packing. Artifact names and
filenames are unchanged. A failed sibling does not cancel other builds.
Actual concurrency is subject to GitHub runner availability/account limits.

Each variant uses build/ci-<variant> for its own .o/.d files. The SDK/packer
cache remains in place. The compiler cache is separately restored per variant
from prior commits and saved under the new commit. Compiler identity is
content-checked; flags and header dependencies are checked by ccache. No
unsafe cache sloppiness is enabled. A cold cache will not accelerate the first
compilation, and SDK setup can still take time.

C/C++ optimization flags are unchanged (including the native mixer -O1).
Only mainloop_init.cpp and mainloop_menu_runtime.cpp receive the changing
banner timestamp/version macros; the other 219 translation units no longer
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
