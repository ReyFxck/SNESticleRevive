# Super FX beam polling and DRAM refresh

Base: 4ff0ba8 (Fix Super FX cache reset and trace boot stalls).

Star Fox US v1.2 log from 2026-12-04:
- All four GSU jobs completed, acknowledged their IRQs, and stopped.
- The remaining IRQ is the S-CPU H/V timer (TIMEUP=$80, NMITIMEN=$31).
- The S-CPU loops at $02:DCC5-$02:DCD0 on SLHV ($2137) and
  OPHCT ($213C), waiting for a specific horizontal beam window.
- INIDISP=$80 indicates deliberately forced blank, not missing GS output.

The earlier Super FX source supplied by @yan00png specifically moves the
40-master-clock DRAM refresh pause from scanline start to around master
clock 538. Its comment identifies Star Fox's beam synchronization loop.
Restore that scheduling behavior for Super FX cartridges only. Preserve
the total scanline budget and HDMA/HBlank landmarks; leave the
non-SuperFX scheduler unchanged until broader timing work is possible.
The pause is an approximation of real hardware: exact refresh phase and
CPU revision are not modeled here.

Reference: https://wiki.superfamicom.org/timing (Clocks & Refresh).

Validation:
- New synthetic ROM fixture (128 start/delay combinations) polls SLHV
  and OPHCT in the accepted H=$5A..$63 window, then writes a success
  marker. Before patch: 22 stalls; after patch: 128/128 completed.
- Both normal and deep-diagnostic ROM Lab builds passed.
- Both MC1 and GSU2 bus/IRQ fixtures passed.
- Ordinary cartridge CPU/HDMA A/B: 160 identical checkpoints.
- ROM Lab self-test passed.

No change to the PPU latch semantics, GSU opcode interpreter, PS2 GS
renderer, audio, or save format. Test commercial Star Fox from cold boot
to confirm that it leaves forced blank and reaches the title screen.
