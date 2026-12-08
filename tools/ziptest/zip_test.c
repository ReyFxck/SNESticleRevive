/* Exercise the production ZIP loader with fileXio stubs and a constrained heap. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "miniz_compat.h"
#include "miniz.h"
#include "io_common.h"

static int live_fds, opens, closes, reads, max_read, partial, fail_reads;
static int fail_seek;
static size_t alloc_limit = (size_t)-1, largest_alloc;
static unsigned denied;
void *__real_malloc(size_t n);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)
{
    if (n > largest_alloc) largest_alloc = n;
    if (n > alloc_limit) { ++denied; return NULL; }
    return __real_malloc(n);
}
void *__wrap_realloc(void *p, size_t n)
{
    if (n > largest_alloc) largest_alloc = n;
    if (n > alloc_limit) { ++denied; return NULL; }
    return __real_realloc(p, n);
}
int fileXioOpen(const char *path, int flags, int mode)
{
    assert(flags == FIO_O_RDONLY && mode == 0);
    if (strncmp(path, "host:", 5) == 0) return -ENOENT;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { ++live_fds; ++opens; }
    return fd < 0 ? -errno : fd;
}
int MainBuildHostIOPath(const char *path, char *out, int size)
{
    return snprintf(out, (size_t)size, "%s", path + 5) < size;
}
int fileXioLseek(int fd, int offset, int whence)
{
    if (fail_seek && whence == SEEK_SET) return -EIO;
    off_t result = lseek(fd, offset, whence);
    return result < 0 ? -errno : (int)result;
}
int fileXioRead(int fd, void *buffer, int size)
{
    ++reads;
    if (size > max_read) max_read = size;
    if (fail_reads) return -EIO;
    if (partial && size > 1777) size = 1777;
    ssize_t result = read(fd, buffer, (size_t)size);
    return result < 0 ? -errno : (int)result;
}
int fileXioClose(int fd)
{
    --live_fds;
    ++closes;
    return close(fd);
}
static int rom_name(const char *name)
{
    size_t n = strlen(name);
    return n >= 4 && strcmp(name + n - 4, ".sfc") == 0;
}

static unsigned char output[1024 * 1024 + 64];
static void check_archive(const char *path, int expected, int limit, uint32_t crc)
{
    char name[256] = "unchanged";
    memset(output, 0xA5, sizeof(output));
    int n = MinizReadZipFirstMatch(path, output, limit, name, sizeof(name), rom_name);
    if (n != expected)
        fprintf(stderr, "%s expected %d got %d\n", path, expected, n);
    assert(n == expected);
    assert(live_fds == 0 && opens == closes);
    for (size_t i = (size_t)limit; i < sizeof(output); ++i)
        assert(output[i] == 0xA5);
    if (n > 0)
    {
        assert(strcmp(name, "folder/game.sfc") == 0);
        assert(mz_crc32(MZ_CRC32_INIT, output, (size_t)n) == crc);
    }
    else assert(strcmp(name, "unchanged") == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 9 || argc == 12);
    uint32_t crc = (uint32_t)strtoul(argv[8], NULL, 16);
    const int bytes = 1024 * 1024;

    // A >1 MiB archive and output must work even when every heap request
    // larger than 16 KiB would fail. No allocation for compressed payload.
    alloc_limit = 16384;
    for (int i = 0; i < 12; ++i)
    {
        partial = i & 1;
        check_archive(argv[1], bytes, bytes, crc);
        check_archive(argv[2], bytes, bytes, crc);
    }
    assert(denied == 0);
    assert(largest_alloc <= alloc_limit);
    assert(max_read <= 32 * 1024);

    char hostpath[1024];
    snprintf(hostpath, sizeof(hostpath), "host:%s", argv[1]);
    check_archive(hostpath, bytes, bytes, crc);
    check_archive(argv[3], MINIZ_READ_NO_MATCH, bytes, 0);
    check_archive(argv[4], MINIZ_READ_TOO_LARGE, bytes, 0);
    check_archive(argv[5], MINIZ_READ_EXTRACT_FAIL, bytes, 0);
    check_archive(argv[6], MINIZ_READ_BAD_ARCHIVE, bytes, 0);

    fail_reads = 1;
    check_archive(argv[1], MINIZ_READ_IO_FAIL, bytes, 0);
    fail_reads = 0;
    fail_seek = 1;
    check_archive(argv[1], MINIZ_READ_IO_FAIL, bytes, 0);
    fail_seek = 0;
    alloc_limit = 0;
    check_archive(argv[1], MINIZ_READ_NO_MEMORY, bytes, 0);
    alloc_limit = 16384;
    check_archive(argv[1], bytes, bytes, crc); // recovery after failure

    if (argc == 12)
    {
        // Optional local cartridge backup. No copyrighted ROM in fixtures.
        char name[256];
        const int real_bytes = atoi(argv[10]);
        const uint32_t real_crc = (uint32_t)strtoul(argv[11], NULL, 16);
        assert(real_bytes > 0 && real_bytes <= bytes);
        int n = MinizReadZipFirstMatch(argv[9], output, bytes, name, sizeof(name), rom_name);
        assert(n == real_bytes);
        assert(mz_crc32(MZ_CRC32_INIT, output, (size_t)n) == real_crc);
        assert(live_fds == 0 && opens == closes);
        printf("PASS: local cartridge ZIP (%d bytes, CRC32 %08X)\n", n, real_crc);
    }
    size_t zip_max_alloc = largest_alloc;
    // GZIP is unchanged; ensure the shared file-open refactor still works.
    alloc_limit = (size_t)-1;
    partial = 0;
    memset(output, 0xA5, sizeof(output));
    assert(MinizReadGZToBuffer(argv[7], output, bytes) == bytes);
    assert(mz_crc32(MZ_CRC32_INIT, output, bytes) == crc);
    assert(live_fds == 0 && opens == closes);
    printf("PASS: ZIP stored/deflated, bounded input, short reads, URI fallback, CRC, malformed/oversized archives, I/O and heap failure, retry; GZIP unchanged. reads=%d largest ZIP heap request=%zu\n", reads, zip_max_alloc);
    return 0;
}
