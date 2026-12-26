# Credits artwork

The following original PNGs were supplied by ReyFxck for the SNESticle
Revive credits screen on 2026-12-26:

- `mesen.png`: Mesen wordmark, from
  [SteamGridDB](https://cdn2.steamgriddb.com/logo/8f889aa39c01b85d103ee1d6c21bda48.png).
  SHA-256: `468cfc577da8c1b6370117a0cfc2f85c07eca48d549e566b0aa5d94c8ee0c0d9`.
- `eclipse.png`: Eclipse Blade Studio full wordmark, from
  [Eclipse Blade Studio](https://eclipsebladestudio.com/assets/EBSLogoFull.png).
  SHA-256: `186d3526648b2c92ecf38a2462f7ff187c12fac43a35bea3884f2f0f9b911291`.

The marks identify the credited projects and do not imply endorsement.
Rights remain with their respective owners; no new software-license
grant for the artwork is asserted here. The prior MesenCE square icon
and its GPL provenance are retained in the repository's history.

`python3 tools/update_credit_atlas.py` converts the supplied images
offline into unused regions of the existing 256 x 128 IIF1 texture,
scaling alpha into the GS 0–128 range. Only the blank outer black margins
of the Eclipse PNG are cropped before downsampling. The existing button
icons and SNESticle wordmark are unchanged; the runtime uses the same
128 KiB of VRAM and no new PNG decoder or asset loading.

`python3 tools/update_credit_atlas.py --check` verifies a reproducible
atlas rebuild (ImageMagick 7).
