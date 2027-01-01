/* Shared EE SIO diagnostic sink, independent of the audio backend. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sio.h>
#include <stdint.h>
#if defined(_EE) && defined(__mips__)
#include <kernel.h>
#endif

#include "audio_log.h"
#include "embedded_irx.h"
#include "mainloop_bgm.h"

#ifndef SNDBG_LOG
#define SNDBG_LOG 0
#endif

/* Diagnostic printf helper for this project.

   Plain printf() on the EE never seems to reach NetherSX2 / PCSX2's
   emulator log file in this codebase. What does reach it is the EE SIO TX
   FIFO, so diagnostics continue to use sio_putsn().

   On real PS2 hardware diagnostic builds may also mirror complete DLog lines
   to a RAM staging buffer. DLog() itself never touches the filesystem.
   On physical storage, only the menu or explicit Stop may write blocks.
   HostFS retains streaming for emulator labs. While capturing to physical
   storage, avoid duplicating the records through the synchronous SIO port.
 */
static int  _sio_inited = 0;
/* Universal SNES records carry several named counters. Keep one complete
   schema line intact instead of silently cutting it at the old 256 bytes. */


#if SNDBG_LOG
/* HostFS keeps the existing 64 KiB streaming threshold. Physical devices
   are serviced only in the menu or on explicit stop and in smaller chunks.
   No extra EE heap or worker threads are needed. */
#define DLOG_HOST_THRESHOLD    (64u * 1024u)
#define DLOG_DEVICE_BLOCK      (16u * 1024u)
#define DLOG_STAGING_BYTES     (512u * 1024u)

static unsigned char _capture_buf[DLOG_STAGING_BYTES];
static unsigned int  _capture_size = 0;
static unsigned int  _capture_dropped = 0;
static unsigned int  _capture_flushes = 0;
static unsigned int  _capture_total = 0;
static int           _capture_enabled = 0;
static int           _capture_menu_only = 0;
static int           _capture_pending = 0;
static int           _capture_was_menu = 0;
static int           _capture_menu_draining = 0;
static int           _capture_in_io = 0;
static int           _capture_io_error = 0;
static unsigned long _capture_physical_size = 0;
/* HostFS holds an open stream. Real devices commit directory metadata
   on close, so only hold a descriptor while writing a menu transaction. */
static FILE         *_capture_fp = NULL;
static char          _capture_boot_path[256] = "";
static char          _capture_boot_dir[256] = "";
static char          _capture_log_path[320] = "host:emulog-hostfs.txt";
static char          _capture_rom_record[320];

static void _DLogCopyRomField(char *out, size_t capacity, const char *value)
{
    size_t i = 0;
    for (; i + 1 < capacity && value[i]; ++i)
    {
        const unsigned char c = value[i];
        out[i] = (c < 0x20 || c == 0x7f || c == 0x27) ? '_' : c;
    }
    out[i] = 0;
}

void DLogSetRomInfo(const char *file, const char *title, const char *mapper,
                    unsigned int bytes, unsigned int crc)
{
    if (!file)
    {
        _capture_rom_record[0] = 0;
        return;
    }

    char safeFile[120], safeTitle[64], safeMapper[40];
    _DLogCopyRomField(safeFile, sizeof(safeFile), file);
    _DLogCopyRomField(safeTitle, sizeof(safeTitle), title ? title : "<none>");
    _DLogCopyRomField(safeMapper, sizeof(safeMapper), mapper ? mapper : "<none>");
    snprintf(_capture_rom_record, sizeof(_capture_rom_record),
             "[rom] file='%s' bytes=%u crc32=%08X title='%s' mapper='%s'",
             safeFile, bytes, crc, safeTitle, safeMapper);
    DLog("%s", _capture_rom_record);
}

static int _DLogStartsWith(const char *p, const char *prefix)
{
    size_t n;
    if (!p || !prefix) return 0;
    n = strlen(prefix);
    return strncasecmp(p, prefix, n) == 0;
}

static int _DLogForbiddenOrigin(const char *p)
{
    if (!p || !p[0]) return 1;
    return _DLogStartsWith(p, "mc0:") ||
           _DLogStartsWith(p, "mc1:") ||
           _DLogStartsWith(p, "mc:")  ||
           _DLogStartsWith(p, "cdfs:") ||
           _DLogStartsWith(p, "cdrom") ||
           _DLogStartsWith(p, "rom0:") ||
           _DLogStartsWith(p, "rom1:") ||
           _DLogStartsWith(p, "rom2:");
}

static int _DLogBuildLogPath(void)
{
    int n;
    size_t len;

    if (_DLogForbiddenOrigin(_capture_boot_dir))
        return 0;

    /* Require a device-style path. A bare filename gives no trustworthy
       origin and must never make us guess another storage device. */
    if (!strchr(_capture_boot_dir, ':'))
        return 0;

    len = strlen(_capture_boot_dir);
    if (!len)
        return 0;

    n = snprintf(_capture_log_path, sizeof(_capture_log_path),
                 "%s%semulog-%s.txt",
                 _capture_boot_dir,
                 (_capture_boot_dir[len - 1] == ':' ||
                  _capture_boot_dir[len - 1] == '/' ||
                  _capture_boot_dir[len - 1] == '\\') ? "" : "/",
                 _DLogStartsWith(_capture_boot_dir, "host:") ? "hostfs" : "device");
    return n > 0 && n < (int)sizeof(_capture_log_path);
}

/* Bring up only the filesystem class named by argv[0]. This never chooses a
   different output path. For mass: both configured BDM providers may be made
   resident because USB and MX4SIO share the massN: namespace; the exact
   argv[0] path is verified below before the capture file is created. */
static void _DLogPrepareOriginDevice(void)
{
    if (_DLogStartsWith(_capture_boot_dir, "mass"))
    {
        if (MassStorageIsEnabled() && !UsbBdmIsLoaded())
            (void)UsbBdmLoadEmbeddedIrx();
        if (Mx4sioIsEnabled() && !Mx4sioIsLoaded())
            (void)Mx4sioLoadIfEnabled();
        return;
    }

    if (_DLogStartsWith(_capture_boot_dir, "mmce"))
    {
        if (MmceSupportIsEnabled() && !MmceNeedsRestart() && !MmceIsLoaded())
            (void)MmceLoadEmbeddedIrx();
        return;
    }

    if (_DLogStartsWith(_capture_boot_dir, "hdd0:"))
    {
        if (HddSupportIsEnabled())
            (void)HddLoadEmbeddedIrx();
        return;
    }
}

/* Refuse to write to a mass/mmce/pfs/etc namespace unless the exact ELF path
   that launched us can still be resolved there after the app's IOP reset.
   This guards against silently writing to a different massN: device. HostFS
   is the only exception because Android direct-ELF launchers give argv[0] as
   a host:content:// URI that cannot be stat()ed through the guest namespace. */
static int _DLogVerifyExactOrigin(void)
{
    struct stat st;

    if (_DLogStartsWith(_capture_boot_dir, "host:"))
        return 1;

    if (!_capture_boot_path[0] || !strchr(_capture_boot_path, ':'))
        return 0;

    return stat(_capture_boot_path, &st) == 0 && !S_ISDIR(st.st_mode);
}

/* Provenance, not cryptographic hardware attestation. The cache test uses
   one exclusively owned EE cache line in the menu only. A BIOS dump, boot
   device or PRId alone cannot distinguish a console from an emulator. */
#ifndef APP_VERSION
#define APP_VERSION "unknown"
#endif
#ifndef BUILD_REVISION
#define BUILD_REVISION "unknown"
#endif
#ifndef BUILD_VARIANT
#define BUILD_VARIANT "local"
#endif
#ifndef BUILD_RUN_ID
#define BUILD_RUN_ID "local"
#endif
#ifndef SNDBG_DEEP
#define SNDBG_DEEP 0
#endif

static const char *_DLogCacheEvidence(unsigned stale, unsigned coherent, unsigned invalid)
{
    if (!invalid && stale == 4 && !coherent)
        return "writeback-observed";
    if (!invalid && coherent == 4 && !stale)
        return "coherent-or-emulated";
    return "inconclusive";
}

static int _DLogWriteIdentity(FILE *fp)
{
    unsigned stale = 0, coherent = 0, invalid = 0, prid = 0;
    const char *target = "host-test";
    char romver[15] = "unknown";
#if defined(_EE) && defined(__mips__)
    /* The user segment at 0x20000000 is the existing uncached EE alias.
       Never read arbitrary addresses, use console IDs, or access hardware
       control registers other than the read-only CPU implementation ID. */
    static volatile uint32_t line[16] __attribute__((aligned(64)));
    volatile uint32_t *cached = &line[0];
    uintptr_t address = (uintptr_t)cached;
    target = "ps2-ee";
    __asm__ volatile("mfc0 %0, $15" : "=r"(prid));
    if (address < 0x02000000u)
    {
        volatile uint32_t *uncached = (volatile uint32_t *)(address | 0x20000000u);
        for (unsigned i = 0; i < 4; ++i)
        {
            const uint32_t old = 0x35A50000u + i;
            const uint32_t next = ~old;
            *cached = old;
            SyncDCache((void *)address, (void *)(address + sizeof(line)));
            __asm__ volatile("sync" ::: "memory");
            uint32_t before = *uncached;
            *cached = next;
            __asm__ volatile("sync" ::: "memory");
            uint32_t observed = *uncached;
            SyncDCache((void *)address, (void *)(address + sizeof(line)));
            __asm__ volatile("sync" ::: "memory");
            uint32_t after = *uncached;
            if (before != old || after != next)
                ++invalid;
            else if (observed == old)
                ++stale;
            else if (observed == next)
                ++coherent;
            else
                ++invalid;
        }
    }
    /* ROMVER is shared by BIOS-based emulators. It is a version string,
       not a serial or a unique device identifier. Restrict it to ASCII. */
    FILE *rom = fopen("rom0:ROMVER", "rb");
    if (rom)
    {
        char raw[14];
        if (fread(raw, 1, sizeof(raw), rom) == sizeof(raw))
        {
            for (unsigned i = 0; i < sizeof(raw); ++i)
                romver[i] = ((raw[i] >= '0' && raw[i] <= '9') ||
                             (raw[i] >= 'A' && raw[i] <= 'Z')) ? raw[i] : '_';
            romver[sizeof(raw)] = 0;
        }
        fclose(rom);
    }
#endif
    return fprintf(fp,
        "[snes-log-identity] schema=1 version=%s commit=%s variant=%s ci-run=%s diag=%u target=%s boot=%s romver=%s prid=%08X cache=%s stale/coherent/invalid=%u/%u/%u attestation=none\n",
        APP_VERSION, BUILD_REVISION, BUILD_VARIANT, BUILD_RUN_ID,
        (unsigned)(SNDBG_DEEP ? 2 : 1), target,
        _capture_menu_only ? "device" : "hostfs", romver, prid,
        _DLogCacheEvidence(stale, coherent, invalid), stale, coherent, invalid);
}

static unsigned int _DLogThreshold(void)
{
    return _capture_menu_only ? DLOG_DEVICE_BLOCK : DLOG_HOST_THRESHOLD;
}

static void _DLogCaptureAppend(const char *data, unsigned int bytes)
{
    unsigned int room;

    if (!_capture_enabled || _capture_in_io || !data || !bytes)
        return;

    room = DLOG_STAGING_BYTES - _capture_size;
    /* Preserve complete records even if a long uninterrupted gameplay
       capture fills the buffer. Report the dropped whole-line bytes. */
    if (bytes > room)
    {
        _capture_dropped += bytes;
        return;
    }
    memcpy(_capture_buf + _capture_size, data, bytes);
    _capture_size += bytes;
    _capture_total += bytes;

    if (_capture_size >= _DLogThreshold())
        _capture_pending = 1;
}

/* Do not rely on the IOP driver's O_APPEND implementation. Reopen the
   existing exact file and seek to its end; never truncate or recreate it
   after Start. The origin check also protects against storage remounts. */
static FILE *_DLogOpenPhysicalTail(void)
{
    FILE *fp;
    if (!_DLogVerifyExactOrigin())
        return NULL;
    fp = fopen(_capture_log_path, "r+b");
    if (!fp)
        return NULL;
    if (setvbuf(fp, NULL, _IONBF, 0) != 0 || fseek(fp, 0, SEEK_END) != 0 ||
        ftell(fp) != (long)_capture_physical_size)
    {
        fclose(fp);
        /* The original file was replaced/truncated or its previous close
           did not publish the expected length. Never append blindly. */
        errno = EIO;
        return NULL;
    }
    return fp;
}

/* The only streaming write path. It is never called from DLog().
   On physical FAT/BDM drivers fflush() alone need not update the visible
   file length. Closing each transaction publishes the directory entry. */
static int _DLogFlushBuffered(int force)
{
    unsigned int bytes;
    size_t wrote = 0;
    int error = 0;
    FILE *fp;

    if (!_capture_enabled || _capture_in_io || !_capture_size)
        return 0;
    if (!force && !_capture_pending)
        return 0;

    bytes = _capture_size;
    if (_capture_menu_only && bytes > DLOG_DEVICE_BLOCK)
        bytes = DLOG_DEVICE_BLOCK;
    _capture_in_io = 1;
    BgmIOBegin();

    fp = _capture_menu_only ? _DLogOpenPhysicalTail() : _capture_fp;
    if (!fp)
        error = errno ? errno : EIO;
    else
    {
        clearerr(fp);
        wrote = fwrite(_capture_buf, 1, bytes, fp);
        if (wrote != bytes || fflush(fp) != 0)
            error = errno ? errno : EIO;
        if (_capture_menu_only)
        {
            _capture_physical_size += (unsigned long)wrote;
            if (fclose(fp) != 0)
                error = errno ? errno : EIO;
        }
    }

    /* Retire only accepted bytes. A close/flush error is reported, not
       retried from the beginning (the accepted prefix may already exist). */
    if (wrote > 0)
    {
        unsigned int remain = _capture_size - (unsigned int)wrote;
        if (remain)
            memmove(_capture_buf, _capture_buf + wrote, remain);
        _capture_size = remain;
    }
    if (!error)
        ++_capture_flushes;
    if (error)
        _capture_io_error = error;
    _capture_pending = _capture_size >= _DLogThreshold() ? 1 : 0;

    BgmIOEnd();
    _capture_in_io = 0;
    return error ? -1 : 0;
}
#endif /* SNDBG_LOG */

void DLogCaptureSetBootPath(const char *bootPath, const char *bootDir)
{
#if SNDBG_LOG
    _capture_boot_path[0] = 0;
    _capture_boot_dir[0] = 0;
    if (bootPath && bootPath[0])
    {
        strncpy(_capture_boot_path, bootPath, sizeof(_capture_boot_path) - 1);
        _capture_boot_path[sizeof(_capture_boot_path) - 1] = '\0';
    }
    if (bootDir && bootDir[0])
    {
        strncpy(_capture_boot_dir, bootDir, sizeof(_capture_boot_dir) - 1);
        _capture_boot_dir[sizeof(_capture_boot_dir) - 1] = '\0';
    }
    (void)_DLogBuildLogPath();
#else
    (void)bootPath;
    (void)bootDir;
#endif
}

void DLog(const char *fmt, ...)
{
    va_list ap;
    int n;
    char _dlog_buf[512];

    va_start(ap, fmt);
    /* Leave one byte for a forced newline and one for the terminator. */
    n = vsnprintf(_dlog_buf, sizeof(_dlog_buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof(_dlog_buf) - 1) n = sizeof(_dlog_buf) - 2;

    /* Make sure the line ends with \n so the emulator log flushes it. */
    if (n == 0 || _dlog_buf[n - 1] != '\n')
    {
        _dlog_buf[n++] = '\n';
        _dlog_buf[n]   = '\0';
    }

#if SNDBG_LOG
    _DLogCaptureAppend(_dlog_buf, (unsigned int)n);
    /* The physical capture already owns this record. Serial output can
       busy-wait on the EE, especially in bursts at 38400 baud. Keep SIO
       unchanged on HostFS and when file capture is not active. */
    if (_capture_enabled && _capture_menu_only)
        return;
#endif
    if (!_sio_inited)
    {
        sio_init(38400, 0, 0, 0, 0);
        _sio_inited = 1;
    }
    sio_putsn(_dlog_buf);
}

int DLogCaptureDestinationIsAllowed(void)
{
#if SNDBG_LOG
    return _DLogBuildLogPath();
#else
    return 0;
#endif
}

int DLogCaptureGetPath(char *outPath, int outPathBytes)
{
#if SNDBG_LOG
    if (!outPath || outPathBytes <= 0)
        return -1;
    outPath[0] = '\0';
    if (!_DLogBuildLogPath())
        return -2;
    snprintf(outPath, (size_t)outPathBytes, "%s", _capture_log_path);
    return 0;
#else
    if (outPath && outPathBytes > 0) outPath[0] = '\0';
    return -3;
#endif
}

int DLogCaptureIsEnabled(void)
{
#if SNDBG_LOG
    return _capture_enabled;
#else
    return 0;
#endif
}

int DLogCaptureHasError(void)
{
#if SNDBG_LOG
    return _capture_enabled && _capture_io_error != 0;
#else
    return 0;
#endif
}

int DLogCaptureIsMenuBuffered(void)
{
#if SNDBG_LOG
    return _capture_enabled && _capture_menu_only;
#else
    return 0;
#endif
}

unsigned int DLogCaptureBytes(void)
{
#if SNDBG_LOG
    return _capture_total;
#else
    return 0;
#endif
}

unsigned int DLogCaptureDroppedBytes(void)
{
#if SNDBG_LOG
    return _capture_dropped;
#else
    return 0;
#endif
}

unsigned int DLogCaptureFlushCount(void)
{
#if SNDBG_LOG
    return _capture_flushes;
#else
    return 0;
#endif
}

int DLogCaptureStart(void)
{
#if SNDBG_LOG
    if (_capture_enabled)
        return 0;
    if (!_DLogBuildLogPath())
        return -2; /* forbidden or no trustworthy origin */

    _DLogPrepareOriginDevice();
    if (!_DLogVerifyExactOrigin())
        return -3; /* exact launching ELF is not reachable */

    /* Never create directories and never try another device. The requested
       file is in exactly the ELF directory. */
    _capture_menu_only = !_DLogStartsWith(_capture_boot_dir, "host:");
    _capture_size = 0;
    _capture_dropped = 0;
    _capture_flushes = 0;
    _capture_total = 0;
    _capture_pending = 0;
    _capture_was_menu = 1;
    _capture_menu_draining = 0;
    _capture_io_error = 0;
    _capture_physical_size = 0;

    _capture_in_io = 1;
    BgmIOBegin();
    FILE *fp = fopen(_capture_log_path, "wb");
    if (!fp)
    {
        BgmIOEnd();
        _capture_in_io = 0;
        return -4;
    }

    /* Publish the header before returning success. On real storage the
       close, not the libc flush alone, makes the TXT length visible. */
    int failed = setvbuf(fp, NULL, _IONBF, 0) != 0;
    int headerBytes = 0, identityBytes = 0, romBytes = 0;
    if (!failed)
    {
        headerBytes = fprintf(fp,
                    "[snes-file-log] streaming=%u block=%u staging=%u mode=%s path=%s\n",
                    (unsigned int)!_capture_menu_only,
                    _DLogThreshold(), (unsigned int)DLOG_STAGING_BYTES,
                    _capture_menu_only ? "menu-buffered" : "host-streaming",
                    _capture_log_path);
        if (headerBytes > 0)
            identityBytes = _DLogWriteIdentity(fp);
        if (identityBytes > 0)
            romBytes = fprintf(fp, "%s\n", _capture_rom_record[0] ?
                               _capture_rom_record : "[snes-log-rom] state=idle");
        failed = headerBytes <= 0 || identityBytes <= 0 || romBytes <= 0 || fflush(fp) != 0;
    }
    if (_capture_menu_only || failed)
    {
        if (fclose(fp) != 0) failed = 1;
        fp = NULL;
    }
    /* Verify that the new physical file is actually readable and nonempty
       after close. A zero-length file must never be announced as success. */
    if (_capture_menu_only && !failed)
    {
        struct stat st;
        _capture_physical_size = (unsigned long)(headerBytes + identityBytes + romBytes);
        if (stat(_capture_log_path, &st) != 0 ||
            st.st_size != (off_t)_capture_physical_size)
            failed = 1;
        if (!failed)
        {
            FILE *check = fopen(_capture_log_path, "rb");
            if (!check) failed = 1;
            else
            {
                if (fgetc(check) != '[') failed = 1;
                if (fclose(check) != 0) failed = 1;
            }
        }
    }
    _capture_fp = fp;
    BgmIOEnd();
    _capture_in_io = 0;
    if (failed)
        return -5;

    _capture_enabled = 1;

    DLog("[snes-file-log] capture started path=%s block=%u mode=%s",
         _capture_log_path, _DLogThreshold(),
         _capture_menu_only ? "menu-buffered" : "host-streaming");

    return 0;
#else
    return -3;
#endif
}

void DLogCapturePump(int menuActive)
{
#if SNDBG_LOG
    if (!_capture_enabled || _capture_io_error)
        return;
    /* A blocking IOP filesystem call must never be initiated by the
       gameplay frame loop on physical storage (USB/MX4SIO/MMCE/HDD).
       On returning to the menu, drain even the final short block. Avoid
       writing every small menu-only record as its own storage operation. */
    if (_capture_menu_only)
    {
        if (!menuActive)
        {
            _capture_was_menu = 0;
            _capture_menu_draining = 0;
            return;
        }
        if (!_capture_was_menu || _capture_pending)
            _capture_menu_draining = 1;
        _capture_was_menu = 1;
        if (_capture_menu_draining && _capture_size)
            (void)_DLogFlushBuffered(1);
        if (!_capture_size)
            _capture_menu_draining = 0;
    }
    else if (_capture_pending)
        (void)_DLogFlushBuffered(0);
#else
    (void)menuActive;
#endif
}

int DLogCaptureStopAndSave(char *outPath, int outPathBytes)
{
#if SNDBG_LOG
    int result = 0;

    if (outPath && outPathBytes > 0)
        outPath[0] = '\0';

    if (!_capture_enabled && !_capture_fp)
        return -2;

    if (_capture_enabled)
    {
        DLog("[snes-file-log] capture stopping bytes=%u dropped=%u flushes=%u",
             _capture_total, _capture_dropped, _capture_flushes);
    }

    /* Retry the retained tail, but preserve an earlier uncertain write/
       close result so the UI never incorrectly claims a successful save. */
    if (_capture_io_error)
        result = -5;
    _capture_io_error = 0;
    while (_capture_enabled && _capture_size)
    {
        const unsigned int before = _capture_size;
        if (_DLogFlushBuffered(1) < 0 || _capture_size >= before)
        {
            result = -5;
            break;
        }
    }

    _capture_enabled = 0;
    _capture_pending = 0;

    _capture_in_io = 1;
    BgmIOBegin();
    FILE *fp = _capture_menu_only ? _DLogOpenPhysicalTail() : _capture_fp;
    if (!fp)
        result = -6;
    else
    {
        const int footerBytes = fprintf(fp,
                    "[snes-file-log] end bytes=%u dropped=%u flushes=%u result=%d\n",
                    _capture_total, _capture_dropped, _capture_flushes, result);
        if (footerBytes <= 0 || fflush(fp) != 0)
            result = -6;
        if (fclose(fp) != 0)
            result = -7;
        if (_capture_menu_only && footerBytes > 0)
        {
            struct stat st;
            _capture_physical_size += (unsigned long)footerBytes;
            if (stat(_capture_log_path, &st) != 0 ||
                st.st_size != (off_t)_capture_physical_size)
                result = -7;
        }
    }
    _capture_fp = NULL;
    BgmIOEnd();
    _capture_in_io = 0;

    if (outPath && outPathBytes > 0)
        snprintf(outPath, (size_t)outPathBytes, "%s", _capture_log_path);

    DLog("[snes-file-log] capture closed path=%s bytes=%u dropped=%u flushes=%u result=%d",
         _capture_log_path, _capture_total, _capture_dropped,
         _capture_flushes, result);
    return result;
#else
    (void)outPath;
    (void)outPathBytes;
    return -3;
#endif
}
