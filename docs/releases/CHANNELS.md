# Public preview and rolling nightly channels

The fixed 1.1.2-pre1 tag is a development preview, not the final release.
The Main Builds workflow publishes the verified packed Release and Diag1 ELFs
only after all matrix builds and host tests succeed. Checksums, source commit,
CI run and the complete commit list since tag 1.1.1 accompany the downloads.

The rolling pre-release tag nightly is owned by the automation only when
its release body contains the snesticle-auto-nightly-v1 HTML comment.
A different release or an unmanaged tag is never removed. Count five
first-parent commits on main from the fixed preview (first nightly) or the last
nightly (subsequent nights). A merge counts once toward the cadence, but the
full commit list includes its merged commits. On the first eligible main push
at or beyond five commits, expire the old nightly and its tag; publish the
replacement only after the green matrix and host regressions. A failed CI may
leave no nightly until the next successful main push. Pushes explicitly skipping
CI cannot trigger expiration until a later eligible push.

The planner and publisher verify that the tested SHA is still current main.
No stable release or fixed preview is deleted, no new branches/PRs created,
and no nightly binary or tag is committed into the source tree. The only
write-enabled workflow jobs are the release planner, publisher and the narrowly
scoped Preview 1 notes synchronizer. Updating the fixed preview notes does not
replace its tag, source commit or binary assets.
