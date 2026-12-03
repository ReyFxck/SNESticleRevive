/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements memcard behavior for PlayStation 2 memory-card access.
 */

#include <kernel.h>
#include <libmc.h>
#define NEWLIB_PORT_AWARE
#include <fileXio.h>
#include <fileXio_rpc.h>
#undef NEWLIB_PORT_AWARE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "types.h"

#include "memcard.h"
#include "audio_log.h"

static Uint8 _MemCard_IconData[]={
#include "memcard_icon.inc"
};

static Bool _MemCard_bInitialized=FALSE;

/* PS2SDK extends the newlib errno table with EFORMAT. Keep the fallback
   for older SDK snapshots that expose the mcman result but not the name. */
#ifndef EFORMAT
#define EFORMAT 47
#endif

MemCardStatusE MemCardGetStatus(Int32 iPort)
{
	char Root[8];
	iox_stat_t Status;
	int Result;

	if (!_MemCard_bInitialized || iPort < 0 || iPort > 1)
	{
		return MEMCARD_STATUS_ERROR;
	}

	snprintf(Root, sizeof(Root), "mc%d:/", (int)iPort);
	memset(&Status, 0, sizeof(Status));
	Result = fileXioGetStat(Root, &Status);
	printf("MemCard: status('%s') -> %d\n", Root, Result);

	if (Result >= 0)
	{
		return MEMCARD_STATUS_READY;
	}

	if (Result == -EFORMAT)
	{
		return MEMCARD_STATUS_UNFORMATTED;
	}

	/* mcman maps no-card/detection failures to ENXIO. Treat the other
	   ordinary path/device failures as absent too; callers only need to
	   distinguish the destructive, user-actionable unformatted case. */
	if (Result == -ENXIO || Result == -ENODEV || Result == -ENOENT)
	{
		return MEMCARD_STATUS_NOT_PRESENT;
	}

	return MEMCARD_STATUS_ERROR;
}

Bool MemCardFormat(Int32 iPort)
{
	char Device[8];
	int Result;

	if (!_MemCard_bInitialized || iPort < 0 || iPort > 1)
	{
		return FALSE;
	}

	snprintf(Device, sizeof(Device), "mc%d:", (int)iPort);

	/* Use fileXio -> iomanX -> mcman's format operation. This deliberately
	   avoids libmc/mcInit: its separate MCSERV RPC bind can hang on the same
	   real-hardware/NetherSX2 setups for which all normal card I/O was moved
	   to newlib stdio in the first place. */
	Result = fileXioFormat(Device, NULL, NULL, 0);
	printf("MemCard: format('%s') -> %d\n", Device, Result);
	return Result >= 0 ? TRUE : FALSE;
}

/* Converte ASCII -> Shift-JIS fullwidth (2 bytes/char) no campo title do
   icon.sys.  O OSDSYS do PS2 exige SJIS: ASCII de 1 byte NAO aparece no
   browser da BIOS (era por isso que o nome nao saia).  Cobre espaco,
   0-9, A-Z, a-z (o que o titulo usa); o resto vira '?' fullwidth.
   Retorna o numero de BYTES escritos (2 * num. de chars). */
static int _TitleToSjis(unsigned char *pDst, size_t nCapacity, const char *pSrc)
{
	int n = 0;
	for (; *pSrc && (size_t)n + 2 < nCapacity; pSrc++)
	{
		unsigned char c = (unsigned char)*pSrc;
		unsigned short sj;

		if      (c == ' ')             sj = 0x8140;            /* espaco */
		else if (c >= '0' && c <= '9') sj = 0x824F + (c - '0');
		else if (c >= 'A' && c <= 'Z') sj = 0x8260 + (c - 'A');
		else if (c >= 'a' && c <= 'z') sj = 0x8281 + (c - 'a');
		else                           sj = 0x8148;            /* '?'    */

		pDst[n++] = (unsigned char)(sj >> 8);   /* lead byte (ex: 0x82) */
		pDst[n++] = (unsigned char)(sj & 0xFF); /* trail byte           */
	}
	return n;
}

static Bool _MemCardDirectoryExists(const char *pDir)
{
    struct stat st;
    return stat(pDir, &st) == 0 && S_ISDIR(st.st_mode);
}

static Bool _MemCardEnsureDirectory(const char *pDir)
{
    if (_MemCardDirectoryExists(pDir))
        return TRUE;
    if (mkdir(pDir, 0777) == 0)
        return TRUE;
    const int error = errno;
    /* Some drivers report existing directories via a generic error. Do not
       treat EEXIST alone as success: a regular file can occupy this path. */
    if (_MemCardDirectoryExists(pDir))
        return TRUE;
    DLog("[save-dir] failed path=%s errno=%d", pDir, error);
    return FALSE;
}

static Bool _MemCardFileHasSize(const char *pPath, size_t bytes)
{
    struct stat st;
    return stat(pPath, &st) == 0 && S_ISREG(st.st_mode) &&
           st.st_size >= 0 && (size_t)st.st_size == bytes;
}

int MemCardCreateSave(const char *pDir, const char *pTitle, Bool bForceWrite)
{
	int icon_size;
	char* icon_buffer;
	mcIcon icon_sys;
	char Path[256];
	Bool iconOK = TRUE;

	static iconIVECTOR bgcolor[4] = {
		{  68,  23, 116,  0 },
		{ 255, 255, 255,  0 },
		{ 255, 255, 255,  0 },
		{  68,  23, 116,  0 },
	};

	static iconFVECTOR lightdir[3] = {
		{ 0.5, 0.5, 0.5, 0.0 },
		{ 0.0,-0.4,-0.1, 0.0 },
		{-0.5,-0.5, 0.5, 0.0 },
	};

	static iconFVECTOR lightcol[3] = {
		{ 0.30, 0.30, 0.30, 0.00 },
		{ 0.35, 0.35, 0.35, 0.00 },
		{ 0.40, 0.40, 0.40, 0.00 },
	};

	/* Ambiente alto (0.55) para dar BRILHO uniforme em todas as faces -
	   inclusive as que nao encaram as luzes direcionais (laterais). */
	static iconFVECTOR ambient = { 0.55, 0.55, 0.55, 0.00 };

	printf("MemCard: CreateSave('%s', '%s', force=%d) init=%d\n",
	       pDir, pTitle, (int)bForceWrite, (int)_MemCard_bInitialized);

	if (!_MemCard_bInitialized)
	{
		DLog("[save-dir] not initialized path=%s", pDir);
		return -1;
	}

	if (!_MemCardEnsureDirectory(pDir))
	{
		return -1;
	}

	memset(&icon_sys, 0, sizeof(mcIcon));
	memcpy(icon_sys.head, "PS2D", 4);
	/* Titulo em Shift-JIS fullwidth (obrigatorio no OSDSYS). */
	_TitleToSjis((unsigned char *)&icon_sys.title, sizeof(icon_sys.title), pTitle);
	/* nlOffset = byte onde a 2a linha comeca.  "SNESticle Revive" = 16
	   chars * 2 bytes = 32 bytes; nlOffset=32 (= fim do texto) deixa
	   tudo numa LINHA SO' (2a linha vazia). */
	icon_sys.nlOffset = 32;
	icon_sys.trans = 0x60;
	memcpy(icon_sys.bgCol, bgcolor, sizeof(bgcolor));
	memcpy(icon_sys.lightDir, lightdir, sizeof(lightdir));
	memcpy(icon_sys.lightCol, lightcol, sizeof(lightcol));
	memcpy(icon_sys.lightAmbient, ambient, sizeof(ambient));
	strcpy((char *)icon_sys.view, "icon.icn");
	strcpy((char *)icon_sys.copy, "icon.icn");
	strcpy((char *)icon_sys.del, "icon.icn");

    /* Browser metadata is not a prerequisite for writing user data.
       Repair missing/truncated metadata without rewriting valid icons. */
    if (snprintf(Path, sizeof(Path), "%s/icon.sys", pDir) >= (int)sizeof(Path))
        return -1;
    if ((bForceWrite || !_MemCardFileHasSize(Path, sizeof(icon_sys))) &&
        !MemCardWriteFile(Path, (Uint8 *)&icon_sys, sizeof(icon_sys)))
        iconOK = FALSE;

    icon_size = sizeof(_MemCard_IconData);
    icon_buffer = (char *)_MemCard_IconData;
    if (snprintf(Path, sizeof(Path), "%s/icon.icn", pDir) >= (int)sizeof(Path))
        return -1;
    if ((bForceWrite || !_MemCardFileHasSize(Path, icon_size)) &&
        !MemCardWriteFile(Path, (Uint8 *)icon_buffer, icon_size))
        iconOK = FALSE;

    DLog("[save-dir] ready path=%s icons=%s", pDir, iconOK ? "ok" : "incomplete");
    return 0;
}

Bool MemCardEnsureSaveDirectory(const char *pDir)
{
    if (!pDir || !*pDir)
        return FALSE;
    if (strlen(pDir) == strlen("mc0:/SNESticle") &&
        pDir[0] == 'm' && pDir[1] == 'c' &&
        pDir[2] >= '0' && pDir[2] <= '7' &&
        !strcmp(pDir + 3, ":/SNESticle"))
        return MemCardCreateSave(pDir, "SNESticle Revive", FALSE) == 0;
    return _MemCardEnsureDirectory(pDir);
}

Bool MemCardCheckNewCard()
{
	/* Hot-swap detection used to rely on libmc's mcGetInfo + mcSync,
	   which talks to MCMAN/MCSERV over SIF RPC 0x80000400.  All other
	   memcard I/O in this build goes through newlib stdio + iomanX
	   (fopen / fwrite / fread / mkdir on mc0:/), which does NOT need
	   that RPC, so we drop the libmc dependency entirely.  Card-swap
	   detection mid-game is a nice-to-have, not a correctness
	   requirement, and skipping it makes the code work in environments
	   (NetherSX2, certain BIOS revisions) where the legacy MCMAN/MCSERV
	   RPC does not get registered. */
	return FALSE;
}

void MemCardInit()
{
	/* We used to call mcInit(MC_TYPE_MC) here.  mcInit's first action
	   is sceSifBindRpc(&g_cdata, 0x80000400, 0) in a do/while spin loop
	   that waits until g_cdata.server is non-NULL.  On NetherSX2 / on
	   real PS2 with the SCPH BIOS, RPC 0x80000400 is registered by the
	   IOP-side mcserv module; in our boot, ps2_drivers'
	   init_memcard_driver(true) loads sio2man.irx + mcman.irx +
	   mcserv.irx from its embedded buffers but - for reasons that are
	   still unclear (probably a clash with rom0:XSIO2MAN loaded later
	   in mainloop_iop.cpp) - the mcserv RPC server never registers, so
	   that do/while spin loop hangs forever.

	   We do not actually need libmc to read or write SRAM: the whole
	   memcard.cpp file now uses newlib stdio (fopen / fread / fwrite /
	   fclose / mkdir on mc0:/...), which goes through fileXio -> iomanX
	   -> mcman.irx and never touches the libmc RPC client.  So we just
	   declare the subsystem initialised and let actual file I/O
	   surface any remaining problems with concrete fopen errno values
	   instead of an infinite SifBindRpc spin. */
	printf("MemCard: stdio-only init (skipping libmc mcInit)\n");
	_MemCard_bInitialized = TRUE;
}

/* All memcard I/O now goes through newlib stdio (fopen/fread/fwrite/
   fclose). Once init_ps2_filesystem_driver() has run, mc paths of the
   form "mc0:/SNESticle/<rom>.srm" are handled by iomanX -> mcman.irx
   directly, which is the same path picodrive / OPL / uLE use and is
   much more reliable than the legacy rom0:FILEIO RPC the project
   used before (fioOpen / fioRead).

   In particular, with newlib stdio the SRAM read path actually
   returns the full requested byte count on the first try, instead of
   the partial / zero-byte reads we saw with fioRead on real hardware
   - which was the root cause of "save works but load does not". */

Bool MemCardWriteFile(const char *pPath, const Uint8 *pData, Uint32 nBytes)
{
	FILE *fp;
	size_t result;

	if (!_MemCard_bInitialized)
	{
		DLog("[save-write] not initialized path=%s", pPath);
		return FALSE;
	}

	fp = fopen(pPath, "wb");
	printf("MemCard: fopen-W('%s') -> %p\n", pPath, fp);
	if (!fp)
	{
		DLog("[save-write] open failed path=%s errno=%d", pPath, errno);
		return FALSE;
	}

    result = fwrite(pData, 1, nBytes, fp);
    int flushResult = fflush(fp);
    int closeResult = fclose(fp);
    Bool ok = result == nBytes && flushResult == 0 && closeResult == 0;
    DLog("[save-write] path=%s bytes=%u/%u flush=%d close=%d ok=%d",
         pPath, (unsigned)result, (unsigned)nBytes, flushResult, closeResult, (int)ok);
    return ok;
}

Bool MemCardReadFile(char *pPath, Uint8 *pData, Uint32 nBytes)
{
	FILE *fp;
	size_t result;

	printf("MemCard: ReadFile('%s', %u) init=%d\n",
	       pPath, (unsigned)nBytes, (int)_MemCard_bInitialized);

	if (!_MemCard_bInitialized)
	{
		printf("MemCard: Read skipped (not init): %s\n", pPath);
		return FALSE;
	}

	fp = fopen(pPath, "rb");
	printf("MemCard: fopen-R('%s') -> %p\n", pPath, fp);
	if (!fp)
	{
		DLog("[save-read] open failed path=%s errno=%d", pPath, errno);
		return FALSE;
	}

    /* A short/corrupt SRAM file must not partially overwrite the live
       cartridge RAM before the caller attempts the legacy fallback. */
    Uint8 *temporary = (Uint8 *)malloc(nBytes ? nBytes : 1);
    if (!temporary)
    {
        fclose(fp);
        return FALSE;
    }
    result = fread(temporary, 1, nBytes, fp);
    int readError = ferror(fp);
    int closeResult = fclose(fp);
    Bool ok = result == nBytes && !readError && closeResult == 0;
    if (ok)
        memcpy(pData, temporary, nBytes);
    free(temporary);
    DLog("[save-read] path=%s bytes=%u/%u ok=%d",
         pPath, (unsigned)result, (unsigned)nBytes, (int)ok);
    return ok;
}
