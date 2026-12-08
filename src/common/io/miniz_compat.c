/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements miniz compat behavior for shared input and output support.
 */

#include "miniz_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NEWLIB_PORT_AWARE
#include <io_common.h>
#include <fileXio.h>
#include <fileXio_rpc.h>
#undef NEWLIB_PORT_AWARE

#include "miniz.h"

extern int MainBuildHostIOPath(const char *pGuestPath, char *pOut, int nOut);

/* All ROM-source paths reachable by the project are exposed by iomanX.
   GZIP still uses the existing bulk reader; ZIP instead uses a bounded
   file-backed reader below so the entire compressed archive need not fit
   in one contiguous heap allocation. */

static int open_compressed_file(const char *path)
{
        int fd;
        if (!path || !path[0])
                return -1;

        /* Direct fileXio calls use IOP flags, not newlib/POSIX flags.
           FIO_O_RDONLY is 1 while newlib O_RDONLY is 0. */
        fd = fileXioOpen(path, FIO_O_RDONLY, 0);
        if (fd < 0 && strncmp(path, "host:", 5) == 0)
        {
                char uri_path[1024];
                if (MainBuildHostIOPath(path, uri_path, (int)sizeof(uri_path)))
                {
                        printf("[hostfs-open] retry URI: %s\n", uri_path);
                        fd = fileXioOpen(uri_path, FIO_O_RDONLY, 0);
                }
        }
        return fd;
}

static int read_file_to_alloc(const char *path, void **out_buf, int *out_size)
{
        int fd = open_compressed_file(path);
        int size;
        int n;
        void *buf;
        if (fd < 0)
                return fd;

        size = fileXioLseek(fd, 0, FIO_SEEK_END);
        if (size <= 0)
        {
                fileXioClose(fd);
                return MINIZ_READ_IO_FAIL;
        }
        if (fileXioLseek(fd, 0, FIO_SEEK_SET) < 0)
        {
                fileXioClose(fd);
                return MINIZ_READ_IO_FAIL;
        }

        buf = malloc((size_t)size);
        if (!buf)
        {
                fileXioClose(fd);
                return MINIZ_READ_NO_MEMORY;
        }

        n = fileXioRead(fd, buf, size);
        fileXioClose(fd);

        if (n != size)
        {
                free(buf);
                return MINIZ_READ_IO_FAIL;
        }

        *out_buf = buf;
        *out_size = (int)size;
        return (int)size;
}

/* Walks the variable-length gzip header (RFC 1952 section 2.3) and
   returns the byte offset where the raw DEFLATE stream starts, or -1
   if the buffer doesn't look like a valid gzip stream. */
static int parse_gzip_header(const unsigned char *data, int len)
{
        unsigned char flags;
        int off;

        if (len < 10)
                return -1;
        if (data[0] != 0x1F || data[1] != 0x8B || data[2] != 8)
                return -1;

        flags = data[3];
        off = 10;

        if (flags & 0x04) /* FEXTRA */
        {
                int xlen;
                if (off + 2 > len) return -1;
                xlen = data[off] | (data[off + 1] << 8);
                off += 2 + xlen;
                if (off > len) return -1;
        }
        if (flags & 0x08) /* FNAME */
        {
                while (off < len && data[off] != 0) off++;
                if (off >= len) return -1;
                off++;
        }
        if (flags & 0x10) /* FCOMMENT */
        {
                while (off < len && data[off] != 0) off++;
                if (off >= len) return -1;
                off++;
        }
        if (flags & 0x02) /* FHCRC */
        {
                off += 2;
                if (off > len) return -1;
        }
        return off;
}

int MinizReadGZToBuffer(const char *path, void *out_buf, int out_max)
{
        void *gz_data = NULL;
        int gz_size = 0;
        int hdr;
        int deflate_len;
        size_t produced;

        if (!out_buf || out_max <= 0)
                return -1;

        if (read_file_to_alloc(path, &gz_data, &gz_size) <= 0)
                return -1;

        hdr = parse_gzip_header((const unsigned char *)gz_data, gz_size);
        if (hdr < 0 || gz_size <= hdr + 8)
        {
                free(gz_data);
                return -1;
        }

        /* The DEFLATE payload lives between [hdr .. gz_size-8); the
           trailing 8 bytes are the gzip CRC32 + ISIZE which miniz
           does not need. */
        deflate_len = gz_size - hdr - 8;

        produced = tinfl_decompress_mem_to_mem(
                out_buf, (size_t)out_max,
                (const unsigned char *)gz_data + hdr, (size_t)deflate_len,
                0 /* raw deflate, not zlib-wrapped */);

        free(gz_data);

        if (produced == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED)
                return -1;

        return (int)produced;
}

/* Only the main-thread ROM loader invokes this synchronous helper. Use one
   aligned, reusable block for both miniz's deflate input and the fileXio
   bounce buffer; during extraction miniz reads into this same block and
   consumes it before requesting another block. Stored entries and central
   directory reads copy from the block to their respective destinations. */
#define ZIP_READ_BLOCK (32 * 1024)
static unsigned char zip_read_block[ZIP_READ_BLOCK] __attribute__((aligned(64)));

typedef struct ZipFileReader
{
        int fd;
        int size;
        int pos;
        int io_failed;
} ZipFileReader;

static size_t zip_file_read(void *opaque, mz_uint64 offset, void *buffer, size_t bytes)
{
        ZipFileReader *reader = (ZipFileReader *)opaque;
        unsigned char *dst = (unsigned char *)buffer;
        size_t done = 0;

        if (offset > (mz_uint64)reader->size ||
            bytes > (mz_uint64)reader->size - offset)
                return 0;
        if (!bytes || (dst == zip_read_block && bytes > sizeof(zip_read_block)))
                return 0;
        if (reader->pos != (int)offset)
        {
                if (fileXioLseek(reader->fd, (int)offset, FIO_SEEK_SET) != (int)offset)
                {
                        reader->io_failed = 1;
                        reader->pos = -1;
                        return 0;
                }
                reader->pos = (int)offset;
        }
        while (done < bytes)
        {
                size_t remaining = bytes - done;
                int chunk = remaining > ZIP_READ_BLOCK ? ZIP_READ_BLOCK : (int)remaining;
                /* For inflate, miniz supplies our own input buffer. Preserve
                   partially read bytes if the driver returns a short read.
                   Other callers receive a bounded copy of each block. */
                unsigned char *target = dst == zip_read_block ? dst + done : zip_read_block;
                int n = fileXioRead(reader->fd, target, chunk);
                if (n <= 0 || n > chunk)
                {
                        reader->io_failed = 1;
                        reader->pos = -1;
                        break;
                }
                if (dst != zip_read_block)
                        memcpy(dst + done, target, (size_t)n);
                done += (size_t)n;
                reader->pos += n;
        }
        return done;
}

static int zip_error_result(const mz_zip_archive *zip, const ZipFileReader *reader, int fallback)
{
        if (reader->io_failed)
                return MINIZ_READ_IO_FAIL;
        if (zip->m_last_error == MZ_ZIP_ALLOC_FAILED)
                return MINIZ_READ_NO_MEMORY;
        if (zip->m_last_error == MZ_ZIP_FILE_READ_FAILED ||
            zip->m_last_error == MZ_ZIP_FILE_SEEK_FAILED)
                return MINIZ_READ_IO_FAIL;
        return fallback;
}

int MinizReadZipFirstMatch(const char *path,
                           void *out_buf,
                           int out_max,
                           char *out_filename,
                           int filename_max,
                           int (*name_filter)(const char *name))
{
        ZipFileReader reader;
        mz_zip_archive zip;
        mz_uint num_files;
        mz_uint i;
        int result = MINIZ_READ_NO_MATCH;
        int saw_match = 0;
        int saw_too_large = 0;

        if (!out_buf || out_max <= 0)
                return -1;

        reader.fd = open_compressed_file(path);
        if (reader.fd < 0)
                return reader.fd;
        reader.size = fileXioLseek(reader.fd, 0, FIO_SEEK_END);
        reader.pos = reader.size;
        reader.io_failed = 0;
        if (reader.size <= 0)
        {
                fileXioClose(reader.fd);
                return MINIZ_READ_IO_FAIL;
        }

        memset(&zip, 0, sizeof(zip));
        zip.m_pRead = zip_file_read;
        zip.m_pIO_opaque = &reader;
        /* Walk in central-directory order; no filename sort/index needed. */
        if (!mz_zip_reader_init(&zip, (mz_uint64)reader.size,
                                MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY))
        {
                result = zip_error_result(&zip, &reader, MINIZ_READ_BAD_ARCHIVE);
                printf("[zip-reader] init failed size=%d miniz=%d io=%d\n",
                       reader.size, (int)zip.m_last_error, reader.io_failed);
                fileXioClose(reader.fd);
                return result;
        }

        num_files = mz_zip_reader_get_num_files(&zip);
        for (i = 0; i < num_files; i++)
        {
                mz_zip_archive_file_stat st;
                if (!mz_zip_reader_file_stat(&zip, i, &st))
                        continue;
                if (st.m_is_directory)
                        continue;
                if (st.m_uncomp_size == 0)
                        continue;
                if (name_filter && !name_filter(st.m_filename))
                        continue;
                saw_match = 1;
                if (st.m_uncomp_size > (mz_uint64)out_max)
                {
                        saw_too_large = 1;
                        continue;
                }

                if (mz_zip_reader_extract_to_mem_no_alloc(
                                &zip, i, out_buf,
                                (size_t)st.m_uncomp_size, 0,
                                zip_read_block, sizeof(zip_read_block)))
                {
                        result = (int)st.m_uncomp_size;
                        if (out_filename && filename_max > 0)
                        {
                                strncpy(out_filename, st.m_filename, (size_t)(filename_max - 1));
                                out_filename[filename_max - 1] = '\0';
                        }
                        break;
                }
                else
                {
                        result = zip_error_result(&zip, &reader, MINIZ_READ_EXTRACT_FAIL);
                        if (result == MINIZ_READ_IO_FAIL || result == MINIZ_READ_NO_MEMORY)
                                break;
                }
        }

        if (result <= 0)
        {
                if (!saw_match)
                        result = MINIZ_READ_NO_MATCH;
                else if (saw_too_large && result == MINIZ_READ_NO_MATCH)
                        result = MINIZ_READ_TOO_LARGE;
        }

        if (result <= 0)
                printf("[zip-reader] extraction failed size=%d result=%d miniz=%d io=%d\n",
                       reader.size, result, (int)zip.m_last_error, reader.io_failed);
        mz_zip_reader_end(&zip);
        fileXioClose(reader.fd);
        return result;
}
