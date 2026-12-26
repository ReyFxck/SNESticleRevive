# Ordinary-cartridge CPU and GS submission (2026-12-26)

This round targets the real-console report of SMW dropping to 30–33 FPS,
particularly while scrolling amongst sprites. The host replay identifies
frequent work, not the real-console cause or a console frame-time measurement.

* Plain R5900 65C816 entry maps the architectural PC directly and uses the
  common mapped opcode dispatch. Only cursor invalidations/page crossings
  normalize the cached PC. Trapped program reads retain the canonical callback,
  open bus and cycle accounting. Other CPU variants are unchanged.
* Plain DEX/DEY/INX/INY update the masked index directly, preserving N/Z
  at 8/16-bit width, and remove one instruction per dispatch.
* GS blend End retains the raw GIF wait, builder resume and texture-cache
  invalidate. MainLoopRender already restores the draw state in gsKit before
  drawing. Remove the duplicate three-register raw list submitted after the
  frontend queue, saving a nonempty FIFO submission when no other raw work
  is queued. No less frequent rendering, altered VSync or frameskip.
* Extend the linked PS2 CPU differential fixtures with trapped program
  entry/exit, mapped-to-trap transitions, index wrapping, and instruction
  trace lengths for single NOP entry. Exercise the empty FIFO builder handoff
  in the host GIF test.

## Evidence

The private 450-frame SMW scrolling replay (starting with the same checkpoint,
same inputs, early BG bypass disabled for the census) counted 2,497,605
actual main-CPU interpreter opcode dispatches, 140,740 positive-budget
entries into a mapped page, zero trap or empty entries, and:

| Opcode | Dispatches |
| --- | ---: |
| DEX | 51,906 |
| DEY | 42,587 |
| INX | 24,284 |
| INY | 43,143 |
| Total | 161,920 |

Static R5900 source path accounting: each mapped entry avoids approximately
11 instructions, and each of these index operations avoids one instruction.
Applying these counts to the portable replay yields approximately 3,800 fewer
host instruction executions per frame; this is a projection, not a retired-EE
measurement. No ROM, save state, input recording, BIOS or private trace is
included in the repository.

Local portable self-test and host video/cache tests passed; 2,340 full-replay
checkpoints and 450 scrolling-replay checkpoints matched the prior reference
exactly. The new native assembly and GS changes are not executed by the portable
replay; the linked native CPU differential suite must run in CI. A PS2 or a
configured PCSX2 native lab is still required for real frame timing and visual
confirmation. No FPS improvement on hardware is claimed.
