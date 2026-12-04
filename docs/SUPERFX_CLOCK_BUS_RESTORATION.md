# Super FX clock and bus restoration

Base: 880e316 (Restore stable audio transport and diagnostic timing).
Credit: @yan00png — working Super FX reference provided by the maintainer,
including clock accounting, buffered transfers and synchronized bus ownership.
This is a selective integration, not a rollback to the November 24 tree.

## Scope
- Run GSU work on the SNES master-clock timeline (CLSR slow/fast), preserving
  instruction overshoot and advancing outstanding transfers after STOP.
- Synchronize the GSU before register and shared memory accesses. Restrict
  CPU ROM snooze and RAM ownership traps to Super FX cartridge mappings.
  Keep ordinary S-CPU instruction batching; when GO starts, abort the batch at
  the instruction boundary and synchronize active GSU jobs.
- Separate PBR program RAM decoding (MC1 vs GSU-1/2) from ROMBR data access.
- Restore delayed R14 prefetch, buffered stores, and pixel-cache writeback
  timing; drain writes when the CPU takes ownership of RAM.
- Retain the current fast contiguous code-cache refill, plane packing,
  and CACHE's conditional invalidation when CBR changes.
- Keep CPU/HDMA profiling separate from nested GSU execution.
- No changes to the audio backend, PPU/GS renderer, other expansion chips,
  frontend, CI workflow, or save-state binary format.

## Validation
- tools/superfxtest: 17,960 ALU oracle cases, 1,310,736 cache-byte checks
  across both MC1 and GSU2 maps, 98,304 plane-packing cases, plus instruction,
  cache, timing, pending write, STOP, and MMIO tests.
- tools/romlab self-test: PASS.
- tools/romlab/test_cpu_hdma_raster.py: 160 matching frame checkpoints
  against 880e316 (20 ordinary-cartridge fixtures, 8 frames each).
- tools/romlab/test_superfx_bus.py: synthetic MC1 and GSU2 cartridges
  exercise CPU execution from WRAM, snooze bytes, denied RAM writes,
  STOP polling, buffer drain, and GSU2 low RAM mirror; PASS in both release and
  deep-diagnostic ROM Lab builds.

Commands:
```sh
bash tools/superfxtest/build.sh
tools/superfxtest/gsu_test
bash tools/romlab/build.sh
tools/romlab/romlab self-test
python3 tools/romlab/test_superfx_bus.py tools/romlab/romlab
```

## Hardware follow-up
This is still an instruction-granular timing model, not a cycle-perfect GSU
bus implementation; the GSU-side wait/ownership behavior is not exhaustive.
Host tests cannot establish PS2 frame rate or commercial-game completion.
Test Star Fox/Starwing first, followed by Yoshi's Island, Doom and Stunt
Race FX, including level transitions and scenes with heavy drawing. Capture
the existing diagnostic log with elapsed time, game/scene, FPS and CPU/GSU
breakdown. Test from cold boot, not a state from an earlier GSU build: this
patch deliberately does not extend the save-state layout.
