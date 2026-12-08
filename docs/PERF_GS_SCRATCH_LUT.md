# GS palette scratchpad follow-up (2026-12-08)

## Evidence
Top Gear 3000 diag1, 9,960 frames: 502 late cadence intervals, 498 with
work already over budget. At f=9960, the GS CPU conversion/staging cost
was 57,858,013 EE Count ticks / 120 frames = ~482,150 ticks/frame
(10.5% of the 4,601,317 core average). All 26,880 lines in that window
used direct-main output. Earlier mixed intro windows reached ~4,369
ticks/line. This is CPU palette conversion/staging, not GIF DMA wait
(which was 17 ticks per sync in that race window). Inclusive component
times overlap, and this is not a predicted FPS gain.

The two hot lookup tables previously took 2 KiB of EE RAM (25% of the
8 KiB D-cache), competing with background, tile, object and CPU state.
Keep the same entries in otherwise unused scratchpad RAM:

| Scratchpad offset | Owner during rendering |
| --- | --- |
| 0–5567 | Render info (size observed in prior diag1) |
| 5568–6143 | Reserved / padding |
| 6144–7167 | 256 raw-carrier palette words |
| 7168–8191 | 256 packed color-math words |
| 8192–11263 | Three existing GIF staging rows |
| 11264–15871 | Existing plane and flip lookup tables |
| 15872–16383 | Reserved |

Static assertions prevent overlap even if the renderer struct grows.
The tables are rebuilt after Begin and after a complete palette change.
A live CGRAM write refreshes the corresponding native-index entries and
fixed-effect cache binding, including the CSM1 bit permutation. End
invalidates readiness; the SPC mixer can reuse temporary scratchpad
only after EndRender. Audio transport servicing during rendering does
not run the SPC mixer. No GIF chain, carrier format, blend algorithm,
SNES state, raster timing or audio timing is changed. The fixed-effect
cache itself remains in EE RAM.

## Validation and A/B
- Host direct probe: both carrier formats; 128 simulated frame boundaries
  with poisoned lookup storage, 4,096 incremental palette changes,
  direct/fixed color math against scalar output and guard checks.
- Existing PPU hot-path suite: BG/OBJ/VRAM/Mode 7/HDMA equivalence passes.
- Compile the normal PS2 ELF and optionally compare a separate build
  with `SNES_GS_SCRATCH_LUT=0` (EE RAM lookup tables).
- The new `[snes-gs-layout]` suffix reports `scratch-lut=1 lut=70001800`.
  Compare `[snes-gs]` avgcyc copy / ticks-sync/copy/kick, `[snes-render]`
  blend, core budget and cadence on the same scenes with the same build
  variant, region, track and settings. Check colors/fades and audio
  separately. Target timings and actual FPS improvement are not yet known.
