# Memory-card persistence correctness

No emulation timing, CPU, HDMA, PPU, GS or audio speed changes are included.

* All explicit writes to the emulator save root share the same directory
  preparation. On memory cards, this also creates or repairs browser
  metadata (icon.sys and icon.icn). A failed icon write no longer prevents
  video.cfg / state.cfg / SMB.CNF / SRAM writes when the directory is usable.
* A fresh formatted card does not require a prior save state.
  An absent or actually unformatted card is not automatically formatted.
* Settings save reports success/failure on screen. Diagnostic builds record
  [save-dir], [save-write], [save-read] and [video-config] in the existing log.
* A buffered fwrite is not treated as successful unless fflush and fclose
  succeed. Short reads leave the destination unchanged.
* Save-state settings no longer copy a path buffer onto itself.
* File names/formats and existing device-selection policies are preserved;
  video settings and SRAM continue to target mc0: by default.
* This does not implement a power-loss-safe transaction or a new autosave
  policy. SRAM is flushed at the existing menu/exit points.

Host regressions:
    python3 tools/memcardtest/check_persistence.py
    python3 tools/statetest/check_roots.py
    python3 tools/smbtest/check_smb.py

Hardware checks (use a separate, empty **formatted** card or VMC):
1. Boot ELF from host/mass without a ROM. Change language or FPS color.
2. Press Cross/Start in settings and confirm success. Check the BIOS browser
   or a memory-card file browser for mc0:/SNESticle/video.cfg and icon files.
3. Fully restart ELF; verify settings restored. Repeat a second save.
4. Save a state, restart and load it.
5. In a battery-backed SNES game, save in-game, open emulator menu with
   L2+R2 and wait for SRAM saved; restart ROM and load the game's save.
6. On a separate absent/unformatted card, settings must report failure
   and never format automatically.

## First-save follow-up

Card status is probed when explicitly saving, so a card inserted or changed
after launch is detected. A failed first getstat is checked with directory-open
and retried; a format classification requires consistent EFORMAT results.
Memory-card directory creation calls fileXioMkdir directly and uses native
directory-open to verify existing directories; stdio remains a fallback.
If a stdio file open fails, MC data reads/writes retry through raw fileXio
descriptors using IOP flags and checked partial transfers. A partial failed
write is never retried by truncating the same file a second time.
No automatic formatting or boot-time writing is introduced. The error dialog
shows the numeric last write error; diagnostic logs include [mc-status],
[mc-mkdir], [mc-native-write] and [mc-native-read].
Host tests simulate positive mkdir returns, an initial failed status query,
a confirmed unformatted card, stdio open failures and short native transfers.
