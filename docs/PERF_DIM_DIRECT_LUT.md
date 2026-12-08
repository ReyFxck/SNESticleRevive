# Normal-resolution brightness and vehicle diagnostic follow-up

The post-rollback diag1 log records 39,960 frames of Top Gear 3000.
For the 56 active-race windows at frames 4680–11640 (DSP4 transfers
>100k, Mode 1 >20k lines), median estimated core capacity is 65.6 FPS
and median presentation cadence is 59.44 FPS; 393 late presentations
and 56 frames exceeding 105% core budget. Earlier logs were not
controlled input replays; see PERF_MODE1_EARLY_CACHE.md.

The user reports half-rate bursts on large sprites and fade transitions.
The log shows 31 windows with visible dim lines (intensity minus black);
at frame 3000, 9856 visible dim lines, 5452 average GS copy/composition
ticks per line and 28 slow core frames. By comparison, many fully
direct racing windows are near 2100 ticks/line. The log also includes
bright scenes with high math/composition cost, and sprite processing
is not the sole bottleneck. The completed log has 1069 late presentations.

The previous normal-resolution identity-math shortcut required brightness
15, even though brightness is independent of identity color math.
For unclipped normal-resolution lines whose effective math is proven
identity, use the existing direct indexed expansion with a dim LUT.
No change to color calibration, clipping, additive/subtractive nonidentity
math, forced blank, raster scheduling, sprite limits or hires. The LUT is
1 KiB in EE RAM (not scratchpad), built for the active dim brightness
after two observations, updated per changed CGRAM index, and invalidated
on full palette refresh and Begin. First/unstable brightness observations
use the existing lazy dim path. Full-brightness direct path uses the
existing scratchpad LUT. [snes-gs] dim-direct-lines counts actual LUT lines.
Host direct-probe tests compare all dim levels, both carrier formats,
identity math, live CGRAM updates and scalar reference (3840 lines).
They do not measure EE hardware performance.

The user's hill occlusion issue appears improved, but they report
invisible player vehicles on later ramps and distant opponents still
flickering. This log contains 1606 raised vehicle clip limits, 64578
DSP4 sprite-budget rejections, and 32109 entries hidden by clipping.
These are entry counts, not frames or unique vehicles; they do not
prove which car was affected. PPU line counters separately show
range/time totals 32719/1054 (not unique frames).
Keep the confirmed hill correction; diagnose without skipping sprites
or changing hardware limits. [snes-dsp4-sprites] adds extra-hidden
(entries now clipped that were within the previous view clip),
extra-mask (visible candidates whose mask position was changed
or introduced), and oam-overflow (emit beyond 128 high-table slots).
All three are diagnostic-only, absent from release; no gameplay
behavior or serialized state changed. The next target replay must
identify whether the jump disappears alongside extra-hidden/extra-mask
or budget/OAM saturation.
