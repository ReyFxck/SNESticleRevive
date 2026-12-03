# PS2 video history and frontend/game presentation separation
## Source history verified from Git

The official v1.1.1 tag resolves to
`4277e609e94076b6910033162d26974b68a5091b` (2026-10-02 21:21 UTC-03).
Release published October 3 UTC. The historical repository and the Aurora
fork were fetched separately; their common ancestor is
`3a13495440fe639d4138b0836d71bc632f76c5bd` (2026-08-13).

| Commit | Date | Relevant change |
| --- | --- | --- |
| `9c5306e` | May 27 | Initial imported gsKit bridge already uses 640x448 FIELD, shared 256x240 logical transform. |
| `6d55a3e` | Jun 19 | Reports cut UI glyphs; changes NEAREST to LINEAR in font path. |
| `a3949fb` | Jun 20 | Adds per-frame clear for horizontal UI band. Shows related visual symptoms predate the Aurora fork, not necessarily the same issue. |
| `1888543` | Jun 20 | Draws UI glyphs with integer 2x scale; `e4a71e8` then adjusts glyph UV. |
| `36febfe` | Aug 2 | Official 1.0.3 test checkpoint, before the August framebuffer change. |
| `1c08213` | Aug 7 | Changes 480i framebuffer from 640x448 to 640x480. |
| `3a13495` | Aug 13 | Common ancestor of Revive 1.1.1 and Aurora. |
| Aurora `95774b6` | Aug 16 | Changes native 240p PCRTC aspect and game blit Y. This is not a 480i-specific fix. |
| Aurora `62c87e1` | Aug 16 | Changes SNES blit Y to 8 (240 logical rows then extend beyond the 240-row UI canvas). |
| Aurora `215d6e7` | Aug 17 | Introduces optional partial gameplay clear and raw GIF drain; Revive currently retains full clear. |
| `25be5e1`, `061ab08` | Sep 21 | 512-dot GS carrier and final texture U range. |
| `db4567a` | Sep 26 | Changes *global* primitive scale and DISPLAY MAGH when entering gameplay, from 640 to 512 source columns. This couples the game and UI. |
| `bd7e506` | Sep 26 | Region/cadence handling and game-only PCRTC widescreen. Region timing retained in the current patch. |
| `4277e60` | Oct 2 | Official 1.1.1 source baseline. |

No historical commit has been proven to introduce the current missing-row
or shaking defect: we cannot visually bisect without a target PS2 run. The
above evidence narrows the actual code changes, including earlier reports
that look similar. Do not attribute a bug to Aurora solely from its date.

## Current change

* Restore the pre-experiment 640x480 GS_FIELD default and original font code.
* Retire experimental mode IDs 4-8; old saved values automatically resolve
  to official mode ID 1, without changing the saved config format.
* Selected output mode still controls the one physical PS2 signal.
  Within it, the UI retains its original full-canvas coordinate transform.
  The game is an independent rectangle; menu/game transitions do not
  rewrite DISPLAY or change the frontend scale.
* Game 16:9 letterboxes within the fixed 4:3 signal. Game overscan and XY
  offsets resize/reposition the game only (including its scanline overlay).
  At default 480i, 224 rows map to 448 physical rows exactly and 239 to 478.
  Scaling a custom viewport can involve fractional resampling.
* Full clear, exact sprite packet, color probe, audio, CPU, HDMA, saves and
  VBlank cadence remain unchanged.
* Restoring a fixed 640-wide display intentionally gives up the old
  exact-512-column PCRTC aperture. This avoids global mode changes at the
  cost of fractional horizontal scaling of the 512-dot carrier.

## Controlled historical comparison

Prefer already-published ELFs with the same NTSC game and comparable video
settings. Use 480i, 4:3, nearest, overscan zero, scanlines off and no save
state from a different core. Record both the HUD and in-game text in the
same scene. Test official 1.0.3 (36febfe) first, then 1.0.4 (b0ceb2d) if
that one is good. Next compare 1.1.0 (5d85cf0) and 1.1.1 (4277e60).
If both sides of a change fail, move the lower boundary further back.
If a historical commit needs building, use a detached Git worktree,
never reset the current main branch:

    git fetch --tags origin
    git worktree add --detach ~/revive-video-history 3a13495

A target SDK/CI is required to compile that checkout. Compare adjacent
candidates by checking out only in the historical worktree. The current
main checkout, audio/saves and recent fixes are not reverted.

## Validation

Host tests: test_screen_blit.sh (12138 independent viewport cases, 32896
black-span packets, 7869 parity cases, 72 screen geometry cases and 59100
sampling checks); test_direct_probe.sh (65536 colors, 256 CLUT indices).
The target ELF and real PS2 visual behavior have not been tested here.
