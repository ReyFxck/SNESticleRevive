/*
 * Runtime diagnostic capture for real PS2 hardware.
 *
 * Diagnostic builds can capture records to emulog.txt beside the ELF.
 * DLog() never performs filesystem I/O. Physical capture appends to RAM
 * without duplicate synchronous SIO; HostFS and capture-off keep SIO.
 * MainLoopProcess() allows physical writes only with the menu active.
 */
#ifndef _AUDIO_LOG_H
#define _AUDIO_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

void DLog(const char *fmt, ...);

/* Called once from main() after argv[0] has been normalized. No I/O occurs;
 * the strings are only retained so the menu can use exactly the ELF origin.
 */
void DLogCaptureSetBootPath(const char *bootPath, const char *bootDir);

/* Diagnostic builds retain the loaded ROM record for late-started captures. */
void DLogSetRomInfo(const char *file, const char *title, const char *mapper,
                   unsigned int bytes, unsigned int crc);

/* Runtime file logging exists only in diagnostic builds. A destination is
 * accepted only when it is the ELF directory and is not mc:/cdfs:/rom:.
 * There is deliberately no device/path fallback.
 */
int          DLogCaptureDestinationIsAllowed(void);
int          DLogCaptureGetPath(char *outPath, int outPathBytes);
int          DLogCaptureIsEnabled(void);
int          DLogCaptureHasError(void);
int          DLogCaptureIsMenuBuffered(void);
unsigned int DLogCaptureBytes(void);
unsigned int DLogCaptureDroppedBytes(void);
unsigned int DLogCaptureFlushCount(void);

/* Start writes the capture header beside the ELF. Pump performs
 * at most one block write; physical storage requires menuActive and closes
 * each write including a short tail. Stop drains and writes the footer.
 */
int          DLogCaptureStart(void);
void         DLogCapturePump(int menuActive);
int          DLogCaptureStopAndSave(char *outPath, int outPathBytes);

#ifdef __cplusplus
}
#endif

#endif /* _AUDIO_LOG_H */
