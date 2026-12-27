/* Exercise the real diagnostic sink with controlled SIO and file I/O. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int writes, opens, closes, sio_lines, sio_inits, io_begin, io_end;
static int partial_next, reject_origin;
static size_t max_write;
static char saved[1024 * 1024];
static size_t saved_len;
static char opened_path[320];

static FILE *test_fopen(const char *path, const char *mode)
{
    assert(!strcmp(mode, "wb"));
    ++opens;
    snprintf(opened_path, sizeof opened_path, "%s", path);
    return tmpfile();
}
static int test_stat(const char *path, struct stat *st)
{
    assert(strchr(path, ':'));
    if (reject_origin) return -1;
    memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG;
    return 0;
}
static size_t test_fwrite(const void *data, size_t size, size_t count, FILE *fp)
{
    assert(size == 1);
    ++writes;
    if (count > max_write) max_write = count;
    if (partial_next)
    {
        partial_next = 0;
        errno = EIO;
        count = 7;
    }
    return fwrite(data, size, count, fp);
}
static int test_fclose(FILE *fp)
{
    ++closes;
    assert(!fflush(fp));
    rewind(fp);
    saved_len = fread(saved, 1, sizeof saved - 1, fp);
    saved[saved_len] = 0;
    assert(!ferror(fp));
    return fclose(fp);
}

#define fopen(p,m) test_fopen((p),(m))
#define stat(p,s) test_stat((p),(s))
#define fwrite(p,s,n,f) test_fwrite((p),(s),(n),(f))
#define fclose(f) test_fclose((f))
#include "../../src/modules/audio/audio_log.c"
#undef fopen
#undef stat
#undef fwrite
#undef fclose

void sio_init(int baud, int a, int b, int c, int d)
{ assert(baud == 38400 && !a && !b && !c && !d); ++sio_inits; }
void sio_putsn(const char *line)
{ assert(line[0] && line[strlen(line)-1] == '\n'); ++sio_lines; }
void BgmIOBegin(void) { ++io_begin; }
void BgmIOEnd(void) { ++io_end; }
int MassStorageIsEnabled(void) { return 1; }
int UsbBdmIsLoaded(void) { return 1; }
int UsbBdmLoadEmbeddedIrx(void) { assert(0); return -1; }
int Mx4sioIsEnabled(void) { return 0; }
int Mx4sioIsLoaded(void) { return 0; }
int Mx4sioLoadIfEnabled(void) { assert(0); return -1; }
int MmceSupportIsEnabled(void) { return 0; }
int MmceNeedsRestart(void) { return 0; }
int MmceIsLoaded(void) { return 0; }
int MmceLoadEmbeddedIrx(void) { assert(0); return -1; }
int HddSupportIsEnabled(void) { return 0; }
int HddLoadEmbeddedIrx(void) { assert(0); return -1; }

#if SNDBG_LOG
static void reset_io(void)
{
    writes = opens = closes = sio_lines = io_begin = io_end = partial_next = 0;
    max_write = saved_len = 0;
    saved[0] = opened_path[0] = 0;
}
static const char payload[] =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
static char expected[512 * 1024];

static void usb(void)
{
    reset_io();
    DLogCaptureSetBootPath("mass0:/apps/diag.elf", "mass0:/apps/");
    assert(DLogCaptureStart() == 0 && DLogCaptureIsMenuBuffered());
    assert(!strcmp(opened_path, "mass0:/apps/emulog.txt"));
    int before_io = io_begin;
    unsigned total = 0;
    /* 1,200 simulated gameplay iterations: cross the old 64 KiB
       threshold and still perform no filesystem calls or SIO writes. */
    for (unsigned i=0; i<1200; ++i)
    {
        int n = snprintf(expected+total, sizeof expected-total, "frame %04u %s\n", i, payload);
        total += (unsigned)n;
        DLog("frame %04u %s", i, payload);
        DLogCapturePump(0);
    }
    assert(total > 64 * 1024 && writes == 0 && !sio_lines);
    assert(io_begin == before_io && io_begin == io_end);
    assert(DLogCaptureBytes() >= total && !DLogCaptureDroppedBytes());
    DLogCapturePump(1);
    assert(writes == 1 && max_write == DLOG_DEVICE_BLOCK);
    partial_next = 1;
    DLogCapturePump(1);
    assert(writes == 2); // partial accepted prefix + error
    DLogCapturePump(1);
    assert(writes == 2); // no retry storm
    char path[320];
    assert(DLogCaptureStopAndSave(path, sizeof path) == 0);
    assert(!strcmp(path, opened_path));
    assert(writes > 2 && closes == 1 && max_write == DLOG_DEVICE_BLOCK);
    assert(io_begin == io_end && !DLogCaptureIsEnabled());
    assert(strstr(saved, "mode=menu-buffered"));
    assert(strstr(saved, "[snes-log-identity] schema=1 version=1.1.2 commit=0123456789abcdef0123456789abcdef01234567 variant=diag1 ci-run=123.1 diag=1 target=host-test boot=device"));
    assert(strstr(saved, "cache=inconclusive stale/coherent/invalid=0/0/0 attestation=none"));
    assert(!strcmp(_DLogCacheEvidence(4, 0, 0), "writeback-observed"));
    assert(!strcmp(_DLogCacheEvidence(0, 4, 0), "coherent-or-emulated"));
    assert(!strcmp(_DLogCacheEvidence(3, 1, 0), "inconclusive"));
    assert(!strcmp(_DLogCacheEvidence(4, 0, 1), "inconclusive"));
    /* Exact sequence survives the 16 KiB splitting and partial retry. */
    assert(strstr(saved, expected));
    assert(strstr(saved, "[snes-file-log] end bytes="));
    assert(sio_lines == 1); // capture closed, serial restored
}

static void overflow(void)
{
    reset_io();
    assert(DLogCaptureStart() == 0);
    for (int i=0; i<5000; ++i)
    {
        DLog("full %s", payload);
        DLogCapturePump(0);
    }
    const unsigned dropped = DLogCaptureDroppedBytes();
    assert(dropped && !writes && !sio_lines);
    assert(dropped % (sizeof(payload) + 5u) == 0);
    assert(DLogCaptureStopAndSave(NULL, 0) == 0);
    assert(max_write == DLOG_DEVICE_BLOCK && closes == 1);
    char needle[64];
    snprintf(needle, sizeof needle, "dropped=%u", DLogCaptureDroppedBytes());
    assert(strstr(saved, needle));
    /* Every stored payload record ends in a newline; no torn line at
       the capacity boundary (including any final stopping marker). */
    const char *p = saved;
    unsigned records=0;
    while ((p = strstr(p, "full ")) != NULL)
    {
        assert(!memcmp(p+5, payload, sizeof payload-1));
        assert(p[5+sizeof payload-1] == '\n');
        p += 5+sizeof payload;
        ++records;
    }
    assert(records > 3000 && records < 5000);
}

static void host(void)
{
    reset_io();
    DLogCaptureSetBootPath("host:diag.elf", "host:");
    assert(DLogCaptureStart() == 0 && !DLogCaptureIsMenuBuffered());
    for (int i=0; i<600; ++i)
    {
        DLog("host %s", payload);
        DLogCapturePump(0);
    }
    assert(writes && max_write >= DLOG_HOST_THRESHOLD && sio_lines > 600);
    assert(DLogCaptureStopAndSave(NULL, 0) == 0);
    assert(strstr(saved, "mode=host-streaming") && io_begin == io_end);
}
#endif

int main(void)
{
    DLog("before capture");
    assert(sio_lines == 1 && sio_inits == 1);
#if SNDBG_LOG
    DLogCaptureSetBootPath("mc0:/diag.elf", "mc0:/");
    assert(!DLogCaptureDestinationIsAllowed() && DLogCaptureStart() < 0);
    DLogCaptureSetBootPath("mass0:/diag.elf", "mass0:/");
    reject_origin = 1;
    assert(DLogCaptureStart() < 0 && opens == 0);
    reject_origin = 0;
    usb();
    overflow();
    host();
    puts("Diag capture: USB gameplay I/O zero, bounded menu writes, partial retry, overflow, HostFS streaming PASS");
#else
    assert(!DLogCaptureIsEnabled() && !DLogCaptureIsMenuBuffered());
    assert(DLogCaptureStart() < 0);
    DLogCapturePump(0);
    assert(!opens && !writes);
    DLog("release output");
    assert(sio_lines == 2);
    puts("Diagnostic capture disabled: release SIO unchanged PASS");
#endif
    return 0;
}
