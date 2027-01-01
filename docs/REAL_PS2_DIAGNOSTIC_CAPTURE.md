# Real PS2 diagnostic file logging

`SNES_DIAGNOSTICS=1` and `SNES_DIAGNOSTICS=2` builds expose runtime diagnostic
file logging for real PS2 hardware. `SNES_DIAGNOSTICS=0` keeps the menu row
visible but disabled and does not allocate the staging buffer.

## Destination policy

Capture goes to the directory that launched the current ELF. Storage
device boots use `emulog-device.txt` and HostFS boots use `emulog-hostfs.txt`.
The PCSX2 lab still saves emulator output as `emulog.txt` on the host.

Examples:

- `mass0:/APPS/SNESticle/SNESticle-diag2.elf`
  -> `mass0:/APPS/SNESticle/emulog-device.txt`
- `mmce0:/APPS/SNESticle/SNESticle-diag2.elf`
  -> `mmce0:/APPS/SNESticle/emulog-device.txt`
- `host:SNESticle-diag2.elf`
  -> `host:emulog-hostfs.txt` when HostFS is writable.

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

- **Physical storage:** the header is written, closed and checked for
  readability before reporting success. No automatic filesystem write
  during gameplay. Upon returning to the menu, each pump writes at most
  16 KiB, including the final short block. Each physical transaction
  reopens the same verified file, seeks to its end, writes, and closes
  it so FAT/BDM directory metadata can be committed. Switching the option
  Off or a normal exit drains the remainder and writes the footer. The
  menu reports a write error instead of silently claiming success. While
  physical capture is active, duplicate synchronous EE-SIO output is
  disabled.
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

The old standalone host diagnostic fixture was retired when the
repository tools directory was removed. This correction requires a physical
PS2 check (start capture, verify a nonempty header, play, return to menu,
turn capture off); HostFS does not reproduce FAT/BDM close semantics.

## Reading frame hitches

`[ps2-hitch]` reports the largest interval between completed GS flip calls in
each diagnostic window that exceeded 150% of the host refresh budget. It
includes the frame number and the number of intervals over that threshold.
The total gap in EE ticks is the previous iteration's tail, this iteration's
work before the flip call, and the flip call itself. The VBlank IRQ count
comes from the same pair of flips. Core, report, prep, and submit are measured
within work. `[ps2-hitch-core]` shows the inclusive breakdown when that
iteration executed one SNES frame. The timers can overlap. For example,
PPU time includes blending. A partially filled window is reported when
leaving gameplay on a normal menu return.

## Usage

1. Build/use an ELF with `SNES_DIAGNOSTICS=1` or `SNES_DIAGNOSTICS=2`.
2. Open **Settings -> Performance -> Diagnostic File Logging**.
3. Change **Off** to **On**.
4. The UI shows the exact capture path.
5. Play/reproduce the problem.
6. Return to the option and change it back to **Off**.
7. Copy the named capture file from the same directory as the ELF.

EE-SIO diagnostics remain unchanged when capture is Off or the file
destination is HostFS. With a physical file destination, turn capture
Off to resume the serial mirror.

## Capture identity (1.1.2 Preview)

A [snes-log-identity] line is written with the file header,
even before the first gameplay window. It includes version, full source
commit, CI variant/run/attempt, diagnostic level, target, boot namespace,
BIOS ROMVER version (not a unique console ID), and read-only EE PRId.
The header also includes the title, size and CRC32 of the ROM currently
loaded, even when logging starts during gameplay. The packed download's
SHA-256 is separately recorded in the release.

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
