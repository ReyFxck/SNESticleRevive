# 65C816 addressing and return accuracy

Cumulative source overlay with the CPU raster/HDMA changes documented in
[CPU_HDMA_EXECUTION.md](CPU_HDMA_EXECUTION.md). No renderer, audio, VU, ABI,
or save-state changes are added by this update.

## Three correctness fixes

- **RTL ($6B)**: the stack supplies PC and program bank. Increment the
  16-bit PC independently, so returning from $7E:FFFF continues at $7E:0000
  rather than $7F:0000. Applies in native and emulation mode.
- **(dp,X)**: the high byte of the indirect word wraps within the effective
  page in emulation mode, including nonzero DL. For example, D=$011A,
  X=$EE, operand=$F7 reads the low byte at $02FF and high byte at $0200.
  Native mode still wraps the pointer within bank zero. Other direct-page
  addressing modes are unchanged. The ordinary MIPS path uses the existing
  word reader; only pointers ending in $FF need the new boundary path.
  The unusual bank-overflow case for nonaligned D is not covered by this
  suite; the existing bank-zero low-address rule is retained.
- **JSR (abs,X) ($FC)**: use the existing raw 16-bit stack push; when E=1
  restore page $01 only after the two-byte transfer. With S=$0100 the two
  stores go to $0100 and $00FF, and S ends at $01FE. Ordinary JSR ($20)
  is unchanged. Instruction-cycle totals and existing bus ordering are
  preserved; this does not implement cycle-by-cycle bus sequencing.

Both C and MIPS opcode tables are updated; the MIPS change applies to
the plain and SA-1 interpreter images. The linked PS2 ELF checker adds
independent boundary inputs for all eight (dp,X) opcodes, RTL and JSR
on both assembly variants. The host CPU test has 35 new state and cycle
assertion cases with independent expectations.

## Measured portable results

Gilyon SNES Tests v1.4 (MIT):
https://github.com/gilyon/snes-tests/releases/tag/v1.4

| Suite | Original source | Corrected portable core |
|---|---|---|
| Basic | stalled at $02F7 (RTL) | Success, $0452, 1107/1107 |
| Full | Failed at $0024 ((dp,X)) | Success, $0649, 1610/1610 |

After the pointer correction Full exposed $0277 (indexed-indirect JSR).
After that correction the ROM completed. Each corrected suite replayed
600 frames exactly. The ROM Lab stall heuristic may flag the terminal
success loop; the test runner requires the final test ID and explicit
VRAM Success text, not a guessed PC or the stall heuristic.

Additional checks: CPU host regressions (including the 35 new cases),
ROM Lab self-test, SA-1 host tests, HDMA hardware-accuracy tests (568
mode/direction/address cases, 18 channel arbitration cases), and 80
matching nonconflicting raster/HDMA A/B checkpoints all pass.

## Repeat locally or in CI

```sh
bash tools/cputest/build.sh
tools/cputest/cpu_test </dev/null
bash tools/romlab/build.sh
python3 tools/romlab/test_gilyon_cpu.py
```

The runner downloads the pinned v1.4 MIT release, verifies the archive,
raw ROM and normalized ROM SHA-256 digests, replaces only the LoROM
checksum/complement placeholder and reads the real host state layout.
No ROM binary is bundled or checked into the project. Use
`--rom-dir DIR` for offline execution with prepared, hash-verified ROMs.
The runner is also called by the existing GitHub Actions workflow.

The native MIPS linked checker is already invoked by the release CI:
```sh
python3 tools/cputest/check_ps2_cpu.py build/SNESticle.elf
```

The PS2 toolchain was unavailable in the patch-generation environment,
so native compilation/linked execution and actual PS2 game tests remain
to be validated. Passing this Gilyon suite tests instruction results,
not cycle-accurate bus timing, hardware interrupts, DMA/HDMA timing,
or FPS. No hardware performance results are claimed.

## References

- https://github.com/gilyon/snes-tests/tree/main/cputest
- https://sneslab.net/wiki/Program_Counter
- https://github.com/ares-emulator/ares/issues/2606 (unresolved
  bank-overflow edge beyond the Gilyon suite)
