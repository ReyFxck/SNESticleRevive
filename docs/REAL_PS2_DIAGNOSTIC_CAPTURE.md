# Real PS2 diagnostic file logging

`SNES_DIAGNOSTICS=1` and `SNES_DIAGNOSTICS=2` builds expose runtime diagnostic
file logging for real PS2 hardware. `SNES_DIAGNOSTICS=0` keeps the menu row
visible but disabled and does not allocate the staging buffer.

## Destination policy

There is exactly one possible destination: `emulog.txt` in the directory that
launched the current ELF.

Examples:

- `mass0:/APPS/SNESticle/SNESticle-diag2.elf`
  -> `mass0:/APPS/SNESticle/emulog.txt`
- `mmce0:/APPS/SNESticle/SNESticle-diag2.elf`
  -> `mmce0:/APPS/SNESticle/emulog.txt`
- `host:SNESticle-diag2.elf`
  -> `host:emulog.txt` when HostFS is writable.

The logger never scans for another storage device and never falls back to a
different path. `mc:/`, `mc0:/`, `mc1:/`, `cdfs:/`, `cdrom*:` and BIOS ROM
origins are explicitly blocked. If the exact ELF origin cannot be reopened or
is not writable, enabling file logging fails and no alternative path is tried.

For real storage namespaces the logger also verifies that the exact launching
ELF path still resolves after SNESticle's IOP reset. This is important for the
shared `massN:` namespace: it prevents a stale unit number from silently
creating the log on another mounted device.

## Buffered capture

`DLog()` itself never performs filesystem I/O. While logging is On it
copies complete diagnostic lines into the existing 512 KiB EE-RAM staging
buffer. Physical storage (USB, MX4SIO, HDD, MMCE) and HostFS use different
flush policies:

- **Physical storage:** no automatic filesystem write during gameplay.
  After the menu is displayed, each pump may write one block of at most
  16 KiB. Switching the option Off or a normal exit drains the remainder
  in bounded chunks and closes the file. While physical capture is active,
  duplicate synchronous EE-SIO output is disabled; the file holds the
  full retained records.
- **HostFS:** preserves 64 KiB threshold streaming, including during
  gameplay, and simultaneous EE-SIO output for the PCSX2/Android lab.

This avoids initiating a blocking USB/IOP file operation at an arbitrary
gameplay frame. On 2026-12-26 a physical PS2 USB tester reported a freeze
about 20 seconds after enabling capture in Super Mario World. The older
64 KiB pump is a credible explanation, not a reproduced physical failure.
A private portable-core Diag1 replay of 2,340 frames matched both its
second pass and the non-diagnostic replay; it does not exercise the IOP.

The trade-off is that physical capture data written since the last menu
flush may be lost if the console hard-freezes or loses power. During a
long uninterrupted session, excess **complete records** are dropped
and dropped bytes are reported when capture stops. Return to the menu
periodically on long captures, and turn capture Off to write the final
partial block. A faulty device may still stall an explicit save or
menu flush; no filesystem operation can be guaranteed to complete.

Host regression `bash tools/diagtest/test_capture.sh`: exercises the
actual logging code against controlled storage and SIO sinks, including
1,200 simulated gameplay iterations beyond 64 KiB (zero writes), 16 KiB
menu writes, partial-write recovery, buffer overflow, strict origin,
HostFS streaming and diagnostics-disabled builds.

## Usage

1. Build/use an ELF with `SNES_DIAGNOSTICS=1` or `SNES_DIAGNOSTICS=2`.
2. Open **Settings -> Performance -> Diagnostic File Logging**.
3. Change **Off** to **On**.
4. The UI shows the exact path that will receive `emulog.txt`.
5. Play/reproduce the problem.
6. Return to the option and change it back to **Off**.
7. Copy `emulog.txt` from the same directory as the ELF.

EE-SIO diagnostics remain unchanged when capture is Off or the file
destination is HostFS. With a physical file destination, turn capture
Off to resume the serial mirror.

## Capture identity (1.1.2 Preview)

A [snes-log-identity] line is written and flushed with the file header,
even before the first gameplay window. It includes version, full source
commit, CI variant/run/attempt, diagnostic level, target, boot namespace,
BIOS ROMVER version (not a unique console ID), and read-only EE PRId.
The packed download's SHA-256 is separately recorded in the release.

A one-time four-trial isolated cache-line probe runs when starting capture
in the menu. It compares an uncached view before/after a cached store and
after explicit write-back. writeback-observed means four stale observations
with successful post-writeback checks; coherent-or-emulated means all four
stores were immediately visible; mixed or failed checks are inconclusive.
No unique device ID or serial is read. A real console and an accurate
emulator can both exhibit write-back behavior; attestation=none explicitly
prevents treating this as a signed hardware certificate. Always ask testers
to report the model/platform. The probe does not run during gameplay or in
diagnostics-disabled builds. Its physical calibration is pending.
