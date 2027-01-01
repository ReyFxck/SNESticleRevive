/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snppurender8 behavior for SNES picture processing.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "types.h"
#include "console.h"
#include "snppu.h"
#include "snppurender.h"
#include "snppuchrcache.h"
#include "snppuhires.h"
#include "snppubglinecache.h"
#include "snppuvramstamp.h"
#include "snppuoptcache.h"
#include "snppumode7.h"
#if CODE_PLATFORM == CODE_PS2 && defined(SNES_VU0_SHADOW) && SNES_VU0_SHADOW
#include "snppuvu0.h"
#include "profctr.h"
#endif
#include "rendersurface.h"
#include "snmask.h"
#include "prof.h"
#include "sndbglog.h"
#include "sntargetprofile.h"
#if CODE_PLATFORM == CODE_PS2
#include "ps2mem.h"
#define SNPPU_BG_PLANE_LOOKUP \
	((SnesChrLookupT *)PS2MEM_SNES_LOOKUP_ADDR)
#define SNPPU_BG_HFLIP_LOOKUP \
	((Uint8 (*)[256])(PS2MEM_SNES_LOOKUP_ADDR + \
		sizeof(_SnesPPU_PlaneLookup)))
#else
#define SNPPU_BG_PLANE_LOOKUP (_SnesPPU_PlaneLookup)
#define SNPPU_BG_HFLIP_LOOKUP (_SnesPPU_HFlipLookup)
#endif

#define SNPPU_BGPLANE_SIZE 48
#define SNPPURENDER_CHR64 (TRUE)
#ifndef SNPPU_BG_CACHE
#define SNPPU_BG_CACHE (TRUE)
#endif
#ifndef SNPPU_BG_CHR_CACHE
#define SNPPU_BG_CHR_CACHE (TRUE)
#endif
#ifndef SNPPU_BG_CHR_REPEAT_FINAL
#define SNPPU_BG_CHR_REPEAT_FINAL (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MODE0
#define SNPPU_BG_CACHE_MODE0 (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MODE3
#define SNPPU_BG_CACHE_MODE3 (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MODE1
#define SNPPU_BG_CACHE_MODE1 (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MODE5
#define SNPPU_BG_CACHE_MODE5 (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MOSAIC
#define SNPPU_BG_CACHE_MOSAIC (TRUE)
#endif
#ifndef SNPPU_BG_CACHE_MASKCLASS
#define SNPPU_BG_CACHE_MASKCLASS (TRUE)
#endif
#ifndef SNPPU_BG_COMPOSE_MASKCLASS
#define SNPPU_BG_COMPOSE_MASKCLASS (TRUE)
#endif
#ifndef SNPPU_OBJ_SKIP_EMPTY
#define SNPPU_OBJ_SKIP_EMPTY (TRUE)
#endif

#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
Bool g_RomLabOptCache = TRUE;
Bool g_RomLabEarlyBGCache = TRUE;
Bool g_RomLabBGBorrowPixels = TRUE;
Uint32 g_RomLabBGPixelCopies = 0, g_RomLabBGBorrowHits = 0;
Uint32 g_RomLabEarlyBGHits = 0;
Uint32 g_RomLabOptHits = 0, g_RomLabOptStores = 0, g_RomLabNormalMode2Hits = 0, g_RomLabOptMapHits = 0, g_RomLabOptMapBypass = 0;
#endif

static void _FetchMode7(Uint8 *pLine, SnesPPU *pPPU, Int32 iLine, SNMaskT *pPriority, SNMaskT *pOpaque, SNMaskT *pBG2);

#if !(CODE_PLATFORM == CODE_PS2 && defined(SNES_VU0_SHADOW) && SNES_VU0_SHADOW)
static SnesPPUMode7CacheT _SnesPPU_Mode7Cache _ALIGN(64);
#endif

#if SNPPU_OBJ_CACHE || SNPPU_BG_CHR_CACHE
static SnesPPUChrCacheT _SnesPPU_ChrCache _ALIGN(64);
#endif

#if SNPPU_BG_CACHE
typedef char SnesPPUBGLineWaysCheck[
	(SNPPU_BG_LINE_CACHE_WAYS == 1u ||
	 SNPPU_BG_LINE_CACHE_WAYS == 2u) ? 1 : -1];

struct SnesPPUBGLineCacheEntryT
{
	SnesPPUBGLineCacheKeyT Key;
	Uint32 uReady;
	/* Reuse bytes that were alignment padding: no cache-size increase. */
	Uint8 uMainMaskClass;
	Uint8 uSubMaskClass;
	#if SNPPU_BG_CACHE_PACKED_KEY
	Uint8 uKeyPad[34];
#else
	Uint8 uKeyPad[30];
#endif
	Uint8 uMain[SNPPU_BG_LINE_PIXELS];
	Uint8 uSubAlignPad[8];
	Uint8 uSub[SNPPU_BG_LINE_PIXELS];
	Uint8 uMainOpaque[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uMainPriority[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uSubOpaque[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uSubPriority[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uEntryPad[8];
};

typedef char SnesPPUBGLineEntrySizeCheck[
	(sizeof(SnesPPUBGLineCacheEntryT) == 12 * 64 &&
	 offsetof(SnesPPUBGLineCacheEntryT, uMain) % 16 == 0 &&
	 offsetof(SnesPPUBGLineCacheEntryT, uSub) % 16 == 0) ? 1 : -1];

/* A second normal-resolution way does not need the Mode 5 main/sub pair.
   Keeping only the one decoded plane cuts the extra way from 768 KiB to
   416 KiB while still covering split-screen Mode 1 games such as Top Gear. */
struct SnesPPUBGLineCacheNormalEntryT
{
	SnesPPUBGLineCacheKeyT Key;
	Uint32 uReady;
	Uint8 uMainMaskClass;
	#if SNPPU_BG_CACHE_PACKED_KEY
	Uint8 uKeyPad[35];
#else
	Uint8 uKeyPad[31];
#endif
	Uint8 uMain[SNPPU_BG_LINE_PIXELS];
	Uint8 uMainOpaque[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uMainPriority[SNPPU_BG_LINE_MASK_BYTES] _ALIGN(8);
	Uint8 uEntryPad[8];
};

typedef char SnesPPUBGLineNormalEntrySizeCheck[
	(sizeof(SnesPPUBGLineCacheNormalEntryT) == 416 &&
	 offsetof(SnesPPUBGLineCacheNormalEntryT, uMain) % 16 == 0) ? 1 : -1];

/* Four BGs by wrapped world scanline. Every renderer input in Key must match
   and any VRAM write advances Generation. A direct-map collision can only
   become a miss, never stale pixels. */
static SnesPPUBGLineCacheEntryT
	_SnesPPU_BGLineCache[4][SNPPU_BG_LINE_CACHE_LINES] _ALIGN(64);
#if SNPPU_BG_LINE_CACHE_WAYS > 1
static SnesPPUBGLineCacheNormalEntryT
	_SnesPPU_BGLineCacheNormal[4][SNPPU_BG_LINE_CACHE_LINES] _ALIGN(64);
static Uint8
	_SnesPPU_BGLineCacheVictim[4][SNPPU_BG_LINE_CACHE_LINES] _ALIGN(64);
#endif
static SnesPPUVramStampT _SnesPPU_BGLineVram;
#if SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
static SnesPPUOptLineEntry _SnesPPU_OptLines[2][256] _ALIGN(64);
static SnesPPUOptMapEntry _SnesPPU_OptMaps[2][256] _ALIGN(64);
static SnesPPUOptMapPolicy _SnesPPU_OptMapPolicy[2];
static SnesPPUOptPageMemo _SnesPPU_OptPageMemo;
static SnesPPUOptDependencyMemo _SnesPPU_OptDependencyMemo[2];
#endif

/* Renderer-local mask shift for the only range used by BG fine X (0..7).
   SNMaskSHL lives in another translation unit, so every cached BG restore and
   decoded row used to pay a function call even though this exact 5-qword
   operation is one of the hottest paths in Mode 1.  Keep the semantics
   byte-for-byte identical while allowing the EE compiler to inline it. */
enum
{
    SNPPU_BG_MASKCLASS_OPAQUE_ANY = 1u,
    SNPPU_BG_MASKCLASS_PRIORITY_ANY = 2u,
    SNPPU_BG_MASKCLASS_PRIORITY_SAME = 4u,
    SNPPU_BG_MASKCLASS_VALID = 8u,
    SNPPU_BG_MASKCLASS_OPAQUE_ALL = 16u
};

/* Classify the stored 40-byte masks once on a cache miss. Most Mode 1 hits
   are either fully transparent or use one priority class for the whole row.
   Those cases can avoid a 264-byte pixel copy and/or the second fine-X mask
   shift on every later hit. The final seven bytes are zero-padded by store. */
static inline __attribute__((always_inline)) Uint8 _SnesPPUClassifyBGLineMasks(
    const Uint8 *pOpaque, const Uint8 *pPriority)
{
    const Uint64 *pO = (const Uint64 *)pOpaque;
    const Uint64 *pP = (const Uint64 *)pPriority;
    Uint64 uOpaque = pO[0] | pO[1] | pO[2] | pO[3] | pO[4];
    Uint64 uPriority = pP[0] | pP[1] | pP[2] | pP[3] | pP[4];
    Uint64 uDiff = (pO[0] ^ pP[0]) | (pO[1] ^ pP[1]) |
                   (pO[2] ^ pP[2]) | (pO[3] ^ pP[3]) |
                   (pO[4] ^ pP[4]);
    Uint8 uClass = SNPPU_BG_MASKCLASS_VALID;
    if (uOpaque) uClass |= SNPPU_BG_MASKCLASS_OPAQUE_ANY;
    // All 264 meaningful bits, including the fine-X carrier byte.
    if ((pO[0] & pO[1] & pO[2] & pO[3]) == ~0ull &&
        pOpaque[32] == 0xffu)
        uClass |= SNPPU_BG_MASKCLASS_OPAQUE_ALL;
    if (uPriority) uClass |= SNPPU_BG_MASKCLASS_PRIORITY_ANY;
    if (uOpaque && !uDiff) uClass |= SNPPU_BG_MASKCLASS_PRIORITY_SAME;
    return uClass;
}

static inline __attribute__((always_inline)) void _SnesPPUMaskSHL(SNMaskT *pDestMask,
    const Uint8 *pSrcMask, Uint32 nBits)
{
    const Uint64 *pSrc = (const Uint64 *)pSrcMask;
    Uint64 uSrc0 = pSrc[0];
    Uint64 uSrc1 = pSrc[1];
    Uint64 uSrc2 = pSrc[2];
    Uint64 uSrc3 = pSrc[3];
    if (nBits == 0)
    {
        pDestMask->uMask64[0] = uSrc0;
        pDestMask->uMask64[1] = uSrc1;
        pDestMask->uMask64[2] = uSrc2;
        pDestMask->uMask64[3] = uSrc3;
        return;
    }

    const Uint64 uSrc4 = pSrc[4];
    const Uint32 nInvBits = 64u - nBits;
    pDestMask->uMask64[0] = (uSrc0 >> nBits) | (uSrc1 << nInvBits);
    pDestMask->uMask64[1] = (uSrc1 >> nBits) | (uSrc2 << nInvBits);
    pDestMask->uMask64[2] = (uSrc2 >> nBits) | (uSrc3 << nInvBits);
    pDestMask->uMask64[3] = (uSrc3 >> nBits) | (uSrc4 << nInvBits);
}

static void _MosaicBGPlanar(Uint8 *pLine, Int32 nTotalPixels, Uint32 uMosaic);

static inline __attribute__((always_inline)) void _SnesPPURestoreCachedMasksRaw(
    SNMaskT *pOpaqueDest, SNMaskT *pPriorityDest,
    const Uint8 *pOpaqueSrc, const Uint8 *pPrioritySrc,
    Uint32 uFineX, Uint8 uMaskClass)
{
#if SNPPU_BG_CACHE_MASKCLASS
    if (!(uMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY))
    {
#if SNDBG_LOG
        g_DbgBGLineMaskFastBlank++;
#endif
        SNMaskClear(pOpaqueDest);
        SNMaskClear(pPriorityDest);
        return;
    }
#endif

#if SNPPU_BG_CACHE_MASKCLASS
    if (uMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ALL)
        SNMaskSet(pOpaqueDest);
    else
#endif
        _SnesPPUMaskSHL(pOpaqueDest, pOpaqueSrc, uFineX);

#if SNPPU_BG_CACHE_MASKCLASS
    if (!(uMaskClass & SNPPU_BG_MASKCLASS_PRIORITY_ANY))
    {
#if SNDBG_LOG
        g_DbgBGLineMaskFastPriZero++;
#endif
        SNMaskClear(pPriorityDest);
        return;
    }
    if (uMaskClass & SNPPU_BG_MASKCLASS_PRIORITY_SAME)
    {
#if SNDBG_LOG
        g_DbgBGLineMaskFastPriSame++;
#endif
        SNMaskCopy(pPriorityDest, pOpaqueDest);
        return;
    }
#if SNDBG_LOG
    g_DbgBGLineMaskFastMixed++;
#endif
#endif

    _SnesPPUMaskSHL(pPriorityDest, pPrioritySrc, uFineX);
}

/* Cached pixels already contain horizontal mosaic; stored opacity/priority
   masks are the raw 33-cell carriers. Reapply the same post-shift mosaic as
   the miss path (otherwise transparency and priority disagree with pixels). */
static __attribute__((noinline)) void _SnesPPUApplyCachedMosaic(
    SNMaskT *pOpaqueDest, SNMaskT *pPriorityDest, Uint32 uMosaic)
{
    _MosaicBGPlanar(pOpaqueDest->uMask8, 256, uMosaic + 1);
    _MosaicBGPlanar(pPriorityDest->uMask8, 256, uMosaic + 1);
}

static inline __attribute__((always_inline)) void _SnesPPURestoreCachedMasks(
    SNMaskT *pOpaqueDest, SNMaskT *pPriorityDest,
    const Uint8 *pOpaqueSrc, const Uint8 *pPrioritySrc,
    Uint32 uFineX, Uint8 uMaskClass, Uint32 uMosaic)
{
    _SnesPPURestoreCachedMasksRaw(pOpaqueDest, pPriorityDest,
        pOpaqueSrc, pPrioritySrc, uFineX, uMaskClass);
    if (uMosaic)
    {
#if SNPPU_BG_CACHE_MASKCLASS
        if (!(uMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY) ||
            ((uMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ALL) &&
             (!(uMaskClass & SNPPU_BG_MASKCLASS_PRIORITY_ANY) ||
              (uMaskClass & SNPPU_BG_MASKCLASS_PRIORITY_SAME))))
            return;
#endif
        _SnesPPUApplyCachedMosaic(pOpaqueDest, pPriorityDest, uMosaic);
    }
}

/* Cache pixels are immutable until composition of this scanline completes.
   Only the mask planes are materialized in scratch. Keep the descriptors
   valid, but mark the absent scratch pixels so an identical-state or
   fine-X-only fallback cannot accidentally consume the previous row. */
static inline __attribute__((always_inline)) Bool _SnesPPUSelectCachedPixels(
    SnesRender8pInfoT *render, Uint32 bg, const Uint8 **composePixels,
    const Uint8 *pixels, Uint8 maskClass, Bool copy, Bool eligible)
{
    if (!copy || !eligible) return copy;
#if SNPPU_BG_CACHE_MASKCLASS
    if (!(maskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY)) return copy;
#else
    (void)maskClass;
#endif
#if SNPPU_BG_CACHE_BORROW_PIXELS
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
    if (g_RomLabBGBorrowPixels)
#endif
    {
        composePixels[bg] = pixels;
        render->BGBorrowedMask |= (1u << bg);
#if SNDBG_LOG
        ++g_DbgBGLineBorrowed;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
        ++g_RomLabBGBorrowHits;
#endif
        return FALSE;
    }
#else
    (void)render; (void)bg; (void)composePixels; (void)pixels;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
    ++g_RomLabBGPixelCopies;
#endif
    return copy;
}

static _INLINE Bool _SnesPPURestoreBGLine(
	SnesPPUBGLineCacheEntryT *pEntry, SnesRender8pInfoT *pRenderInfo,
	Uint32 iBG, Bool bHiresPair, Uint32 uFineX, Bool bCopyPixels, Uint32 uMosaic)
{
	Uint32 iSubPlane = iBG + 2u;

	/* Fine-X-only reloads leave the same CHR bytes resident in BGPlanes.
	   A fully transparent cached row never consumes its pixel bytes later, so
	   skip that 264-byte copy as well as both shifts. */
#if SNPPU_BG_CACHE_MASKCLASS
	if (bCopyPixels && (pEntry->uMainMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY))
#else
	if (bCopyPixels)
#endif
		SnesPPUBGLineCacheCopyPixels((Uint8 *)pRenderInfo->BGPlanes[iBG], pEntry->uMain);
	_SnesPPURestoreCachedMasks(
		&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
		&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
		pEntry->uMainOpaque, pEntry->uMainPriority, uFineX,
		pEntry->uMainMaskClass, uMosaic);
	pRenderInfo->BGMaskClass[iBG] = pEntry->uMainMaskClass;
	if (bHiresPair)
	{
#if SNPPU_BG_CACHE_MASKCLASS
		if (bCopyPixels && (pEntry->uSubMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY))
#else
		if (bCopyPixels)
#endif
			SnesPPUBGLineCacheCopyPixels((Uint8 *)pRenderInfo->BGPlanes[iSubPlane], pEntry->uSub);
		_SnesPPURestoreCachedMasks(
			&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_OPAQUE],
			&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_PRI],
			pEntry->uSubOpaque, pEntry->uSubPriority, uFineX,
			pEntry->uSubMaskClass, uMosaic);
		pRenderInfo->BGMaskClass[iSubPlane] = pEntry->uSubMaskClass;
	}
	return TRUE;
}

static _INLINE void _SnesPPUStoreBGLine(
	SnesPPUBGLineCacheEntryT *pEntry, SnesRender8pInfoT *pRenderInfo,
	Uint32 iBG, Bool bHiresPair, const Uint8 *pMainOpaque,
	const Uint8 *pMainPriority, const Uint8 *pSubOpaque,
	const Uint8 *pSubPriority)
{
	Uint32 iSubPlane = iBG + 2u;

	SnesPPUBGLineCacheCopyPixels(pEntry->uMain, (Uint8 *)pRenderInfo->BGPlanes[iBG]);
	SnesPPUBGLineCacheStoreMask(pEntry->uMainOpaque, pMainOpaque);
	SnesPPUBGLineCacheStoreMask(pEntry->uMainPriority, pMainPriority);
#if SNPPU_BG_CACHE_MASKCLASS
	pEntry->uMainMaskClass = _SnesPPUClassifyBGLineMasks(
		pEntry->uMainOpaque, pEntry->uMainPriority);
	pEntry->uSubMaskClass = 0;
#else
	pEntry->uMainMaskClass = SNPPU_BG_MASKCLASS_OPAQUE_ANY |
		SNPPU_BG_MASKCLASS_PRIORITY_ANY;
	pEntry->uSubMaskClass = 0;
#endif
	if (bHiresPair)
	{
		SnesPPUBGLineCacheCopyPixels(pEntry->uSub, (Uint8 *)pRenderInfo->BGPlanes[iSubPlane]);
		SnesPPUBGLineCacheStoreMask(pEntry->uSubOpaque, pSubOpaque);
		SnesPPUBGLineCacheStoreMask(pEntry->uSubPriority, pSubPriority);
#if SNPPU_BG_CACHE_MASKCLASS
		pEntry->uSubMaskClass = _SnesPPUClassifyBGLineMasks(
			pEntry->uSubOpaque, pEntry->uSubPriority);
#else
		pEntry->uSubMaskClass = SNPPU_BG_MASKCLASS_OPAQUE_ANY |
			SNPPU_BG_MASKCLASS_PRIORITY_ANY;
#endif
	}

	pRenderInfo->BGMaskClass[iBG] = pEntry->uMainMaskClass;
	if (bHiresPair) pRenderInfo->BGMaskClass[iSubPlane] = pEntry->uSubMaskClass;
	pEntry->uReady = TRUE;
}

#if SNPPU_BG_LINE_CACHE_WAYS > 1
static _INLINE void _SnesPPURestoreBGLineNormal(
	SnesPPUBGLineCacheNormalEntryT *pEntry,
	SnesRender8pInfoT *pRenderInfo, Uint32 iBG, Uint32 uFineX, Bool bCopyPixels, Uint32 uMosaic)
{
#if SNPPU_BG_CACHE_MASKCLASS
	if (bCopyPixels && (pEntry->uMainMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY))
#else
	if (bCopyPixels)
#endif
		SnesPPUBGLineCacheCopyPixels((Uint8 *)pRenderInfo->BGPlanes[iBG], pEntry->uMain);
	_SnesPPURestoreCachedMasks(
		&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
		&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
		pEntry->uMainOpaque, pEntry->uMainPriority, uFineX,
		pEntry->uMainMaskClass, uMosaic);
	pRenderInfo->BGMaskClass[iBG] = pEntry->uMainMaskClass;
}

static _INLINE void _SnesPPUStoreBGLineNormal(
	SnesPPUBGLineCacheNormalEntryT *pEntry,
	SnesRender8pInfoT *pRenderInfo, Uint32 iBG,
	const Uint8 *pMainOpaque, const Uint8 *pMainPriority)
{
	SnesPPUBGLineCacheCopyPixels(pEntry->uMain, (Uint8 *)pRenderInfo->BGPlanes[iBG]);
	SnesPPUBGLineCacheStoreMask(pEntry->uMainOpaque, pMainOpaque);
	SnesPPUBGLineCacheStoreMask(pEntry->uMainPriority, pMainPriority);
#if SNPPU_BG_CACHE_MASKCLASS
	pEntry->uMainMaskClass = _SnesPPUClassifyBGLineMasks(
		pEntry->uMainOpaque, pEntry->uMainPriority);
#else
	pEntry->uMainMaskClass = SNPPU_BG_MASKCLASS_OPAQUE_ANY |
		SNPPU_BG_MASKCLASS_PRIORITY_ANY;
#endif
	pRenderInfo->BGMaskClass[iBG] = pEntry->uMainMaskClass;
	pEntry->uReady = TRUE;
}
#endif
#endif

void SnesPPUInvalidateChrCache(Uint32 uWordAddress, Uint32 nWords)
{
#if !(CODE_PLATFORM == CODE_PS2 && defined(SNES_VU0_SHADOW) && SNES_VU0_SHADOW)
    _SnesPPU_Mode7Cache.Invalidate(uWordAddress, nWords);
#endif
#if SNPPU_OBJ_CACHE || SNPPU_BG_CHR_CACHE
	Uint32 nInvalidated2 = 0;
	Uint32 nInvalidated4 = 0;
	Uint32 nInvalidated8 = 0;
	SnesPPUChrCacheInvalidateRangeDetailed(&_SnesPPU_ChrCache,
		uWordAddress, nWords, &nInvalidated2, &nInvalidated4, &nInvalidated8);
#if SNDBG_LOG
#if SNPPU_OBJ_CACHE
	g_DbgObjCacheInvalidations += nInvalidated4;
#endif
#if SNPPU_BG_CHR_CACHE
	g_DbgBGChrCacheInvalidations += nInvalidated2 + nInvalidated4 + nInvalidated8;
#endif
#endif
#endif
#if SNPPU_BG_CACHE
	/* Invalidate only BG dependency regions, including tilemap and CHR.
	   Writes to an unrelated OBJ upload must not discard every decoded BG.
	   Counter wrap clears entries before any old stamp could become valid. */
	if (_SnesPPU_BGLineVram.Invalidate(uWordAddress, nWords))
	{
		memset(_SnesPPU_BGLineCache, 0, sizeof(_SnesPPU_BGLineCache));
#if SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
        memset(_SnesPPU_OptLines, 0, sizeof(_SnesPPU_OptLines));
        memset(_SnesPPU_OptMaps, 0, sizeof(_SnesPPU_OptMaps));
        memset(_SnesPPU_OptMapPolicy, 0, sizeof(_SnesPPU_OptMapPolicy));
        memset(&_SnesPPU_OptPageMemo, 0, sizeof(_SnesPPU_OptPageMemo));
        memset(_SnesPPU_OptDependencyMemo, 0, sizeof(_SnesPPU_OptDependencyMemo));
#endif
#if SNPPU_BG_LINE_CACHE_WAYS > 1
		memset(_SnesPPU_BGLineCacheNormal, 0,
			sizeof(_SnesPPU_BGLineCacheNormal));
#endif
	}
#endif
#if !(SNPPU_OBJ_CACHE || SNPPU_BG_CHR_CACHE || SNPPU_BG_CACHE)
	(void)uWordAddress;
	(void)nWords;
#endif
	SnesPPUInvalidateOutputCache();
}

#if  !SNPPURENDER_CHR64

static Uint32 _SnesPPU_Tile2PalLookup[16]=
{
0x00000000 + 0x04040404 * 0,
0x00000000 + 0x04040404 * 1,
0x00000000 + 0x04040404 * 2,
0x00000000 + 0x04040404 * 3,
0x00000000 + 0x04040404 * 4,
0x00000000 + 0x04040404 * 5,
0x00000000 + 0x04040404 * 6,
0x00000000 + 0x04040404 * 7,
0x00000000 + 0x04040404 * 0,
0x00000000 + 0x04040404 * 1,
0x00000000 + 0x04040404 * 2,
0x00000000 + 0x04040404 * 3,
0x00000000 + 0x04040404 * 4,
0x00000000 + 0x04040404 * 5,
0x00000000 + 0x04040404 * 6,
0x00000000 + 0x04040404 * 7,
};

static Uint32 _SnesPPU_Tile4PalLookup[16]=
{
0x00000000 + 0x10101010 * 0,
0x00000000 + 0x10101010 * 1,
0x00000000 + 0x10101010 * 2,
0x00000000 + 0x10101010 * 3,
0x00000000 + 0x10101010 * 4,
0x00000000 + 0x10101010 * 5,
0x00000000 + 0x10101010 * 6,
0x00000000 + 0x10101010 * 7,
0x00000000 + 0x10101010 * 0,
0x00000000 + 0x10101010 * 1,
0x00000000 + 0x10101010 * 2,
0x00000000 + 0x10101010 * 3,
0x00000000 + 0x10101010 * 4,
0x00000000 + 0x10101010 * 5,
0x00000000 + 0x10101010 * 6,
0x00000000 + 0x10101010 * 7
};

#else

static Uint64 _SnesPPU_Tile2PalLookup64[4][16]=
{
	{
		0x00000000 + 0x0404040404040404 * 0,
		0x00000000 + 0x0404040404040404 * 1,
		0x00000000 + 0x0404040404040404 * 2,
		0x00000000 + 0x0404040404040404 * 3,
		0x00000000 + 0x0404040404040404 * 4,
		0x00000000 + 0x0404040404040404 * 5,
		0x00000000 + 0x0404040404040404 * 6,
		0x00000000 + 0x0404040404040404 * 7,
		0x00000000 + 0x0404040404040404 * 0,
		0x00000000 + 0x0404040404040404 * 1,
		0x00000000 + 0x0404040404040404 * 2,
		0x00000000 + 0x0404040404040404 * 3,
		0x00000000 + 0x0404040404040404 * 4,
		0x00000000 + 0x0404040404040404 * 5,
		0x00000000 + 0x0404040404040404 * 6,
		0x00000000 + 0x0404040404040404 * 7,
	},
	{
		0x2020202020202020 + 0x0404040404040404 * 0,
		0x2020202020202020 + 0x0404040404040404 * 1,
		0x2020202020202020 + 0x0404040404040404 * 2,
		0x2020202020202020 + 0x0404040404040404 * 3,
		0x2020202020202020 + 0x0404040404040404 * 4,
		0x2020202020202020 + 0x0404040404040404 * 5,
		0x2020202020202020 + 0x0404040404040404 * 6,
		0x2020202020202020 + 0x0404040404040404 * 7,
		0x2020202020202020 + 0x0404040404040404 * 0,
		0x2020202020202020 + 0x0404040404040404 * 1,
		0x2020202020202020 + 0x0404040404040404 * 2,
		0x2020202020202020 + 0x0404040404040404 * 3,
		0x2020202020202020 + 0x0404040404040404 * 4,
		0x2020202020202020 + 0x0404040404040404 * 5,
		0x2020202020202020 + 0x0404040404040404 * 6,
		0x2020202020202020 + 0x0404040404040404 * 7,
	},
	{
		0x4040404040404040 + 0x0404040404040404 * 0,
		0x4040404040404040 + 0x0404040404040404 * 1,
		0x4040404040404040 + 0x0404040404040404 * 2,
		0x4040404040404040 + 0x0404040404040404 * 3,
		0x4040404040404040 + 0x0404040404040404 * 4,
		0x4040404040404040 + 0x0404040404040404 * 5,
		0x4040404040404040 + 0x0404040404040404 * 6,
		0x4040404040404040 + 0x0404040404040404 * 7,
		0x4040404040404040 + 0x0404040404040404 * 0,
		0x4040404040404040 + 0x0404040404040404 * 1,
		0x4040404040404040 + 0x0404040404040404 * 2,
		0x4040404040404040 + 0x0404040404040404 * 3,
		0x4040404040404040 + 0x0404040404040404 * 4,
		0x4040404040404040 + 0x0404040404040404 * 5,
		0x4040404040404040 + 0x0404040404040404 * 6,
		0x4040404040404040 + 0x0404040404040404 * 7,
	},
	{
		0x6060606060606060 + 0x0404040404040404 * 0,
		0x6060606060606060 + 0x0404040404040404 * 1,
		0x6060606060606060 + 0x0404040404040404 * 2,
		0x6060606060606060 + 0x0404040404040404 * 3,
		0x6060606060606060 + 0x0404040404040404 * 4,
		0x6060606060606060 + 0x0404040404040404 * 5,
		0x6060606060606060 + 0x0404040404040404 * 6,
		0x6060606060606060 + 0x0404040404040404 * 7,
		0x6060606060606060 + 0x0404040404040404 * 0,
		0x6060606060606060 + 0x0404040404040404 * 1,
		0x6060606060606060 + 0x0404040404040404 * 2,
		0x6060606060606060 + 0x0404040404040404 * 3,
		0x6060606060606060 + 0x0404040404040404 * 4,
		0x6060606060606060 + 0x0404040404040404 * 5,
		0x6060606060606060 + 0x0404040404040404 * 6,
		0x6060606060606060 + 0x0404040404040404 * 7,
	},
};

static Uint64 _SnesPPU_Tile4PalLookup64[16]=
{
0x00000000 + 0x1010101010101010 * 0,
0x00000000 + 0x1010101010101010 * 1,
0x00000000 + 0x1010101010101010 * 2,
0x00000000 + 0x1010101010101010 * 3,
0x00000000 + 0x1010101010101010 * 4,
0x00000000 + 0x1010101010101010 * 5,
0x00000000 + 0x1010101010101010 * 6,
0x00000000 + 0x1010101010101010 * 7,
0x00000000 + 0x1010101010101010 * 0,
0x00000000 + 0x1010101010101010 * 1,
0x00000000 + 0x1010101010101010 * 2,
0x00000000 + 0x1010101010101010 * 3,
0x00000000 + 0x1010101010101010 * 4,
0x00000000 + 0x1010101010101010 * 5,
0x00000000 + 0x1010101010101010 * 6,
0x00000000 + 0x1010101010101010 * 7
};

#endif

static Uint32 _SnesPPU_Obj4PalLookup[8]=
{
	0x80808080 + 0x10101010 * 0,
	0x80808080 + 0x10101010 * 1,
	0x80808080 + 0x10101010 * 2,
	0x80808080 + 0x10101010 * 3,
	0x80808080 + 0x10101010 * 4,
	0x80808080 + 0x10101010 * 5,
	0x80808080 + 0x10101010 * 6,
	0x80808080 + 0x10101010 * 7
};

struct SNPPUBg8FlipT
{
	Uint32  uFlipXOR;
	Uint8   *pFlipLookup;
	SnesChrLookupT *pLookup;
	Uint32	pad;
};

static SNPPUBg8FlipT _FlipTable8[4]=
{
	{0, SNPPU_BG_HFLIP_LOOKUP[1], &SNPPU_BG_PLANE_LOOKUP[0]},
	{0, SNPPU_BG_HFLIP_LOOKUP[0], &SNPPU_BG_PLANE_LOOKUP[1]},
	{7, SNPPU_BG_HFLIP_LOOKUP[1], &SNPPU_BG_PLANE_LOOKUP[0]},
	{7, SNPPU_BG_HFLIP_LOOKUP[0], &SNPPU_BG_PLANE_LOOKUP[1]}
};

static void _MosaicBG8(Uint8 *pLine, Int32 nPixels, Uint32 uMosaic)
{
	Int32 nMosaic;

	PROF_ENTER("MosiacBG8");

	switch (uMosaic)
	{
	case 2:
		while (nPixels > 0)
		{
			Uint8 uData0, uData1, uData2, uData3;
			uData0 = pLine[0];
			uData1 = pLine[2];
			uData2 = pLine[4];
			uData3 = pLine[6];
			pLine[1] = uData0;
			pLine[3] = uData1;
			pLine[5] = uData2;
			pLine[7] = uData3;
			pLine+=8;
			nPixels-=8;
		}
		break;

	default:
		while (nPixels > 0)
		{
			Uint8 uData;

			uData = pLine[0];
			nMosaic = uMosaic;

			while (nPixels > 0 && nMosaic > 0)
			{
				pLine[0] = uData;
				pLine++;
				nPixels--;
				nMosaic--;
			}
		}
		break;

	}

	PROF_LEAVE("MosiacBG8");
}

static void _MosaicBGPlanar(Uint8 *pLine, Int32 nTotalPixels, Uint32 uMosaic)
{
	Int32 nMosaic;
	Int32 nPixels=0;

	PROF_ENTER("MosiacBGPlanar");

	switch (uMosaic)
	{
	case 2:
		while (nTotalPixels > 0)
		{
			Uint8 uData;
			uData = pLine[0];
			uData &= 0x55;
			uData|= uData << 1;
			pLine[0] = uData;
			nTotalPixels -= 8;
			pLine++;
		}
		break;

	default:
		while (nPixels < nTotalPixels)
		{
			Uint8 uData;

			uData = (pLine[nPixels/8]>>(nPixels&7)) & 1;
			nMosaic = uMosaic;

			if (uData)
			{
				while (nPixels < nTotalPixels && nMosaic > 0)
				{
					pLine[nPixels/8] |= 1<<(nPixels&7);
					nPixels++;
					nMosaic--;
				}
			} else
			{
				while (nPixels < nTotalPixels && nMosaic > 0)
				{
					pLine[nPixels/8] &= ~(1<<(nPixels&7));
					nPixels++;
					nMosaic--;
				}
			}
		}
	}
	PROF_LEAVE("MosiacBGPlanar");
}

// render 8

void _ClearLine8(Uint8 *pLine8, Uint8 *pLineP, Int32 nPixels, Uint8 uColor, Uint32 uBGMask)
{
	if (nPixels > 0)
	{
		/* As duas saidas sao planos de bytes. O Makefile desliga a
		   transformacao automatica de loops em memset, entao a chamada
		   explicita usa a rotina otimizada do PS2SDK. */
		memset(pLine8, uColor, (size_t)nPixels);
		memset(pLineP, (Uint8)uBGMask, (size_t)nPixels);
	}
}

void _ClearLine8(Uint8 *pLine8, Int32 nPixels, Uint8 uColor)
{
	if (nPixels > 0)
		memset(pLine8, uColor, (size_t)nPixels);
}

#if !SNPPURENDER_CHR64

static void _FetchCHR2(Uint16 *pVram, Uint32 uBaseAddr, SnesRenderTileT *pTiles, Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask)
{
	SNPPUBg8FlipT *pFlip;

	PROF_ENTER("_FetchCHR2");
	while (nTiles > 0)
	{
		SnesPPUTile2T *pTile2;
		Uint32 uTileAddr;
		Uint32 uPlane0, uPlane1;
		Uint32 uTile0, uTile1;
		Uint32 uMask;
		SnesChrLookupT *pLookup;
		Uint8 *pHFlip;

		pFlip = &_FlipTable8[pTiles->uFlip];

		// calculate tile address
		uTileAddr = (uBaseAddr + pTiles->uTile * 8) & 0x7FFF;

		// get pointer to tile data (y flipped)
		pTile2 = (SnesPPUTile2T *)(pVram + uTileAddr + (uScrollY ^ pFlip->uFlipXOR));

		// get tile plane bits
		uPlane0 = pTile2->uPlane01[0][0];
		uPlane1 = pTile2->uPlane01[0][1];

		pLookup = pFlip->pLookup;
		pHFlip  = pFlip->pFlipLookup;

		uMask = uPlane0 | uPlane1;
		uMask = pHFlip[uMask];

		pMask[ 0] = uMask;
		pMask[SNPPU_BGPLANE_SIZE] = (pTiles->uPal & 8) ? uMask : 0;
		pMask++;

		// get palette bits
		uTile0  =
		uTile1  = _SnesPPU_Tile2PalLookup[pTiles->uPal];

		// decode tile
		uTile0 |= (*pLookup)[uPlane0][0] << 0;
		uTile1 |= (*pLookup)[uPlane0][1] << 0;

		uTile0 |= (*pLookup)[uPlane1][0] << 1;
		uTile1 |= (*pLookup)[uPlane1][1] << 1;

		// store tile data
		((Uint32 *)pDest)[0] = uTile0;
		((Uint32 *)pDest)[1] = uTile1;

		pDest+=8;
		pTiles++;
		nTiles--;
	}
	PROF_LEAVE("_FetchCHR2");

}

static void _FetchCHR4(Uint16 *pVram, Uint32 uBaseAddr, SnesRenderTileT *pTiles, Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask)
{
	SNPPUBg8FlipT *pFlip;

	PROF_ENTER("_FetchCHR4");

	while (nTiles > 0)
	{
		SnesPPUTile4T *pTile4;
		Uint32 uTileAddr;
		Uint32 uPlane0, uPlane1, uPlane2, uPlane3;
		Uint32 uTile0, uTile1;
		Uint32 uMask;
		SnesChrLookupT *pLookup;
		Uint8 *pHFlip;

		pFlip = &_FlipTable8[pTiles->uFlip];

		// calculate tile address
		uTileAddr = (uBaseAddr + pTiles->uTile * 16) & 0x7FFF;

		// get pointer to tile data (y flipped)
		pTile4 = (SnesPPUTile4T *)(pVram + uTileAddr + (uScrollY ^ pFlip->uFlipXOR));

		// get tile plane bits
		uPlane0 = pTile4->uPlane01[0][0];
		uPlane1 = pTile4->uPlane01[0][1];
		uPlane2 = pTile4->uPlane23[0][0];
		uPlane3 = pTile4->uPlane23[0][1];

		pLookup = pFlip->pLookup;
		pHFlip  = pFlip->pFlipLookup;

		// create mask
		uMask = uPlane0 | uPlane1 | uPlane2 | uPlane3;
		uMask = pHFlip[uMask];

		pMask[ 0] = uMask;
		pMask[SNPPU_BGPLANE_SIZE] = (pTiles->uPal & 8) ? uMask : 0;
		pMask++;

		// get palette bits
		uTile0  =
		uTile1  = _SnesPPU_Tile4PalLookup[pTiles->uPal];

		// decode tile
		uTile0 |= (*pLookup)[uPlane0][0] << 0;
		uTile1 |= (*pLookup)[uPlane0][1] << 0;

		uTile0 |= (*pLookup)[uPlane1][0] << 1;
		uTile1 |= (*pLookup)[uPlane1][1] << 1;

		uTile0 |= (*pLookup)[uPlane2][0] << 2;
		uTile1 |= (*pLookup)[uPlane2][1] << 2;

		uTile0 |= (*pLookup)[uPlane3][0] << 3;
		uTile1 |= (*pLookup)[uPlane3][1] << 3;

		// store tile data
		((Uint32 *)pDest)[0] = uTile0;
		((Uint32 *)pDest)[1] = uTile1;

		pDest+=8;
		pTiles++;
		nTiles--;
	}
	PROF_LEAVE("_FetchCHR4");
}

static void _FetchCHR(Uint8 *pLine, SnesPPU *pPPU, const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine,Uint8 *pMask)
{
	Uint32 uScrollY;
	const SnesPPURegsT *pRegs = pPPU->GetRegs();

	iLine = _SnesPPUVerticalFetchLine(
		iLine, pBGInfo->uMosaic, (Uint8)(pRegs->bgmode & 7),
		(pRegs->setini & SNESPPU_SETINI_INTERLACE) ? TRUE : FALSE,
		pPPU->GetField());

	uScrollY = pBGInfo->uScrollY + iLine;
	switch (pBGInfo->uBitDepth)
	{
	case 2:
		// fetch chr (2-bit)
		_FetchCHR2(pPPU->GetVramPtr(0), pBGInfo->uChrAddr, pTiles, nTiles, uScrollY & 7, pLine, pMask);
		break;
	case 4:
		// fetch chr (4-bit)
		_FetchCHR4(pPPU->GetVramPtr(0), pBGInfo->uChrAddr, pTiles, nTiles, uScrollY & 7, pLine, pMask);
		break;
	}

	if (pBGInfo->uMosaic > 0)
	{
		_MosaicBG8(pLine + (pBGInfo->uScrollX & 7), 256, pBGInfo->uMosaic + 1);
	}

}

#else

static _INLINE void _FetchPhysicalCHR2Row(
	const Uint16 *pVram, Uint32 uRowAddr, Bool bHFlip,
	Uint64 *pData, Uint32 *pOpaque)
{
#if SNPPU_BG_CHR_CACHE
	if (SnesPPUChrCacheLookup2(&_SnesPPU_ChrCache, uRowAddr,
		bHFlip, pData, pOpaque))
	{
#if SNDBG_LOG
		g_DbgBGChrCacheHits++;
#endif
		return;
	}
#if SNDBG_LOG
	g_DbgBGChrCacheMisses++;
#endif
#elif SNDBG_LOG
	g_DbgBGChrCacheBypasses++;
#endif
	{
		const SnesPPUTile2T *pTile2 =
			(const SnesPPUTile2T *)(pVram + (uRowAddr & 0x7FFFu));
		const SnesChrLookup64T *pLookup =
			(const SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[0];
		Uint32 p0 = pTile2->uPlane01[0][0];
		Uint32 p1 = pTile2->uPlane01[0][1];
		const Uint32 planes = p0 | p1;
		Uint64 uData = planes ? (*pLookup)[p0] | ((*pLookup)[p1] << 1) : 0;
		Uint32 uOpaque = planes ? SNPPU_BG_HFLIP_LOOKUP[1][planes] : 0;

#if SNPPU_BG_CHR_CACHE
		SnesPPUChrCacheStore2(&_SnesPPU_ChrCache, uRowAddr,
			uData, uOpaque);
#endif
		if (bHFlip)
			SnesPPUChrCacheFlipRow(&uData, &uOpaque);
		*pData = uData;
		*pOpaque = uOpaque;
	}
}

static _INLINE void _FetchPhysicalCHR4Row(
	const Uint16 *pVram, Uint32 uRowAddr, Bool bHFlip,
	Uint64 *pData, Uint32 *pOpaque)
{
#if SNPPU_BG_CHR_CACHE
	if (SnesPPUChrCacheLookup4(&_SnesPPU_ChrCache, uRowAddr,
		bHFlip, pData, pOpaque))
	{
#if SNDBG_LOG
		g_DbgBGChrCacheHits++;
#endif
		return;
	}
#if SNDBG_LOG
	g_DbgBGChrCacheMisses++;
#endif
#elif SNDBG_LOG
	g_DbgBGChrCacheBypasses++;
#endif
	{
		const SnesPPUTile4T *pTile4 =
			(const SnesPPUTile4T *)(pVram + (uRowAddr & 0x7FFFu));
		const SnesChrLookup64T *pLookup =
			(const SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[0];
		Uint32 p0 = pTile4->uPlane01[0][0];
		Uint32 p1 = pTile4->uPlane01[0][1];
		Uint32 p2 = pTile4->uPlane23[0][0];
		Uint32 p3 = pTile4->uPlane23[0][1];
		const Uint32 planes = p0 | p1 | p2 | p3;
		Uint64 uData = planes ?
			((*pLookup)[p0] |
			((*pLookup)[p1] << 1) |
			((*pLookup)[p2] << 2) |
			((*pLookup)[p3] << 3)) : 0;
		Uint32 uOpaque = planes ? SNPPU_BG_HFLIP_LOOKUP[1][planes] : 0;

#if SNPPU_BG_CHR_CACHE
		SnesPPUChrCacheStore4(&_SnesPPU_ChrCache, uRowAddr,
			uData, uOpaque);
#endif
		if (bHFlip)
			SnesPPUChrCacheFlipRow(&uData, &uOpaque);
		*pData = uData;
		*pOpaque = uOpaque;
	}
}

static void _FetchCHR2_64(const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles, Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask, Uint64 *pPalLookup)
{
	Uint32 uPreviousRowKey = 0xFFFFFFFFu;
	Uint64 uPreviousRowData = 0;
	Uint32 uPreviousRowMask = 0;
#if SNPPU_BG_CHR_REPEAT_FINAL
	Uint32 uPreviousPal = 0xFFFFFFFFu;
	Uint64 uPreviousFinalData = 0;
	Uint8 uPreviousPriorityMask = 0;
#endif

	PROF_ENTER("_FetchCHR2_64");
	while (nTiles > 0)
	{
		Uint32 uRowAddr, uRowKey;
		const Uint32 uFlip = pTiles->uFlip;
		const Uint32 uPal = pTiles->uPal;
		Uint64 uTile0;
		Uint32 uMask;

		/* Vertical flip is bit 1; 0/7 replaces the flip-table load.
		   Keep the physical row key (including horizontal flip) exact. */
		uRowAddr = (uBaseAddr + (Uint32)pTiles->uTile * 8u +
			((uScrollY + pTiles->uOffsetY) ^ ((0u - (uFlip >> 1)) & 7u))) & 0x7FFFu;
		uRowKey = uRowAddr | ((uFlip & 1u) << 15);

		/* Adjacent tilemap entries very often reference the exact same
		   physical CHR row. VRAM cannot change while this scanline is being
		   rendered, so reuse the already decoded row instead of performing
		   another physical-cache lookup. Palette/priority remain outside this
		   reuse and are applied independently below. */
		if (uRowKey == uPreviousRowKey)
		{
			uTile0 = uPreviousRowData;
			uMask = uPreviousRowMask;
			#if SNDBG_LOG
			g_DbgBGChrRepeatRows++;
			#endif
#if SNPPU_BG_CHR_REPEAT_FINAL
			if (uPal == uPreviousPal)
			{
				pMask[0] = (Uint8)uMask;
				pMask[SNPPU_BGPLANE_SIZE] = uPreviousPriorityMask;
				if (uMask) ((Uint64 *)pDest)[0] = uPreviousFinalData;
				pMask++; pDest += 8; pTiles++; nTiles--;
				continue;
			}
#endif
		}
		else
		{
			_FetchPhysicalCHR2Row(pVram, uRowAddr,
				(uFlip & 1u) != 0, &uTile0, &uMask);
			uPreviousRowKey = uRowKey;
			uPreviousRowData = uTile0;
			uPreviousRowMask = uMask;
		}

		#if SNDBG_LOG
		if (!uMask) g_DbgBGChrBlankRows++;
		#endif

		pMask[0] = (Uint8)uMask;
		if (uMask)
		{
			/* Color zero is transparent for this BG row. Only materialize the
			   eight palette-index bytes when at least one pixel can survive the
			   mask; render/composition never reads masked-out bytes. */
			uTile0 |= pPalLookup[uPal];
			pMask[SNPPU_BGPLANE_SIZE] =
				(uPal & 8) ? (Uint8)uMask : 0;
			((Uint64 *)pDest)[0] = uTile0;
		}
		else
		{
			pMask[SNPPU_BGPLANE_SIZE] = 0;
		}
#if SNPPU_BG_CHR_REPEAT_FINAL
		uPreviousPal = uPal;
		uPreviousFinalData = uMask ? uTile0 : 0;
		uPreviousPriorityMask = (uPal & 8u) ? (Uint8)uMask : 0;
#endif
		pMask++;

		pDest+=8;
		pTiles++;
		nTiles--;
	}
	PROF_LEAVE("_FetchCHR2_64");

}

static void _FetchCHR4_64(const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles, Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask)
{
	Uint32 uPreviousRowKey = 0xFFFFFFFFu;
	Uint64 uPreviousRowData = 0;
	Uint32 uPreviousRowMask = 0;
#if SNPPU_BG_CHR_REPEAT_FINAL
	Uint32 uPreviousPal = 0xFFFFFFFFu;
	Uint64 uPreviousFinalData = 0;
	Uint8 uPreviousPriorityMask = 0;
#endif

	PROF_ENTER("_FetchCHR4_64");

	while (nTiles > 0)
	{
		Uint32 uRowAddr, uRowKey;
		const Uint32 uFlip = pTiles->uFlip;
		const Uint32 uPal = pTiles->uPal;
		Uint64 uTile0;
		Uint32 uMask;

		/* Vertical flip is bit 1; 0/7 replaces the flip-table load.
		   Keep the physical row key (including horizontal flip) exact. */
		uRowAddr = (uBaseAddr + (Uint32)pTiles->uTile * 16u +
			((uScrollY + pTiles->uOffsetY) ^ ((0u - (uFlip >> 1)) & 7u))) & 0x7FFFu;
		uRowKey = uRowAddr | ((uFlip & 1u) << 15);

		if (uRowKey == uPreviousRowKey)
		{
			uTile0 = uPreviousRowData;
			uMask = uPreviousRowMask;
			#if SNDBG_LOG
			g_DbgBGChrRepeatRows++;
			#endif
#if SNPPU_BG_CHR_REPEAT_FINAL
			if (uPal == uPreviousPal)
			{
				pMask[0] = (Uint8)uMask;
				pMask[SNPPU_BGPLANE_SIZE] = uPreviousPriorityMask;
				if (uMask) ((Uint64 *)pDest)[0] = uPreviousFinalData;
				pMask++; pDest += 8; pTiles++; nTiles--;
				continue;
			}
#endif
		}
		else
		{
			_FetchPhysicalCHR4Row(pVram, uRowAddr,
				(uFlip & 1u) != 0, &uTile0, &uMask);
			uPreviousRowKey = uRowKey;
			uPreviousRowData = uTile0;
			uPreviousRowMask = uMask;
		}

		#if SNDBG_LOG
		if (!uMask) g_DbgBGChrBlankRows++;
		#endif

		pMask[0] = (Uint8)uMask;
		if (uMask)
		{
			// Palette bytes are irrelevant for a fully transparent CHR row.
			uTile0 |= _SnesPPU_Tile4PalLookup64[uPal];
			pMask[SNPPU_BGPLANE_SIZE] =
				(uPal & 8) ? (Uint8)uMask : 0;
			((Uint64 *)pDest)[0] = uTile0;
		}
		else
		{
			pMask[SNPPU_BGPLANE_SIZE] = 0;
		}
#if SNPPU_BG_CHR_REPEAT_FINAL
		uPreviousPal = uPal;
		uPreviousFinalData = uMask ? uTile0 : 0;
		uPreviousPriorityMask = (uPal & 8u) ? (Uint8)uMask : 0;
#endif
		pMask++;

		pDest+=8;
		pTiles++;
		nTiles--;
	}
	PROF_LEAVE("_FetchCHR4_64");
}

/* Revive 1.1.1 Mode 5/6 phase decoder.
   Hardware behavior follows the public SNES PPU model used by MesenCE:
   a 256-coordinate output pixel corresponds to two physical hi-res dots.
   The sub screen receives the even dot and the main screen the odd dot.
   Mosaic repeats the even sample for both phases.  This implementation is
   intentionally local to Revive's 256-wide PS2 carrier. */
static _INLINE Uint8 _SnesPPUDecode2bppPixel(
	const SnesPPUTile2T *pTile, Uint32 uRow, Uint32 uX)
{
	Uint32 uBit = 7u - (uX & 7u);
	Uint8 p0 = pTile->uPlane01[uRow & 7u][0];
	Uint8 p1 = pTile->uPlane01[uRow & 7u][1];
	return (Uint8)(((p0 >> uBit) & 1u) | (((p1 >> uBit) & 1u) << 1));
}

static _INLINE Uint8 _SnesPPUDecode4bppPixel(
	const SnesPPUTile4T *pTile, Uint32 uRow, Uint32 uX)
{
	Uint32 uBit = 7u - (uX & 7u);
	Uint8 p0 = pTile->uPlane01[uRow & 7u][0];
	Uint8 p1 = pTile->uPlane01[uRow & 7u][1];
	Uint8 p2 = pTile->uPlane23[uRow & 7u][0];
	Uint8 p3 = pTile->uPlane23[uRow & 7u][1];
	return (Uint8)(
		((p0 >> uBit) & 1u) |
		(((p1 >> uBit) & 1u) << 1) |
		(((p2 >> uBit) & 1u) << 2) |
		(((p3 >> uBit) & 1u) << 3));
}

/* Decode both physical hires phases from one set of tile-row loads.
   The old path walked the same Mode 5/6 tiles twice (main then sub) and,
   worse, reloaded the four bitplanes for every individual pixel.  On EE
   that made CHR decode dominate the frame. */
static void _FetchCHR2HiresPair_64(
	const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles,
	Int32 nTiles, Uint32 uScrollY,
	Uint8 *pMainDest, Uint8 *pMainMask,
	Uint8 *pSubDest, Uint8 *pSubMask,
	Uint64 *pPalLookup, Bool bMosaic)
{
	Uint32 uPreviousRowKey[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
	Uint64 uPreviousData[2] = { 0, 0 };
	Uint32 uPreviousOpaque[2] = { 0, 0 };

	while (nTiles-- > 0)
	{
		const SNPPUBg8FlipT *pFlip = &_FlipTable8[pTiles->uFlip];
		Uint32 uBaseTile = pTiles->uTile & 0x03FFu;
		Bool bHFlip = (pTiles->uFlip & 1u) != 0;
		Uint32 uRow = ((uScrollY + pTiles->uOffsetY) & 7u) ^
			pFlip->uFlipXOR;
		Uint32 uTileNo[2];
		Uint32 uRowAddr[2];
		Uint32 uRowKey[2];
		Uint64 uDecoded[2];
		Uint32 uOpaque[2];
		SnesPPUHiresPairT Pair;
		Uint64 uPalette = pPalLookup[pTiles->uPal];
		Int32 x;

		/* H-flip reverses the full 16-dot cell: swap its two 8-dot CHR
		   halves and use the normal 8-dot flip lookup within each half. */
		uTileNo[0] = (uBaseTile + (bHFlip ? 1u : 0u)) & 0x03FFu;
		uTileNo[1] = (uBaseTile + (bHFlip ? 0u : 1u)) & 0x03FFu;

		for (x = 0; x < 2; ++x)
		{
			uRowAddr[x] =
				(uBaseAddr + uTileNo[x] * 8u + uRow) & 0x7FFFu;
			uRowKey[x] = uRowAddr[x] | ((Uint32)bHFlip << 15);
		}

		/* A Mode 5/6 cell consumes two physical 8-dot rows.  Repeated blank or
		   background cells therefore form A,B,A,B; comparing the complete pair
		   avoids both physical-cache probes without adding a branch per half. */
		if (uRowKey[0] == uPreviousRowKey[0] &&
		    uRowKey[1] == uPreviousRowKey[1])
		{
			uDecoded[0] = uPreviousData[0];
			uDecoded[1] = uPreviousData[1];
			uOpaque[0] = uPreviousOpaque[0];
			uOpaque[1] = uPreviousOpaque[1];
#if SNDBG_LOG
			g_DbgBGChrRepeatRows += 2;
#endif
		}
		else
		{
			for (x = 0; x < 2; ++x)
			{
				_FetchPhysicalCHR2Row(pVram, uRowAddr[x], bHFlip,
					&uDecoded[x], &uOpaque[x]);
			}
			uPreviousRowKey[0] = uRowKey[0];
			uPreviousRowKey[1] = uRowKey[1];
			uPreviousData[0] = uDecoded[0];
			uPreviousData[1] = uDecoded[1];
			uPreviousOpaque[0] = uOpaque[0];
			uPreviousOpaque[1] = uOpaque[1];
		}

		SnesPPUPackHiresPair(uDecoded[0], uOpaque[0],
			uDecoded[1], uOpaque[1], bMosaic, &Pair);
		((Uint64 *)pMainDest)[0] = Pair.uMain | uPalette;
		((Uint64 *)pSubDest)[0] = Pair.uSub | uPalette;

		pMainMask[0] = Pair.uMainOpaque;
		pMainMask[SNPPU_BGPLANE_SIZE] =
			(pTiles->uPal & 8u) ? Pair.uMainOpaque : 0;
		pSubMask[0] = Pair.uSubOpaque;
		pSubMask[SNPPU_BGPLANE_SIZE] =
			(pTiles->uPal & 8u) ? Pair.uSubOpaque : 0;
		pMainDest += 8;
		pSubDest += 8;
		pMainMask++;
		pSubMask++;
		pTiles++;
	}
}

static void _FetchCHR4HiresPair_64(
	const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles,
	Int32 nTiles, Uint32 uScrollY,
	Uint8 *pMainDest, Uint8 *pMainMask,
	Uint8 *pSubDest, Uint8 *pSubMask,
	Bool bMosaic)
{
	Uint32 uPreviousRowKey[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
	Uint64 uPreviousData[2] = { 0, 0 };
	Uint32 uPreviousOpaque[2] = { 0, 0 };

	while (nTiles-- > 0)
	{
		const SNPPUBg8FlipT *pFlip = &_FlipTable8[pTiles->uFlip];
		Uint32 uBaseTile = pTiles->uTile & 0x03FFu;
		Bool bHFlip = (pTiles->uFlip & 1u) != 0;
		Uint32 uRow = ((uScrollY + pTiles->uOffsetY) & 7u) ^
			pFlip->uFlipXOR;
		Uint32 uTileNo[2];
		Uint32 uRowAddr[2];
		Uint32 uRowKey[2];
		Uint64 uDecoded[2];
		Uint32 uOpaque[2];
		SnesPPUHiresPairT Pair;
		Uint64 uPalette = _SnesPPU_Tile4PalLookup64[pTiles->uPal];
		Int32 x;

		uTileNo[0] = (uBaseTile + (bHFlip ? 1u : 0u)) & 0x03FFu;
		uTileNo[1] = (uBaseTile + (bHFlip ? 0u : 1u)) & 0x03FFu;

		for (x = 0; x < 2; ++x)
		{
			uRowAddr[x] =
				(uBaseAddr + uTileNo[x] * 16u + uRow) & 0x7FFFu;
			uRowKey[x] = uRowAddr[x] | ((Uint32)bHFlip << 15);
		}

		/* See the 2bpp path above: reuse the whole physical-row pair so the hot
		   loop pays one predictable comparison per logical hires cell. */
		if (uRowKey[0] == uPreviousRowKey[0] &&
		    uRowKey[1] == uPreviousRowKey[1])
		{
			uDecoded[0] = uPreviousData[0];
			uDecoded[1] = uPreviousData[1];
			uOpaque[0] = uPreviousOpaque[0];
			uOpaque[1] = uPreviousOpaque[1];
#if SNDBG_LOG
			g_DbgBGChrRepeatRows += 2;
#endif
		}
		else
		{
			for (x = 0; x < 2; ++x)
			{
				_FetchPhysicalCHR4Row(pVram, uRowAddr[x], bHFlip,
					&uDecoded[x], &uOpaque[x]);
			}
			uPreviousRowKey[0] = uRowKey[0];
			uPreviousRowKey[1] = uRowKey[1];
			uPreviousData[0] = uDecoded[0];
			uPreviousData[1] = uDecoded[1];
			uPreviousOpaque[0] = uOpaque[0];
			uPreviousOpaque[1] = uOpaque[1];
		}

		SnesPPUPackHiresPair(uDecoded[0], uOpaque[0],
			uDecoded[1], uOpaque[1], bMosaic, &Pair);
		((Uint64 *)pMainDest)[0] = Pair.uMain | uPalette;
		((Uint64 *)pSubDest)[0] = Pair.uSub | uPalette;

		pMainMask[0] = Pair.uMainOpaque;
		pMainMask[SNPPU_BGPLANE_SIZE] =
			(pTiles->uPal & 8u) ? Pair.uMainOpaque : 0;
		pSubMask[0] = Pair.uSubOpaque;
		pSubMask[SNPPU_BGPLANE_SIZE] =
			(pTiles->uPal & 8u) ? Pair.uSubOpaque : 0;
		pMainDest += 8;
		pSubDest += 8;
		pMainMask++;
		pSubMask++;
		pTiles++;
	}
}

static void _FetchCHRHiresPair_64(
	Uint8 *pMainLine, Uint8 *pSubLine, SnesPPU *pPPU,
	const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles,
	Int32 iLine, Uint8 *pMainMask, Uint8 *pSubMask, Bool bOffset)
{
	Uint32 uScrollY = 0;
	const SnesPPURegsT *pRegs = pPPU->GetRegs();
	const Uint8 uBGMode = (Uint8)(pRegs->bgmode & 7);
	const Bool bMosaic = pBGInfo->uMosaic > 0;

	iLine = _SnesPPUVerticalFetchLine(
		iLine, pBGInfo->uMosaic, uBGMode,
		(pRegs->setini & SNESPPU_SETINI_INTERLACE) ? TRUE : FALSE,
		pPPU->GetField());
	if (!bOffset)
		uScrollY = pBGInfo->uScrollY + iLine;

	if (pBGInfo->uBitDepth == 2 && uBGMode == 5)
	{
		_FetchCHR2HiresPair_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
			pTiles, nTiles, uScrollY & 7, pMainLine, pMainMask,
			pSubLine, pSubMask,
			_SnesPPU_Tile2PalLookup64[pBGInfo->uPalBase], bMosaic);
	}
	else if (pBGInfo->uBitDepth == 4 && (uBGMode == 5 || uBGMode == 6))
	{
		_FetchCHR4HiresPair_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
			pTiles, nTiles, uScrollY & 7, pMainLine, pMainMask,
			pSubLine, pSubMask, bMosaic);
	}

	if (pBGInfo->uMosaic > 0)
	{
		_MosaicBG8(pMainLine + (pBGInfo->uScrollX & 7), 256,
			pBGInfo->uMosaic + 1);
		_MosaicBG8(pSubLine + (pBGInfo->uScrollX & 7), 256,
			pBGInfo->uMosaic + 1);
	}
}

static void _FetchCHR2Hires_64(
	const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles,
	Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask,
	Uint64 *pPalLookup, Bool bMosaic, Bool bSubscreen)
{
	while (nTiles-- > 0)
	{
		Uint32 uBaseTile = pTiles->uTile & 0x03FFu;
		Uint32 uRow = (uScrollY + pTiles->uOffsetY) & 7u;
		Uint8 uOpaque = 0;
		Uint8 uPalByte = (Uint8)pPalLookup[pTiles->uPal];
		Bool bHFlip = (pTiles->uFlip & 1u) != 0;
		Int32 x;

		if (pTiles->uFlip & 2u)
			uRow ^= 7u;

		for (x = 0; x < 8; ++x)
		{
			Uint32 uPhase = (!bSubscreen && !bMosaic) ? 1u : 0u;
			Uint32 uPhysical = ((Uint32)x << 1) | uPhase;
			Uint32 uSource = bHFlip ? (15u - uPhysical) : uPhysical;
			Uint32 uTileNo = (uBaseTile + (uSource >> 3)) & 0x03FFu;
			const SnesPPUTile2T *pTile =
				(const SnesPPUTile2T *)(pVram +
				((uBaseAddr + uTileNo * 8u) & 0x7FFFu));
			Uint8 uColor = _SnesPPUDecode2bppPixel(pTile, uRow, uSource & 7u);
			pDest[x] = (Uint8)(uPalByte | uColor);
			if (uColor)
				uOpaque |= (Uint8)(1u << x);
		}

		pMask[0] = uOpaque;
		pMask[SNPPU_BGPLANE_SIZE] = (pTiles->uPal & 8u) ? uOpaque : 0;
		pDest += 8;
		pMask++;
		pTiles++;
	}
}

static void _FetchCHR4Hires_64(
	const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles,
	Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask,
	Bool bMosaic, Bool bSubscreen)
{
	while (nTiles-- > 0)
	{
		Uint32 uBaseTile = pTiles->uTile & 0x03FFu;
		Uint32 uRow = (uScrollY + pTiles->uOffsetY) & 7u;
		Uint8 uOpaque = 0;
		Uint8 uPalByte = (Uint8)_SnesPPU_Tile4PalLookup64[pTiles->uPal];
		Bool bHFlip = (pTiles->uFlip & 1u) != 0;
		Int32 x;

		if (pTiles->uFlip & 2u)
			uRow ^= 7u;

		for (x = 0; x < 8; ++x)
		{
			Uint32 uPhase = (!bSubscreen && !bMosaic) ? 1u : 0u;
			Uint32 uPhysical = ((Uint32)x << 1) | uPhase;
			Uint32 uSource = bHFlip ? (15u - uPhysical) : uPhysical;
			Uint32 uTileNo = (uBaseTile + (uSource >> 3)) & 0x03FFu;
			const SnesPPUTile4T *pTile =
				(const SnesPPUTile4T *)(pVram +
				((uBaseAddr + uTileNo * 16u) & 0x7FFFu));
			Uint8 uColor = _SnesPPUDecode4bppPixel(pTile, uRow, uSource & 7u);
			pDest[x] = (Uint8)(uPalByte | uColor);
			if (uColor)
				uOpaque |= (Uint8)(1u << x);
		}

		pMask[0] = uOpaque;
		pMask[SNPPU_BGPLANE_SIZE] = (pTiles->uPal & 8u) ? uOpaque : 0;
		pDest += 8;
		pMask++;
		pTiles++;
	}
}

/* A physical 8bpp row consists of four bitplane pairs, 8 words apart.
   Cache canonical decoded bytes, excluding the tilemap priority and flip.
   Mode 3/4 often reuse rows across horizontal/vertical scroll and BGs. */
static void _FetchCHR8_64(const Uint16 *pVram, Uint32 uBaseAddr, const SnesRenderTileT *pTiles, Int32 nTiles, Uint32 uScrollY, Uint8 *pDest, Uint8 *pMask)
{
    Uint32 previous = 0xffffffffu, previousMask = 0;
    Uint64 previousData = 0;
    PROF_ENTER("_FetchCHR8_64");
    while (nTiles-- > 0)
    {
        const bool flip = (pTiles->uFlip & 1u) != 0;
        const Uint32 row = (uBaseAddr + pTiles->uTile * 32u +
            ((uScrollY + pTiles->uOffsetY) ^ ((pTiles->uFlip & 2u) ? 7u : 0u))) & 0x7fffu;
        const Uint32 key = row | ((Uint32)flip << 15);
        Uint64 data;
        Uint32 opaque;
        if (key == previous)
        {
            data = previousData;
            opaque = previousMask;
        }
        else
        {
#if SNPPU_BG_CHR_CACHE
            if (SnesPPUChrCacheLookup8(&_SnesPPU_ChrCache, row, flip, &data, &opaque))
            {
#if SNDBG_LOG
                ++g_DbgBGChrCacheHits;
#endif
            }
            else
#endif
            {
#if SNDBG_LOG
#if SNPPU_BG_CHR_CACHE
                ++g_DbgBGChrCacheMisses;
#else
                ++g_DbgBGChrCacheBypasses;
#endif
#endif
                const SnesPPUTile8T *tile = (const SnesPPUTile8T *)(pVram + row);
                const SnesChrLookup64T *lookup = (const SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[0];
                const unsigned p0 = tile->uPlane01[0][0], p1 = tile->uPlane01[0][1];
                const unsigned p2 = tile->uPlane23[0][0], p3 = tile->uPlane23[0][1];
                const unsigned p4 = tile->uPlane45[0][0], p5 = tile->uPlane45[0][1];
                const unsigned p6 = tile->uPlane67[0][0], p7 = tile->uPlane67[0][1];
                const unsigned planes = p0 | p1 | p2 | p3 | p4 | p5 | p6 | p7;
                data = planes ? ((*lookup)[p0] | ((*lookup)[p1] << 1) |
                    ((*lookup)[p2] << 2) | ((*lookup)[p3] << 3) |
                    ((*lookup)[p4] << 4) | ((*lookup)[p5] << 5) |
                    ((*lookup)[p6] << 6) | ((*lookup)[p7] << 7)) : 0;
                opaque = SNPPU_BG_HFLIP_LOOKUP[1][planes];
#if SNPPU_BG_CHR_CACHE
                SnesPPUChrCacheStore8(&_SnesPPU_ChrCache, row, data, opaque);
#endif
                if (flip) SnesPPUChrCacheFlipRow(&data, &opaque);
            }
            previous = key;
            previousData = data;
            previousMask = opaque;
        }
        pMask[0] = (Uint8)opaque;
        pMask[SNPPU_BGPLANE_SIZE] = (pTiles->uPal & 8u) ? (Uint8)opaque : 0;
        ((Uint64 *)pDest)[0] = data;
        pDest += 8;
        ++pMask;
        ++pTiles;
    }
    PROF_LEAVE("_FetchCHR8_64");
}

static void _FetchCHR_64(Uint8 *pLine, SnesPPU *pPPU, const SnesBGInfoT *pBGInfo,
	struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine,
	Uint8 *pMask, Bool bOffset, Bool bHiresSubscreen)
{
	Uint32 uScrollY = 0;
	const SnesPPURegsT *pRegs = pPPU->GetRegs();
	const Uint8 uBGMode = (Uint8)(pRegs->bgmode & 7);
	const Bool bMosaic = pBGInfo->uMosaic > 0;

	iLine = _SnesPPUVerticalFetchLine(
		iLine, pBGInfo->uMosaic, uBGMode,
		(pRegs->setini & SNESPPU_SETINI_INTERLACE) ? TRUE : FALSE,
		pPPU->GetField());

	if (!bOffset)
		uScrollY = pBGInfo->uScrollY + iLine;

	switch (pBGInfo->uBitDepth)
	{
	case 2:
		if (uBGMode == 5)
			_FetchCHR2Hires_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
				pTiles, nTiles, uScrollY & 7, pLine, pMask,
				_SnesPPU_Tile2PalLookup64[pBGInfo->uPalBase],
				bMosaic, bHiresSubscreen);
		else
			_FetchCHR2_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
				pTiles, nTiles, uScrollY & 7, pLine, pMask,
				_SnesPPU_Tile2PalLookup64[pBGInfo->uPalBase]);
		break;
	case 4:
		if (uBGMode == 5 || uBGMode == 6)
			_FetchCHR4Hires_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
				pTiles, nTiles, uScrollY & 7, pLine, pMask,
				bMosaic, bHiresSubscreen);
		else
			_FetchCHR4_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
				pTiles, nTiles, uScrollY & 7, pLine, pMask);
		break;
	case 8:
		_FetchCHR8_64(pPPU->GetVramPtr(0), pBGInfo->uChrAddr,
			pTiles, nTiles, uScrollY & 7, pLine, pMask);
		break;
	}

	if (pBGInfo->uMosaic > 0)
		_MosaicBG8(pLine + (pBGInfo->uScrollX & 7), 256,
			pBGInfo->uMosaic + 1);
}

#endif

//#endif

#if CODE_PLATFORM == CODE_PS2

/* At fine-X zero the source is already qword aligned: no second load,
   SA register setup or QFSRV is needed.  The old shifted path remains
   untouched for fine scrolling.  Both variants consume exactly 32 tiles. */
template <bool Overwrite>
static void _RenderBGDataAligned(Uint8 *pLine8, const Uint8 *pSrc8,
    const SNMaskT *pBGMask, Int32 nTiles)
{
    const Uint16 *pMaskData = (const Uint16 *)pBGMask->uMask8;
    const SnesChrLookup64T *pLookup64 =
        (const SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[1];
    while (nTiles > 0)
    {
        const Uint32 uMask = *pMaskData++;
        if (uMask == 0xFFFFu)
        {
            __asm__ __volatile__("lq $8, 0(%1)\n\tsq $8, 0(%0)"
                : : "r"(pLine8), "r"(pSrc8) : "$8", "memory");
        }
        else if (uMask)
        {
            const Uint64 uMask0 = (*pLookup64)[uMask & 0xFFu];
            const Uint64 uMask1 = (*pLookup64)[uMask >> 8];
            if (Overwrite)
            {
                __asm__ __volatile__(
                    "lq $8, 0(%2)\n\t"
                    "pcpyld $10, %1, %0\n\t"
                    "pceqb $10, $10, $0\n\t"
                    "por $8, $8, $10\n\t"
                    "pxor $8, $8, $10\n\t"
                    "sq $8, 0(%3)"
                    : : "r"(uMask0), "r"(uMask1), "r"(pSrc8), "r"(pLine8)
                    : "$8", "$10", "memory");
            }
            else
            {
                __asm__ __volatile__(
                    "lq $8, 0(%2)\n\t"
                    "lq $11, 0(%3)\n\t"
                    "pcpyld $10, %1, %0\n\t"
                    "pceqb $10, $10, $0\n\t"
                    "pand $11, $11, $10\n\t"
                    "por $8, $8, $10\n\t"
                    "pxor $8, $8, $10\n\t"
                    "por $8, $8, $11\n\t"
                    "sq $8, 0(%3)"
                    : : "r"(uMask0), "r"(uMask1), "r"(pSrc8), "r"(pLine8)
                    : "$8", "$10", "$11", "memory");
            }
        }
        else if (Overwrite)
        {
            __asm__ __volatile__("sq $0, 0(%0)" : : "r"(pLine8) : "memory");
        }
        pSrc8 += 16;
        pLine8 += 16;
        nTiles -= 2;
    }
}

static void _RenderBGData_O(Uint8 *pLine8, const Uint8 *pSrc8, SNMaskT *pBGMask, Uint32 uScrollX, Int32 nTiles)
{
	if (!(uScrollX & 7u) && !(((uintptr_t)pSrc8 | (uintptr_t)pLine8) & 15u))
	{
		_RenderBGDataAligned<true>(pLine8, pSrc8, pBGMask, nTiles);
		return;
	}

	Uint16 *pMaskData;
	SnesChrLookup64T *pLookup64 =
		(SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[1];

	pSrc8    += (uScrollX & 7);
	pMaskData = (Uint16 *)pBGMask->uMask8;

	__asm__ (
		"mtsab      %0,0     \n"
		: : "r" (pSrc8)
		);

	while (nTiles > 0)
	{
		Uint32 uMask;

		// fetch mask half-worde for 16 pixels
		uMask = *pMaskData;
		pMaskData++;

		if (uMask)
		{
			/* GCC 15 r5900 TI-mode split: keep 128-bit value in fixed
			 * MMI register and emit `sq` inside asm block (snmaskop.h
			 * pattern). C-level Uint128 store would only emit 1 sd. */
			if (uMask!=0xFFFF)
			{
				Uint64 uMask0,uMask1;

				uMask0 = (*pLookup64)[uMask & 0xFF];
				uMask1 = (*pLookup64)[uMask >> 8];

				__asm__ __volatile__ (
					"lq         $8, 0x00(%2)     \n"
					"lq         $9, 0x10(%2)     \n"
					"qfsrv      $8, $9, $8       \n"
					"pcpyld     $10, %1, %0      \n"
					"pceqb      $10, $10, $0     \n"
					"por        $8, $8, $10      \n"
					"pxor       $8, $8, $10      \n"
					"sq         $8, 0x00(%3)     \n"
					:
					: "r" (uMask0), "r" (uMask1), "r" (pSrc8), "r" (pLine8)
					: "$8", "$9", "$10", "memory"
					);
			} else
			{
				__asm__ __volatile__ (
					"lq         $8, 0x00(%0)     \n"
					"lq         $9, 0x10(%0)     \n"
					"qfsrv      $8, $9, $8       \n"
					"sq         $8, 0x00(%1)     \n"
					:
					: "r" (pSrc8), "r" (pLine8)
					: "$8", "$9", "memory"
					);
			}
		}

		else
		{
			/* Both nonempty paths write all 16 pixels, including transparent
			   zeroes. Clear only the empty block instead of storing twice. */
			__asm__ __volatile__ (
				"sq        $0,0x00(%0)     \n"
				:
				: "r" (pLine8)
				: "memory"
				);
		}

		pSrc8+=16;
		pLine8+=16;
		nTiles-=2;
	}
}

static void _RenderBGData(Uint8 *pLine8, const Uint8 *pSrc8, SNMaskT *pBGMask, Uint32 uScrollX, Int32 nTiles)
{
	if (!(uScrollX & 7u) && !(((uintptr_t)pSrc8 | (uintptr_t)pLine8) & 15u))
	{
		_RenderBGDataAligned<false>(pLine8, pSrc8, pBGMask, nTiles);
		return;
	}

	Uint16 *pMaskData;
	SnesChrLookup64T *pLookup64 =
		(SnesChrLookup64T *)&SNPPU_BG_PLANE_LOOKUP[1];

	pSrc8    += (uScrollX & 7);
	pMaskData = (Uint16 *)pBGMask->uMask8;

    __asm__ (
	"mtsab      %0,0     \n"
	: : "r" (pSrc8)
     );

	while (nTiles > 0)
	{
		Uint32 uMask;

		// fetch mask half-worde for 16 pixels
		uMask = *pMaskData;
        pMaskData++;

		if (uMask)
		{
			/* GCC 15 r5900 TI-mode split: see _RenderBGData_O above. */
			if (uMask!=0xFFFF)
			{
				Uint64 uMask0,uMask1;

				uMask0 = (*pLookup64)[uMask & 0xFF];
				uMask1 = (*pLookup64)[uMask >> 8];

	        __asm__ __volatile__ (
	            "lq         $8,  0x00(%2)    \n"
	            "lq         $9,  0x10(%2)    \n"
	            "qfsrv      $8,  $9, $8      \n"
	            "lq         $11, 0x00(%3)    \n"
	            "pcpyld     $10, %1, %0      \n"
	            "pceqb      $10, $10, $0     \n"
	            "pand       $11, $11, $10    \n"
	            "por        $8,  $8, $10     \n"
	            "pxor       $8,  $8, $10     \n"
	            "por        $8,  $8, $11     \n"
	            "sq         $8,  0x00(%3)    \n"
	            :
	            : "r" (uMask0), "r" (uMask1), "r" (pSrc8), "r" (pLine8)
	            : "$8", "$9", "$10", "$11", "memory"
	         );
			} else
			{
	        __asm__ __volatile__ (
	            "lq         $8, 0x00(%0)     \n"
	            "lq         $9, 0x10(%0)     \n"
	            "qfsrv      $8, $9, $8       \n"
	            "sq         $8, 0x00(%1)     \n"
	            :
	            : "r" (pSrc8), "r" (pLine8)
	            : "$8", "$9", "memory"
	         );
			}
		}

		pSrc8+=16;
		pLine8+=16;
		nTiles-=2;
	}
}

#else

#define RENDERBGPIXEL(_y,_x)\
	if (uMask&(1<<(_x))) pLine8[_x] = (_y) >> (_x*8);

static void _RenderBGData(Uint8 *pLine8, const Uint8 *pSrc8, SNMaskT *pBGMask, Uint32 uScrollX, Int32 nTiles)
{
	Uint8 *pMaskData;
	Uint32 uShift, uInvShift;

	pSrc8    += (uScrollX & 4);
	uShift    = (uScrollX & 3) << 3;
	uInvShift = 32 - uShift;

	pMaskData = pBGMask->uMask8;
	if (uShift == 0)
	{
		while (nTiles > 0)
		{
			Uint32 uMask;

			// fetch mask byte
			uMask = *pMaskData++;

			if (uMask)
			{
				Uint32 t0,t2;
				t0 = ((const Uint32 *)pSrc8)[0];
				t2 = ((const Uint32 *)pSrc8)[1];
				pSrc8+=8;

				if (uMask==0xFF)
				{
					((Uint32 *)pLine8)[0] = t0;
					((Uint32 *)pLine8)[1] = t2;
					pLine8+=8;
				} else
				{
					if (uMask&(1<<0)) pLine8[0] = t0 >> (0*8);
					if (uMask&(1<<1)) pLine8[1] = t0 >> (1*8);
					if (uMask&(1<<2)) pLine8[2] = t0 >> (2*8);
					if (uMask&(1<<3)) pLine8[3] = t0 >> (3*8);
					if (uMask&(1<<4)) pLine8[4] = t2 >> (0*8);
					if (uMask&(1<<5)) pLine8[5] = t2 >> (1*8);
					if (uMask&(1<<6)) pLine8[6] = t2 >> (2*8);
					if (uMask&(1<<7)) pLine8[7] = t2 >> (3*8);
					pLine8+=8;
				}
			}  else
			{
				pSrc8+=8;
				pLine8+=8;
			}

			nTiles--;
		}
	} else
	{

		while (nTiles > 0)
		{
			Uint32 uMask;
			Uint32 t0,t1,t2,t3;

			// fetch mask byte
			uMask = *pMaskData++;

			if (uMask)
			{
				t0 = ((const Uint32 *)pSrc8)[0];
				t1 =
				t2 = ((const Uint32 *)pSrc8)[1];
				t3 = ((const Uint32 *)pSrc8)[2];
				pSrc8+=8;

				t0 >>= uShift;
				t1 <<= uInvShift;
				t0|=t1;

				t2 >>= uShift;
				t3 <<= uInvShift;
				t2|=t3;

				if (uMask==0xFF)
				{
					((Uint32 *)pLine8)[0] = t0;
					((Uint32 *)pLine8)[1] = t2; pLine8+=8;
				} else
				{
					if (uMask&(1<<0)) pLine8[0] = t0 >> (0*8);
					if (uMask&(1<<1)) pLine8[1] = t0 >> (1*8);
					if (uMask&(1<<2)) pLine8[2] = t0 >> (2*8);
					if (uMask&(1<<3)) pLine8[3] = t0 >> (3*8);
					if (uMask&(1<<4)) pLine8[4] = t2 >> (0*8);
					if (uMask&(1<<5)) pLine8[5] = t2 >> (1*8);
					if (uMask&(1<<6)) pLine8[6] = t2 >> (2*8);
					if (uMask&(1<<7)) pLine8[7] = t2 >> (3*8);
					pLine8+=8;
				}
			}  else
			{
				pSrc8+=8;
				pLine8+=8;
			}

			nTiles--;
		}
	}
}

static void _RenderBGData_O(Uint8 *pLine8, const Uint8 *pSrc8, SNMaskT *pBGMask, Uint32 uScrollX, Int32 nTiles)
{
	memset(pLine8, 0, 256);
	_RenderBGData(pLine8, pSrc8, pBGMask, uScrollX, nTiles);
}

#endif

/* Fully opaque BG rows with fine scroll need neither mask lookup nor
   16 independent unaligned memcpy operations. Carry the previous input
   qword through the loop, reading the 17th qword only from the existing
   padded 264-pixel BG carrier. */
static inline void _CopyOpaqueBGRow(Uint8 *dst, const Uint8 *src, unsigned fine)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (fine && !(((uintptr_t)dst | (uintptr_t)src) & 15u))
    {
        const Uint8 *end = src + 256;
        __asm__ __volatile__(
            ".set push\n\t"
            ".set noreorder\n\t"
            "mtsab %3,0\n\t"
            "lq $8,0(%1)\n\t"
            "1: lq $9,16(%1)\n\t"
            "qfsrv $10,$9,$8\n\t"
            "sq $10,0(%0)\n\t"
            "addiu %1,%1,16\n\t"
            "addiu %0,%0,16\n\t"
            "bne %1,%2,1b\n\t"
            "por $8,$9,$0\n\t"
            ".set pop"
            : "+&r"(dst), "+&r"(src) : "r"(end), "r"(fine)
            : "$8","$9","$10","memory");
        return;
    }
#endif
    memcpy(dst,src+fine,256);
}

static void _RenderBG8(Uint8 *pLine8, SNMaskT *pLine, SNMaskT *pBGPlane, const Uint8 *pBGData, SNMaskT *pWindow, Uint32 uBitDepth, SNMaskT *pAddSubMask, Uint8 bAddSubMask, SNMaskT *pBGPri, SNMaskT *pExtraMask, Uint32 uPriority, Bool &bRendered, Uint32 uScrollX, Uint8 uMaskClass)
{
	if (uBitDepth!=0)
	{
        /* Ordinary Mode 7 has only one BG and zero texels already are the
           backdrop. Copy the full line when no clip/other BG is involved,
           preserving the opacity and OBJ priority masks. */
        if (uPriority == 7u && !pWindow && !pExtraMask && !pBGPri &&
            !bRendered && uScrollX == 0)
        {
            const SNMaskT *opaque = &pBGPlane[SNPPU_BGPLANE_OPAQUE];
            memcpy(pLine8, pBGData, 256);
            SNMaskCopy(&pLine[SNPPU_BGPLANE_LAYER0], opaque);
            SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER1]);
            if (pAddSubMask) SNMaskBool(pAddSubMask, opaque, bAddSubMask != 0);
            bRendered = TRUE;
            return;
        }

		SNMaskT BGMask;		// bits of BG to render
		SNMaskT BGPri;      // bits of BG with high priority
		SNMaskT *pCallerBGPri = pBGPri;

#if SNPPU_BG_COMPOSE_MASKCLASS
		if ((uMaskClass & SNPPU_BG_MASKCLASS_VALID) &&
		    !(uMaskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY))
		{
			/* Priorities 4/7 intentionally reset the encoded layer state even
			   when this BG contributes no pixels. Preserve that side effect. */
			if (uPriority == 4u || uPriority == 7u)
			{
				SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER0]);
				SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER1]);
			}
			if (pCallerBGPri) SNMaskClear(pCallerBGPri);
			return;
		}
#endif
		if (!pBGPri) pBGPri = &BGPri;

		// BGMask = mask & ~window
		// BGMask are the opaque pixels of the background that are not within the clip window
        if (pWindow && pExtraMask)
        {
            SNMaskAndNot2(&BGMask, &pBGPlane[SNPPU_BGPLANE_OPAQUE], pWindow, pExtraMask);
        }
        else if (pWindow)
		{
			SNMaskANDN(&BGMask, &pBGPlane[SNPPU_BGPLANE_OPAQUE], pWindow);
		} else
		{
			SNMaskCopy(&BGMask, &pBGPlane[SNPPU_BGPLANE_OPAQUE]);
		}

		if (pExtraMask && !pWindow)
		{
			// hide bg pixels
			SNMaskANDN(&BGMask, &BGMask, pExtraMask);
		}

#if SNPPU_BG_COMPOSE_MASKCLASS
		if (SNMaskIsEmpty(&BGMask))
		{
			if (uPriority == 4u || uPriority == 7u)
			{
				SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER0]);
				SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER1]);
			}
			if (pCallerBGPri) SNMaskClear(pCallerBGPri);
			return;
		}
#endif

        // BGPri  = mask  & ~window & bghipriority
		// these are the high priority pixels that need to be rendered
		// they overwrite the lo and hi priority pixels that have already been rendered
#if SNPPU_BG_COMPOSE_MASKCLASS
		if ((uMaskClass & SNPPU_BG_MASKCLASS_VALID) &&
		    !(uMaskClass & SNPPU_BG_MASKCLASS_PRIORITY_ANY))
			SNMaskClear(pBGPri);
		else if ((uMaskClass & (SNPPU_BG_MASKCLASS_VALID |
			SNPPU_BG_MASKCLASS_PRIORITY_SAME)) ==
			(SNPPU_BG_MASKCLASS_VALID | SNPPU_BG_MASKCLASS_PRIORITY_SAME))
			SNMaskCopy(pBGPri, &BGMask);
		else
#endif
			SNMaskAND(pBGPri, &BGMask, &pBGPlane[SNPPU_BGPLANE_PRI]);

		switch (uPriority)
		{
		case 0:
			// lo = 00
			// hi = 01
			SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER0], pBGPri, true);
			break;
		case 1:
			// lo = 00 (masked behind bg3hi unless bg2hi)
			SNMaskAndNotOr(&BGMask, &BGMask, &pLine[SNPPU_BGPLANE_LAYER0], pBGPri);

			// lo = 00
			// hi = 01
			SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER0], pBGPri, true);
			break;
		case 2:
			// lo = 10
			SNMaskAndNotOr(&pLine[SNPPU_BGPLANE_LAYER0], &pLine[SNPPU_BGPLANE_LAYER0], &BGMask, pBGPri);
			SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER1], &BGMask, true);
			break;
		case 3:
			{
				SNMaskT temp;
				// temp = bg2hi
				SNMaskAND(&temp, &pLine[SNPPU_BGPLANE_LAYER0], &pLine[SNPPU_BGPLANE_LAYER1]);
				// lo = 00 (masked behind bg2hi unless bg1hi)
				SNMaskAndNotOr(&BGMask, &BGMask, &temp, pBGPri);
			}

			// lo = 10
			SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER1], &BGMask, true);
			// hi = 11
			SNMaskAndNotOr(&pLine[SNPPU_BGPLANE_LAYER0], &pLine[SNPPU_BGPLANE_LAYER0], &BGMask, pBGPri);
			break;

		case 4:
			// lo = 00
			// hi = 10
			SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER0]);
			SNMaskCopy(&pLine[SNPPU_BGPLANE_LAYER1], pBGPri);
			break;

		case 5:
			// lo = 01
			SNMaskAndNotOr(&BGMask, &BGMask, &pLine[SNPPU_BGPLANE_LAYER1], pBGPri);

			SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER0], &BGMask, true);

			// hi = 11
			SNMaskAndNotOr(&pLine[SNPPU_BGPLANE_LAYER1], &pLine[SNPPU_BGPLANE_LAYER1], &BGMask, pBGPri);
			break;

        case 7: // Mode 7 BG1: behind OBJ1, in front of OBJ0 (01).
            SNMaskCopy(&pLine[SNPPU_BGPLANE_LAYER0], &BGMask);
            SNMaskClear(&pLine[SNPPU_BGPLANE_LAYER1]);
            break;
        case 8: // EXTBG BG1: preserve BG2 high (10), replace BG2 low (00).
            SNMaskANDN(&BGMask, &BGMask, &pLine[SNPPU_BGPLANE_LAYER1]);
            SNMaskBool(&pLine[SNPPU_BGPLANE_LAYER0], &BGMask, true);
            break;
		}

#if SNPPU_BG_COMPOSE_MASKCLASS
		if (SNMaskIsEmpty(&BGMask))
			return;
#endif

		if (pAddSubMask)
		{
			// set or reset bits of AddSubMask based on pixels that were rendered
			SNMaskBool(pAddSubMask, &BGMask, bAddSubMask ? true : false);
		}

		if (BGMask.uMask64[0] == ~0ull && BGMask.uMask64[1] == ~0ull &&
		    BGMask.uMask64[2] == ~0ull && BGMask.uMask64[3] == ~0ull)
		{
			_CopyOpaqueBGRow(pLine8, pBGData, uScrollX & 7);
			bRendered = TRUE;
			return;
		}
		if (!bRendered)
		{
			// render it
			PROF_ENTER("_RenderBGData_O");
			_RenderBGData_O(pLine8, pBGData, &BGMask, uScrollX, 32);
			PROF_LEAVE("_RenderBGData_O");
			bRendered = TRUE;
		} else
		{
			// render it
			PROF_ENTER("_RenderBGData");
			_RenderBGData(pLine8, pBGData, &BGMask, uScrollX, 32);
			PROF_LEAVE("_RenderBGData");
		}

	}
}

static _INLINE void _DecodeOBJRow4(SnesChrLookupT *pLookup, Uint8 *pHFlip,
	Uint32 uPlane0, Uint32 uPlane1, Uint32 uPlane2, Uint32 uPlane3,
	Uint32 *pTile0, Uint32 *pTile1, Uint32 *pOpaque)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    // Each table entry is eight independent byte lanes. Shifts by 0..3
    // cannot carry across a byte, so perform one native 64-bit operation
    // per plane (the EE already has 64-bit integer registers).
    Uint64 p0, p1, p2, p3;
    memcpy(&p0, (*pLookup)[uPlane0], 8);
    memcpy(&p1, (*pLookup)[uPlane1], 8);
    memcpy(&p2, (*pLookup)[uPlane2], 8);
    memcpy(&p3, (*pLookup)[uPlane3], 8);
    const Uint64 data = p0 | (p1 << 1) | (p2 << 2) | (p3 << 3);
    *pTile0 = (Uint32)data;
    *pTile1 = (Uint32)(data >> 32);
#else
	Uint32 uTile0 = (*pLookup)[uPlane0][0] << 0;
	Uint32 uTile1 = (*pLookup)[uPlane0][1] << 0;

	uTile0 |= (*pLookup)[uPlane1][0] << 1;
	uTile1 |= (*pLookup)[uPlane1][1] << 1;
	uTile0 |= (*pLookup)[uPlane2][0] << 2;
	uTile1 |= (*pLookup)[uPlane2][1] << 2;
	uTile0 |= (*pLookup)[uPlane3][0] << 3;
	uTile1 |= (*pLookup)[uPlane3][1] << 3;

	*pTile0 = uTile0;
	*pTile1 = uTile1;
#endif
	*pOpaque = pHFlip[uPlane0 | uPlane1 | uPlane2 | uPlane3];
}

static Int32 _FetchOBJ(SnesRenderObjT *pObjBase, Uint8 *pObjList, Int32 nObjList, SnesRenderObj8T *pObjLine, Int32 MaxObj8Line, Int32 iLine, Uint32 uBaseAddr, Uint32 uNameSelect, Uint16 *pVram, Bool bObjInterlace, Bool bOddField, Int32 *pFetchedTiles)
{
	Int32 nObjLine = 0;
	Int32 nFetchedTiles = 0;
#if SNDBG_LOG && SNPPU_OBJ_CACHE
	Uint32 uCacheHits = 0;
	Uint32 uCacheMisses = 0;
#endif
#if SNDBG_DEEP
	Bool bTrace = g_DbgCaptureActive &&
		(iLine == 112 || iLine == 160);
	Uint32 uTraceObjects = 0;
	if (bTrace)
		DLog("[snes-obj-trace] f=%u line=%d selected=%d base/name=%04X/%04X",
			(unsigned)g_DbgCaptureFrameNo, (int)iLine, (int)nObjList,
			(unsigned)uBaseAddr, (unsigned)uNameSelect);
#endif

	// A busca reversa e' intencional: o PPU primeiro seleciona ate' 32 OBJ
	// na ordem iniciada por OAMPRI e depois busca ate' 34 tiles na ordem
	// inversa. _RenderOBJ8 percorre o resultado de volta para preservar a
	// prioridade. Nao inverter este laco como "correcao" de time-over.
	while (--nObjList >= 0)
	{
		SnesRenderObjT *pObj;
		Int32 ObjX, ObjY;
		Uint32 uSize;

        // get pointer to obj
		pObj = pObjBase + pObjList[nObjList];

		uSize = pObj->uWidth;

		// get obj position
		ObjX = pObj->uPosX;
		ObjX<<=32-9;
		ObjX>>=32-9;

        /* OBJ windows apply in composition, after the hardware fetch budget. */
		ObjY = (Int32)_SnesPPUOBJLineY(
			iLine, pObj->uPosY, pObj->uHeight, pObj->uVXOR,
			bObjInterlace, bOddField);

		Uint32 uTileAddr;
		Uint32 uTile0, uTile1, uOpaque;
#if !SNPPU_OBJ_CACHE
		SnesChrLookupT *pLookup;
		Uint8 *pHFlip;
#endif
		Uint32 uTile;
		const Uint32 uPalette = _SnesPPU_Obj4PalLookup[pObj->uPal];

#if !SNPPU_OBJ_CACHE
		if (pObj->bHFlip)
		{
			pLookup = &SNPPU_BG_PLANE_LOOKUP[1];
			pHFlip  = SNPPU_BG_HFLIP_LOOKUP[0];
		} else
		{
			pLookup = &SNPPU_BG_PLANE_LOOKUP[0];
			pHFlip  = SNPPU_BG_HFLIP_LOOKUP[1];
		}
#endif

		// SNES OBJ: dentro de um sprite, a COLUNA (nibble baixo) e a LINHA
		// (nibble alto) do numero do tile avancam SEPARADAMENTE, com wrap
		// dentro da tabela de 256 tiles. O bit 8 seleciona a segunda tabela,
		// cujo deslocamento completo vem de OBSEL; ele nao faz parte de uTile.
		// Ex.: um 16x16 no tile $0F usa $0F,$00,$1F,$10. O codigo antigo
		// somava linear (+chry*0x10 e pTile4++), estourando os nibbles e
		// embaralhando sprites grandes que cruzam essas fronteiras (bug
		// classico em Final Fight 2 e afins).
		{
		Bool bSecondTable = (pObj->uTile & 0x100) != 0;
		Uint32 uRow  = ((pObj->uTile >> 4) + (ObjY >> 3)) & 0x0F;
		Uint32 uCol0 = pObj->uTile & 0x0F;
		Uint32 uYoff = ObjY & 7;
		Int32 iTileX;
		Int32 nTileCount;
		Int32 iCol;
		Int32 iColStep;

#if SNDBG_DEEP
		if (bTrace && uTraceObjects < 8u)
		{
			Uint32 uTraceHash = 2166136261u;
			Uint32 uFirstAddr = 0;
			Uint32 uLastAddr = 0;
			Int32 iTraceTile;

			for (iTraceTile = 0; iTraceTile < (pObj->uWidth >> 3);
			     iTraceTile++)
			{
				Int32 iSource = _SnesPPUOBJSourceColumn(iTraceTile,
					pObj->uWidth, pObj->bHFlip);
				Uint32 uTraceTile = (uRow << 4) |
					((uCol0 + iSource) & 0x0F);
				Uint32 uTraceAddr = uBaseAddr + uTraceTile * 16;
				Uint32 uWord0;
				Uint32 uWord8;

				if (bSecondTable)
					uTraceAddr += uNameSelect;
				uTraceAddr = (uTraceAddr & 0x7FFF) + uYoff;
				if (!iTraceTile)
					uFirstAddr = uTraceAddr;
				uLastAddr = uTraceAddr;
				uWord0 = pVram[uTraceAddr];
				uWord8 = pVram[uTraceAddr + 8];
				uTraceHash = (uTraceHash ^ uWord0) * 16777619u;
				uTraceHash = (uTraceHash ^ uWord8) * 16777619u;
			}
			DLog("[snes-obj-trace] f=%u line=%d idx=%u xy=%d/%u wh=%u/%u tile/row/yoff=%03X/%X/%u pal/pri/h/vx=%u/%u/%u/%u addr=%04X..%04X vhash=%08X",
				(unsigned)g_DbgCaptureFrameNo, (int)iLine,
				(unsigned)pObjList[nObjList], (int)ObjX,
				(unsigned)pObj->uPosY, (unsigned)pObj->uWidth,
				(unsigned)pObj->uHeight, (unsigned)pObj->uTile,
				(unsigned)uRow, (unsigned)uYoff, (unsigned)pObj->uPal,
				(unsigned)pObj->uPri, (unsigned)pObj->bHFlip,
				(unsigned)pObj->uVXOR, (unsigned)uFirstAddr,
				(unsigned)uLastAddr, (unsigned)uTraceHash);
			uTraceObjects++;
		}
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
        extern Bool g_RomLabScanlineMetaCache;
        extern Uint32 g_RomLabOBJRangeUses;
        if (!g_RomLabScanlineMetaCache)
            _SnesPPUOBJCountedTileRange(pObj->uPosX, ObjX, pObj->uWidth,
                &iTileX, &nTileCount);
        else
#endif
        {
            iTileX = pObj->uTileRange >> 4;
            nTileCount = pObj->uTileRange & 15;
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
            ++g_RomLabOBJRangeUses;
#endif
        }
		ObjX += iTileX << 3;
		uSize = nTileCount << 3;
		if (pObj->bHFlip)
		{
			iCol = (pObj->uWidth >> 3) - 1 - iTileX;
			iColStep = -1;
		} else
		{
			iCol = iTileX;
			iColStep = 1;
		}

		while (uSize > 0)
		{
			uTile = (uRow << 4) | ((uCol0 + iCol) & 0x0F);
			uTileAddr = uBaseAddr + uTile * 16;
			if (bSecondTable)
				uTileAddr += uNameSelect;
			Uint32 uRowAddr = (uTileAddr & 0x7FFF) + uYoff;

#if SNPPU_OBJ_CACHE
			{
				Uint64 uRowData;

				if (SnesPPUChrCacheLookup4(&_SnesPPU_ChrCache,
					uRowAddr, pObj->bHFlip, &uRowData, &uOpaque))
				{
#if SNDBG_LOG
					uCacheHits++;
#endif
				}
				else
				{
					const SnesPPUTile4T *pTile4 =
						(const SnesPPUTile4T *)(pVram + uRowAddr);
					Uint32 uPlane0 = pTile4->uPlane01[0][0];
					Uint32 uPlane1 = pTile4->uPlane01[0][1];
					Uint32 uPlane2 = pTile4->uPlane23[0][0];
					Uint32 uPlane3 = pTile4->uPlane23[0][1];
#if SNDBG_LOG
					uCacheMisses++;
#endif
					_DecodeOBJRow4(&SNPPU_BG_PLANE_LOOKUP[0],
						SNPPU_BG_HFLIP_LOOKUP[1], uPlane0, uPlane1,
						uPlane2, uPlane3, &uTile0, &uTile1, &uOpaque);
					uRowData = (Uint64)uTile0 | ((Uint64)uTile1 << 32);
					SnesPPUChrCacheStore4(&_SnesPPU_ChrCache,
						uRowAddr, uRowData, uOpaque);
					if (pObj->bHFlip)
						SnesPPUChrCacheFlipRow(&uRowData, &uOpaque);
				}
				uTile0 = (Uint32)uRowData;
				uTile1 = (Uint32)(uRowData >> 32);
			}
#else
			{
				const SnesPPUTile4T *pTile4 =
					(const SnesPPUTile4T *)(pVram + uRowAddr);
				Uint32 uPlane0 = pTile4->uPlane01[0][0];
				Uint32 uPlane1 = pTile4->uPlane01[0][1];
				Uint32 uPlane2 = pTile4->uPlane23[0][0];
				Uint32 uPlane3 = pTile4->uPlane23[0][1];
				_DecodeOBJRow4(pLookup, pHFlip, uPlane0, uPlane1,
					uPlane2, uPlane3, &uTile0, &uTile1, &uOpaque);
			}
#endif
			/* Transparent OBJ tiles still consume one of the hardware's 34
			   fetch slots, but they can never affect priority, windows or the
			   output pixels. Keep a separate hardware fetch count and compact
			   only visible tiles into ObjLine so the later compositor does not
			   walk/write entries that are guaranteed to be no-ops. */
			nFetchedTiles++;
#if SNPPU_OBJ_SKIP_EMPTY
			if (uOpaque)
#endif
			{
				uTile0 |= uPalette;
				uTile1 |= uPalette;

				// store tile data
				((Uint32 *)pObjLine->uData)[0] = uTile0;
				((Uint32 *)pObjLine->uData)[1] = uTile1;
				pObjLine->uData[SNPPU_BGPLANE_OPAQUE] = (Uint8)uOpaque;

				// store objline
				pObjLine->uPri  = pObj->uPri;
				pObjLine->uPal  = pObj->uPal;
				pObjLine->iPosX = ObjX;
				pObjLine++;
				nObjLine++;
			}
			if (nFetchedTiles >= MaxObj8Line) goto FetchOBJDone;

			/* OBJ fetch always advances left-to-right. H-flip mirrors the
			   source column, not the fetch position; this matters when the
			   hardware stops at the 34-tile scanline limit. */
			ObjX += 8;
			uSize -= 8;
			iCol += iColStep;
		}
		}

		// next obj
//		pObjList++;
//		nObjList--;
	}

FetchOBJDone:
	if (pFetchedTiles)
		*pFetchedTiles = nFetchedTiles;
#if SNDBG_LOG && SNPPU_OBJ_CACHE
	g_DbgObjCacheHits += uCacheHits;
	g_DbgObjCacheMisses += uCacheMisses;
#endif
	return nObjLine;
}

static void _ClearLinePlanar(SNMaskT *pPlanes, Int32 nPlanes)
{
	Int32 iPlane;
	for (iPlane=0; iPlane < nPlanes; iPlane++)
	{
		SNMaskClear(&pPlanes[iPlane]);
	}
}

#if SNPPU_BG_CACHE && SNPPURENDER_CHR64 && SNPPU_BG_CACHE_ROWMEMO && \
    (SNPPU_BG_CACHE_MODE1 || ((SNPPU_BG_CACHE_MODE0 || SNPPU_BG_CACHE_MODE3) && SNPPU_BG_CACHE_EARLY_MODE03))
/* On an exact dependency-memo + decoded-line hit the tile descriptors
   are not needed. This also covers fine-Y changes inside a resident tile
   row. Retain valid descriptors only when the coarse state is identical;
   otherwise a later miss must refetch every tile. */
static __attribute__((noinline)) Bool _SnesPPUTryEarlyNormalLine(
    SnesRender8pInfoT *render, Uint32 bg, const SnesBGInfoT *info,
    Uint32 state, Uint32 config, Uint32 mode, const Uint8 **composePixels)
{
    const Uint32 delta = state ^ render->uBGVramAddr[bg];
    const Bool borrowed = (render->BGBorrowedMask & (1u << bg)) != 0;
    if (!delta && !borrowed) return FALSE;
    const Bool sameDescriptors = (delta & 0xffffu) == 0;
    // Fine-X-only changes reuse the same resident pixels, as FetchBG does.
    const Bool copyPixels = borrowed || !sameDescriptors || (delta & (7u << 24));
    Uint32 generation;
#if SNDBG_LOG
    const Uint32 start = ProfCtrGetCycle();
#endif
    if (!_SnesPPU_BGLineVram.TryBGLineGeneration(bg, state, config, mode, info, 33, generation))
        return FALSE;
#if SNDBG_LOG
    const Uint32 validated = ProfCtrGetCycle();
#endif
    const Uint32 slot = SnesPPUBGLineCacheIndex(state, info->uChrSize);
    SnesPPUBGLineCacheEntryT &primary = _SnesPPU_BGLineCache[bg][slot];
    if (primary.uReady && SnesPPUBGLineCacheKeyMatches(&primary.Key, generation, state, bg, mode, info))
    {
        render->BGBorrowedMask &= ~(1u << bg);
        const Bool materialize = _SnesPPUSelectCachedPixels(render, bg, composePixels,
            primary.uMain, primary.uMainMaskClass, copyPixels, TRUE);
        _SnesPPURestoreBGLine(&primary, render, bg, FALSE, info->uScrollX & 7u, materialize, 0);
#if SNPPU_BG_LINE_CACHE_WAYS > 1
        _SnesPPU_BGLineCacheVictim[bg][slot] = 1;
#endif
    }
#if SNPPU_BG_LINE_CACHE_WAYS > 1
    else
    {
        SnesPPUBGLineCacheNormalEntryT &secondary = _SnesPPU_BGLineCacheNormal[bg][slot];
        if (!secondary.uReady || !SnesPPUBGLineCacheKeyMatches(&secondary.Key, generation, state, bg, mode, info))
            return FALSE;
        render->BGBorrowedMask &= ~(1u << bg);
        const Bool materialize = _SnesPPUSelectCachedPixels(render, bg, composePixels,
            secondary.uMain, secondary.uMainMaskClass, copyPixels, TRUE);
        _SnesPPURestoreBGLineNormal(&secondary, render, bg, info->uScrollX & 7u, materialize, 0);
        _SnesPPU_BGLineCacheVictim[bg][slot] = 0;
    }
#else
    else return FALSE;
#endif
    render->uBGVramAddr[bg] = sameDescriptors ? state : 0xffffffffu;
#if SNDBG_LOG
    ++g_DbgBGLineCacheHits;
    ++g_DbgBGLineEarlyHits;
    g_TmgCycBGLineValidate += validated - start;
    g_TmgCycBGLineRestore += ProfCtrGetCycle() - validated;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
    ++g_RomLabEarlyBGHits;
#endif
    return TRUE;
}
#endif

// Keep the BG fetch/decode working set separate from the compositor.
__attribute__((noinline))
void SnesPPURender::FetchLineBackgrounds(Int32 iLine, SnesRender8pInfoT *pRenderInfo,
    const SnesBGInfoT *BGInfo, const SnesPPURegsT *pRegs, Uint8 uBGMode,
    Uint8 uFetchLayers, SNMaskT **composePlanes, const Uint8 **composePixels)
{
	if ((pRegs->bgmode&7)!=7)
	{
		Int32 iBG;
		Uint8 uBGFlags[4];
		Uint16 *pOffset = NULL;
		Uint32 uOffsetOR = 0;
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
        SnesPPUOptLineEntry *optStore[2] = {NULL, NULL};
        SnesRenderTileT *optTiles[2] = {NULL, NULL};
#endif

        if (((pRegs->bgmode&7)==2 || (pRegs->bgmode&7)==4 || (pRegs->bgmode&7)==6) &&
		    (uFetchLayers & (SNESPPU_MASK_BG1 | SNESPPU_MASK_BG2)))
		{
			pOffset = pRenderInfo->BGOffset;

			// fetch offsets
#if SNDBG_LOG
			Uint32 _tBGOffset = ProfCtrGetCycle();
#endif
			uOffsetOR  = FetchOffset(&BGInfo[2], pOffset, iLine, pRenderInfo->uBGVramAddr[2], (pRegs->bgmode&7)!=4 ? TRUE : FALSE);
#if SNDBG_LOG
			g_TmgCycBGOffset += ProfCtrGetCycle() - _tBGOffset;
#endif
		}

		/* Exact dependency-layout key for the rowmemo hot path. Keep the full
		   BGMODE byte (including tile-size bits), not only its low mode bits.
		   Full NBA bytes are intentional: an unrelated nibble can only cause
		   an extra cold validation, never stale pixels. */
		const Uint32 uBGDepConfig[4] =
		{
			(Uint32)pRegs->bgmode | ((Uint32)pRegs->bg1sc << 8) | ((Uint32)pRegs->bg12nba << 16),
			(Uint32)pRegs->bgmode | ((Uint32)pRegs->bg2sc << 8) | ((Uint32)pRegs->bg12nba << 16),
			(Uint32)pRegs->bgmode | ((Uint32)pRegs->bg3sc << 8) | ((Uint32)pRegs->bg34nba << 16),
			(Uint32)pRegs->bgmode | ((Uint32)pRegs->bg4sc << 8) | ((Uint32)pRegs->bg34nba << 16)
		};

#if SNDBG_LOG
		Uint32 _tBGMap = ProfCtrGetCycle();
#endif
		for (iBG=0; iBG <= 3; iBG++)
		{
			if (!(uFetchLayers & (1 << iBG)))
			{
				uBGFlags[iBG] = 0;
				continue;
			}

            const Bool offsetActive = (uOffsetOR & (0x2000 << iBG)) != 0;
#if SNPPU_BG_CACHE && SNPPURENDER_CHR64 && SNPPU_BG_CACHE_ROWMEMO && \
    (SNPPU_BG_CACHE_MODE1 || ((SNPPU_BG_CACHE_MODE0 || SNPPU_BG_CACHE_MODE3) && SNPPU_BG_CACHE_EARLY_MODE03))
            if (
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                g_RomLabEarlyBGCache &&
#endif
                ((uBGMode == 0 && SNPPU_BG_CACHE_MODE0 && SNPPU_BG_CACHE_EARLY_MODE03) ||
                 (uBGMode == 1 && SNPPU_BG_CACHE_MODE1) ||
                 (uBGMode == 3 && SNPPU_BG_CACHE_MODE3 && SNPPU_BG_CACHE_EARLY_MODE03)) &&
                iLine >= 0 && !offsetActive && !BGInfo[iBG].uMosaic &&
                BGInfo[iBG].uBitDepth)
            {
                const Uint32 state = SnesPPUBGNormalFetchState(&BGInfo[iBG], iLine);
                const Uint32 delta = state ^ pRenderInfo->uBGVramAddr[iBG];
                const Bool sameDescriptors = (delta & 0xffffu) == 0;
                // The ordinary Mode 1 path keeps every valid map descriptor.
                // Crossing into a different tile row uses the normal fetch;
                // skipping it speculatively can force another fetch on a later miss.
                if ((sameDescriptors || uBGMode != 1 || SNPPU_BG_CACHE_EARLY_MODE1) &&
                    _SnesPPUTryEarlyNormalLine(pRenderInfo, iBG, &BGInfo[iBG], state,
                        uBGDepConfig[iBG], uBGMode, composePixels))
                {
                    uBGFlags[iBG] = 0;
                    continue;
                }
                if (uBGMode == 1 && sameDescriptors)
                {
                    uBGFlags[iBG] = 0;
                    if (delta & (7u << 16))
                        uBGFlags[iBG] |= SNPPU_BGFLAGS_FETCHPAL;
                    if ((delta & (7u << 24)) || (pRenderInfo->BGBorrowedMask & (1u << iBG)))
                        uBGFlags[iBG] |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
                    pRenderInfo->uBGVramAddr[iBG] = state;
                    continue;
                }
            }
#endif
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
                if (
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                    g_RomLabOptCache &&
#endif
                    uBGMode == 2 && iBG < 2 && iLine >= 0 && iLine < 256 &&
                    (offsetActive || SNPPU_BG_CACHE_MODE2_NORMAL) &&
                    BGInfo[iBG].uChrSize == 0 && BGInfo[iBG].uBitDepth == 4 &&
                    BGInfo[iBG].uMosaic == 0)
                {
                    const Uint32 index = offsetActive ? (Uint32)iLine :
                        ((BGInfo[iBG].uScrollY + (Uint32)iLine) & 255u);
                    SnesPPUOptLineEntry &entry = _SnesPPU_OptLines[iBG][index];
                    const SnesPPUOptLineKey key = SnesPPUOptMakeKey(BGInfo[iBG], BGInfo[2], offsetActive, iLine);
#if SNDBG_LOG
                    const Uint32 tValidate = ProfCtrGetCycle();
#endif
                    const Bool hit = entry.Matches(key, _SnesPPU_BGLineVram, &_SnesPPU_OptPageMemo);
#if SNDBG_LOG
                    g_TmgCycBGLineValidate += ProfCtrGetCycle() - tValidate;
#endif
                    if (hit)
                    {
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                        ++g_RomLabOptHits;
                        if (!offsetActive) ++g_RomLabNormalMode2Hits;
#endif
#if SNDBG_LOG
                        const Uint32 tRestore = ProfCtrGetCycle();
#endif
                        composePlanes[iBG] = entry.planes;
                        composePixels[iBG] = (const Uint8 *)entry.planes;
                        pRenderInfo->BGBorrowedMask &= ~(1u << iBG);
                        // The scratch planes are not populated on a hit.
                        // A later miss must decode them before composing.
                        pRenderInfo->BGMaskClass[iBG] = entry.maskClass;
                        // Ordinary FetchBG must not reuse descriptors from a different line.
                        pRenderInfo->uBGVramAddr[iBG] = 0xFFFFFFFFu;
                        uBGFlags[iBG] = 0;
#if SNDBG_LOG
                        g_DbgBGLineCacheHits++;
                        ++g_DbgMode2Cache[offsetActive ? 1 : 0][0];
                        g_TmgCycBGLineRestore += ProfCtrGetCycle() - tRestore;
#endif
                        continue;
                    }
                    if (offsetActive)
                    {
                        SnesPPUOptMapEntry &map = _SnesPPU_OptMaps[iBG][index];
                        SnesPPUOptMapPolicy &policy = _SnesPPU_OptMapPolicy[iBG];
                        const Bool probe = policy.Probe();
                        const Bool mapHit = probe && map.Matches(key, _SnesPPU_BGLineVram);
                        if (probe) policy.Record(mapHit);
                        if (mapHit)
                        {
                            optTiles[iBG] = map.tiles;
                            uBGFlags[iBG] = SNPPU_BGFLAGS_FETCHCHR |
                                SNPPU_BGFLAGS_FETCHPAL | SNPPU_BGFLAGS_OFFSET;
#if SNDBG_LOG
                            ++g_DbgOptMapHits;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                            ++g_RomLabOptMapHits;
#endif
                            // Pixel data may be stale; only tile metadata is reused.
                        }
                        else
                        {
                            const Bool store = probe;
                            SnesRenderTileT *tiles = store ? map.tiles : pRenderInfo->Tiles[iBG];
                            uBGFlags[iBG] = FetchBGOffset(&BGInfo[iBG],
                                tiles, 33, iLine, pOffset,
                                0x2000 << iBG, FALSE);
                            if (store)
                            {
                                optTiles[iBG] = map.tiles;
                                map.Store(key, BGInfo[iBG], BGInfo[2], _SnesPPU_BGLineVram);
                            }
                            else
                            {
#if SNDBG_LOG
                                ++g_DbgOptMapBypass;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                                ++g_RomLabOptMapBypass;
#endif
                            }
                        }
                        pRenderInfo->uBGVramAddr[iBG] = 0xFFFFFFFFu;
                    }
                    if (entry.ShouldStore(key))
                    {
                        optStore[iBG] = &entry;
                        // FetchBG can retain valid map descriptors within a tile row.
                        // Force only CHR decoding below if it would otherwise reuse pixels.
#if SNDBG_LOG
                        g_DbgBGLineCacheMisses++;
                        ++g_DbgMode2Cache[offsetActive ? 1 : 0][1];
#endif
                    }
#if SNDBG_LOG
                    else ++g_DbgMode2Cache[offsetActive ? 1 : 0][2];
#endif
                    if (offsetActive) continue;
                }
#if SNDBG_LOG
                else if (uBGMode == 2 && iBG < 2) ++g_DbgMode2Cache[offsetActive ? 1 : 0][3];
#endif
#endif
			if (offsetActive)
			{
				// fetch BGline with offset
				PROF_ENTER("FetchBGOffset");
				uBGFlags[iBG] = FetchBGOffset(&BGInfo[iBG], pRenderInfo->Tiles[iBG], 33, iLine, pOffset, (0x2000 << iBG), ((pRegs->bgmode&7)==4 ? TRUE : FALSE));
				PROF_LEAVE("FetchBGOffset");

				// invalidate cache
				pRenderInfo->uBGVramAddr[iBG] = 0xFFFFFFFF;
			} else
			{
				// fetch line without offset
				PROF_ENTER("FetchBG");
				uBGFlags[iBG] = FetchBG(&BGInfo[iBG], pRenderInfo->Tiles[iBG], 33, iLine, pRenderInfo->uBGVramAddr[iBG]);
                if (BGInfo[iBG].uBitDepth && (pRenderInfo->BGBorrowedMask & (1u << iBG)))
                    uBGFlags[iBG] |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
                if (iBG < 2 && optStore[iBG])
                    uBGFlags[iBG] |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
#endif
                PROF_LEAVE("FetchBG");
			}
		}
#if SNDBG_LOG
		g_TmgCycBGMap += ProfCtrGetCycle() - _tBGMap;
		Uint32 _tBGChr = ProfCtrGetCycle();
#endif

		PROF_ENTER("BGCHR");

		for (iBG=0; iBG <= 3; iBG++)
		{
			/* Fine X also moves opacity/priority masks. FETCHPAL is the legacy
			   name of this flag; the indexed compositor must consume it even
			   when the world row and its CHR bytes did not change. */
			if (uBGFlags[iBG] & (SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL))
			{
				pRenderInfo->BGMaskClass[iBG] = 0;
                pRenderInfo->BGBorrowedMask &= ~(1u << iBG);
				const Bool bHiresPair =
					(uBGMode == 5 && iBG < 2 &&
					 BGInfo[iBG].uBitDepth != 0);
				if (bHiresPair)
                {
                    pRenderInfo->BGMaskClass[iBG + 2] = 0;
                    pRenderInfo->BGBorrowedMask &= ~(1u << (iBG + 2));
                }
				Uint8 TempMask[2][SNPPU_BGPLANE_SIZE] _ALIGN(8);
				Uint8 SubMask[2][SNPPU_BGPLANE_SIZE] _ALIGN(8);
				Int32 nFetchTiles = 33;
				Int32 iFetchTile = 0;
				SnesRenderTileT *pFetchTiles = pRenderInfo->Tiles[iBG];
#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
                if (iBG < 2 && optTiles[iBG]) pFetchTiles = optTiles[iBG];
#endif

#if SNPPU_BG_CACHE && SNPPURENDER_CHR64
				SnesPPUBGLineCacheEntryT *pLineCache = NULL;
#if SNPPU_BG_LINE_CACHE_WAYS > 1
				SnesPPUBGLineCacheNormalEntryT *pNormalLineCache = NULL;
#endif
				/* Keep every raster input exact. Mode 2/4/6 and offset-per-tile
				   stay on the established decoder. Mosaic is keyed by phase. */
				if (((uBGMode == 0 && SNPPU_BG_CACHE_MODE0) ||
				     (uBGMode == 1 && SNPPU_BG_CACHE_MODE1) ||
				     (uBGMode == 3 && SNPPU_BG_CACHE_MODE3) ||
				     (uBGMode == 5 && SNPPU_BG_CACHE_MODE5)) &&
				    !(uBGFlags[iBG] & SNPPU_BGFLAGS_OFFSET) &&
				    (BGInfo[iBG].uMosaic == 0 || SNPPU_BG_CACHE_MOSAIC) &&
				    iLine >= 0)
				{
#if SNDBG_LOG
					Uint32 _tLineValidate = ProfCtrGetCycle();
#endif
					Uint32 uBGGeneration = _SnesPPU_BGLineVram.GetBGLineGeneration(
						(Uint32)iBG, pRenderInfo->uBGVramAddr[iBG],
						uBGDepConfig[iBG], uBGMode, &BGInfo[iBG],
						pRenderInfo->Tiles[iBG], 33u);
#if SNDBG_LOG
					g_TmgCycBGLineValidate += ProfCtrGetCycle() - _tLineValidate;
#endif
					Uint32 uLineCacheIndex = SnesPPUBGLineCacheIndex(
						pRenderInfo->uBGVramAddr[iBG],
						BGInfo[iBG].uChrSize);
					SnesPPUBGLineCacheEntryT *pPrimary =
						&_SnesPPU_BGLineCache[iBG][uLineCacheIndex];

					if (pPrimary->uReady &&
					    SnesPPUBGLineCacheKeyMatches(&pPrimary->Key,
						uBGGeneration,
						pRenderInfo->uBGVramAddr[iBG], iBG,
						uBGMode, &BGInfo[iBG]))
					{
#if SNDBG_LOG
						Uint32 _tLineRestore = ProfCtrGetCycle();
#endif
                        const Bool copy = _SnesPPUSelectCachedPixels(pRenderInfo, iBG,
                            composePixels, pPrimary->uMain, pPrimary->uMainMaskClass,
                            (uBGFlags[iBG] & SNPPU_BGFLAGS_FETCHCHR) != 0,
                            !bHiresPair && uBGMode != 5 && !BGInfo[iBG].uMosaic);
						_SnesPPURestoreBGLine(pPrimary, pRenderInfo,
							iBG, bHiresPair, BGInfo[iBG].uScrollX & 7u, copy, BGInfo[iBG].uMosaic);
#if SNDBG_LOG
						g_TmgCycBGLineRestore += ProfCtrGetCycle() - _tLineRestore;
#endif
#if SNPPU_BG_LINE_CACHE_WAYS > 1
						_SnesPPU_BGLineCacheVictim[iBG][uLineCacheIndex] = 1;
#endif
#if SNDBG_LOG
						g_DbgBGLineCacheHits++;
#endif
						continue;
					}

#if SNPPU_BG_LINE_CACHE_WAYS > 1
					/* The compact second way is valid only for normal-resolution
					   lines. Split-screen games often alternate two horizontal tile
					   windows at the same wrapped Y coordinate. */
					SnesPPUBGLineCacheNormalEntryT *pSecondary =
						&_SnesPPU_BGLineCacheNormal[iBG][uLineCacheIndex];
					if (!bHiresPair && pSecondary->uReady &&
					    SnesPPUBGLineCacheKeyMatches(&pSecondary->Key,
						uBGGeneration,
						pRenderInfo->uBGVramAddr[iBG], iBG,
						uBGMode, &BGInfo[iBG]))
					{
#if SNDBG_LOG
						Uint32 _tLineRestore = ProfCtrGetCycle();
#endif
                        const Bool copy = _SnesPPUSelectCachedPixels(pRenderInfo, iBG,
                            composePixels, pSecondary->uMain, pSecondary->uMainMaskClass,
                            (uBGFlags[iBG] & SNPPU_BGFLAGS_FETCHCHR) != 0,
                            uBGMode != 5 && !BGInfo[iBG].uMosaic);
						_SnesPPURestoreBGLineNormal(pSecondary, pRenderInfo,
							iBG, BGInfo[iBG].uScrollX & 7u, copy, BGInfo[iBG].uMosaic);
#if SNDBG_LOG
						g_TmgCycBGLineRestore += ProfCtrGetCycle() - _tLineRestore;
#endif
						_SnesPPU_BGLineCacheVictim[iBG][uLineCacheIndex] = 0;
#if SNDBG_LOG
						g_DbgBGLineCacheHits++;
#endif
						continue;
					}
#endif

					/* A short horizontal move retains the overlapping cells.
					   Copy before replacement can overwrite the source key. */
					SnesPPUBGLineCacheEntryT *pOverlap = NULL;
					// The eight-pixel overlap is valid for normal-resolution rows.
                    // Native hires pairs require both physical phases to be decoded
                    // together; mixed Mode 2/5 transitions expose stale edge pixels.
                    Int32 nScrollStep = pPrimary->uReady && !bHiresPair ?
						SnesPPUBGLineCacheScrollStep(&pPrimary->Key,
							uBGGeneration, pRenderInfo->uBGVramAddr[iBG],
							iBG, uBGMode, &BGInfo[iBG]) : 0;
					if (nScrollStep) pOverlap = pPrimary;
#if SNPPU_BG_LINE_CACHE_WAYS > 1
					SnesPPUBGLineCacheNormalEntryT *pNormalOverlap = NULL;
					if (!nScrollStep && !bHiresPair && pSecondary->uReady)
					{
						nScrollStep = SnesPPUBGLineCacheScrollStep(&pSecondary->Key,
							uBGGeneration, pRenderInfo->uBGVramAddr[iBG],
							iBG, uBGMode, &BGInfo[iBG]);
						if (nScrollStep) pNormalOverlap = pSecondary;
					}
#endif

					/* ScrollStep accepts only X changes and an identical Y/size key.
					   Those changes cannot select another world-row slot. */
					if (nScrollStep)
					{
						if (pOverlap)
						{
							SnesPPUBGLineCacheCopyOverlap(
								(Uint8 *)pRenderInfo->BGPlanes[iBG], TempMask[0], TempMask[1],
								pOverlap->uMain, pOverlap->uMainOpaque, pOverlap->uMainPriority,
								nScrollStep);
							if (bHiresPair)
								SnesPPUBGLineCacheCopyOverlap(
									(Uint8 *)pRenderInfo->BGPlanes[iBG + 2], SubMask[0], SubMask[1],
									pOverlap->uSub, pOverlap->uSubOpaque, pOverlap->uSubPriority,
									nScrollStep);
						}
#if SNPPU_BG_LINE_CACHE_WAYS > 1
						else
							SnesPPUBGLineCacheCopyOverlap(
								(Uint8 *)pRenderInfo->BGPlanes[iBG], TempMask[0], TempMask[1],
								pNormalOverlap->uMain, pNormalOverlap->uMainOpaque,
								pNormalOverlap->uMainPriority, nScrollStep);
#endif
						nFetchTiles = nScrollStep > 0 ? nScrollStep : -nScrollStep;
						iFetchTile = nScrollStep > 0 ? 33 - nFetchTiles : 0;
						pFetchTiles += iFetchTile;
#if SNDBG_LOG
						g_DbgBGLineCacheScrolls++;
#endif
					}

					/* Empty entries win. Once both ways are populated, replace the
					   least recently used one. Native hires always uses the complete
					   primary entry because it must retain both physical phases. */
#if SNPPU_BG_LINE_CACHE_WAYS > 1
					if (!bHiresPair && pPrimary->uReady &&
					    (!pSecondary->uReady ||
					     _SnesPPU_BGLineCacheVictim[iBG][uLineCacheIndex] == 1))
					{
						pNormalLineCache = pSecondary;
						pNormalLineCache->uReady = FALSE;
						SnesPPUBGLineCacheSetKey(&pNormalLineCache->Key,
							uBGGeneration,
							pRenderInfo->uBGVramAddr[iBG], iBG,
							uBGMode, &BGInfo[iBG]);
						_SnesPPU_BGLineCacheVictim[iBG][uLineCacheIndex] = 0;
					}
					else
#endif
					{
						pLineCache = pPrimary;
						pLineCache->uReady = FALSE;
						SnesPPUBGLineCacheSetKey(&pLineCache->Key,
						uBGGeneration,
						pRenderInfo->uBGVramAddr[iBG], iBG,
						uBGMode, &BGInfo[iBG]);
#if SNPPU_BG_LINE_CACHE_WAYS > 1
						_SnesPPU_BGLineCacheVictim[iBG][uLineCacheIndex] = 1;
#endif
					}
#if SNDBG_LOG
					g_DbgBGLineCacheMisses++;
#endif
				}
#if SNDBG_LOG
				else
				{
					#if SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
                    if (iBG >= 2 || !optStore[iBG])
#endif
                    g_DbgBGLineCacheBypasses++;
                }
#endif
#endif
#if SNDBG_LOG
				g_DbgBGChrRows += nFetchTiles;
				if (BGInfo[iBG].uBitDepth == 2)
					g_DbgBGChrRowsByDepth[0] += nFetchTiles;
				else if (BGInfo[iBG].uBitDepth == 4)
					g_DbgBGChrRowsByDepth[1] += nFetchTiles;
				else if (BGInfo[iBG].uBitDepth == 8)
					g_DbgBGChrRowsByDepth[2] += nFetchTiles;
#endif

#if SNPPURENDER_CHR64
				if ((uBGMode == 5 || uBGMode == 6) && iBG < 2 &&
				    BGInfo[iBG].uBitDepth != 0)
				{
					const Int32 iSubPlane = iBG + 2;

					_FetchCHRHiresPair_64(
						(Uint8 *)pRenderInfo->BGPlanes[iBG] + iFetchTile * 8,
						(Uint8 *)pRenderInfo->BGPlanes[iSubPlane] + iFetchTile * 8,
						m_pPPU, &BGInfo[iBG], pFetchTiles, nFetchTiles,
						iLine, TempMask[0] + iFetchTile, SubMask[0] + iFetchTile,
						(uBGFlags[iBG]&SNPPU_BGFLAGS_OFFSET));

					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
						TempMask[0], (BGInfo[iBG].uScrollX & 7));
					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
						TempMask[1], (BGInfo[iBG].uScrollX & 7));
					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_OPAQUE],
						SubMask[0], (BGInfo[iBG].uScrollX & 7));
					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_PRI],
						SubMask[1], (BGInfo[iBG].uScrollX & 7));

					if (BGInfo[iBG].uMosaic > 0)
					{
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
							256, BGInfo[iBG].uMosaic + 1);
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
							256, BGInfo[iBG].uMosaic + 1);
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_OPAQUE],
							256, BGInfo[iBG].uMosaic + 1);
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iSubPlane][SNPPU_BGPLANE_PRI],
							256, BGInfo[iBG].uMosaic + 1);
					}
				}
				else
				{
					_FetchCHR_64((Uint8 *)pRenderInfo->BGPlanes[iBG] + iFetchTile * 8,
						m_pPPU, &BGInfo[iBG], pFetchTiles, nFetchTiles,
						iLine, TempMask[0] + iFetchTile,
						(uBGFlags[iBG]&SNPPU_BGFLAGS_OFFSET), FALSE);
					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
						TempMask[0], (BGInfo[iBG].uScrollX & 7));
					_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
						TempMask[1], (BGInfo[iBG].uScrollX & 7));
					if (BGInfo[iBG].uMosaic > 0)
					{
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
							256, BGInfo[iBG].uMosaic + 1);
						_MosaicBGPlanar((Uint8 *)&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
							256, BGInfo[iBG].uMosaic + 1);
					}
				}
#else
				_FetchCHR((Uint8 *)pRenderInfo->BGPlanes[iBG], m_pPPU,
					&BGInfo[iBG], pRenderInfo->Tiles[iBG], 33, iLine,
					TempMask[0], (uBGFlags[iBG]&SNPPU_BGFLAGS_OFFSET));
				_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE],
					TempMask[0], (BGInfo[iBG].uScrollX & 7));
				_SnesPPUMaskSHL(&pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI],
					TempMask[1], (BGInfo[iBG].uScrollX & 7));
#endif

#if SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPURENDER_CHR64
                if (iBG < 2 && optStore[iBG])
                {
#if SNDBG_LOG
                    const Uint32 tStore = ProfCtrGetCycle();
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                    ++g_RomLabOptStores;
#endif
                    SnesPPUOptLineEntry &entry = *optStore[iBG];
                    entry.planes[SNPPU_BGPLANE_OPAQUE] = pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_OPAQUE];
                    entry.planes[SNPPU_BGPLANE_PRI] = pRenderInfo->BGPlanes[iBG][SNPPU_BGPLANE_PRI];
                    // These masks are already fine-X shifted and contain exactly
                    // 256 bits, unlike the raw 264-bit Mode 1/5 cache masks.
                    entry.maskClass = SNPPU_BG_MASKCLASS_VALID;
                    if (!SNMaskIsEmpty(&entry.planes[SNPPU_BGPLANE_OPAQUE])) entry.maskClass |= SNPPU_BG_MASKCLASS_OPAQUE_ANY;
                    if (!SNMaskIsEmpty(&entry.planes[SNPPU_BGPLANE_PRI])) entry.maskClass |= SNPPU_BG_MASKCLASS_PRIORITY_ANY;
                    if ((entry.planes[SNPPU_BGPLANE_OPAQUE].uMask64[0] == entry.planes[SNPPU_BGPLANE_PRI].uMask64[0]) &&
                        (entry.planes[SNPPU_BGPLANE_OPAQUE].uMask64[1] == entry.planes[SNPPU_BGPLANE_PRI].uMask64[1]) &&
                        (entry.planes[SNPPU_BGPLANE_OPAQUE].uMask64[2] == entry.planes[SNPPU_BGPLANE_PRI].uMask64[2]) &&
                        (entry.planes[SNPPU_BGPLANE_OPAQUE].uMask64[3] == entry.planes[SNPPU_BGPLANE_PRI].uMask64[3]))
                        entry.maskClass |= SNPPU_BG_MASKCLASS_PRIORITY_SAME;
                    if (entry.maskClass & SNPPU_BG_MASKCLASS_OPAQUE_ANY)
                        SnesPPUBGLineCacheCopyPixels((Uint8 *)entry.planes, (Uint8 *)pRenderInfo->BGPlanes[iBG]);
                    pRenderInfo->BGMaskClass[iBG] = entry.maskClass;
                    _SnesPPU_OptDependencyMemo[iBG].Set(entry, BGInfo[iBG], BGInfo[2], pFetchTiles,
                        (uBGFlags[iBG] & SNPPU_BGFLAGS_OFFSET) != 0, _SnesPPU_BGLineVram.uEpoch);
                    entry.epoch = _SnesPPU_BGLineVram.uEpoch;
#if SNDBG_LOG
                    g_TmgCycBGLineStore += ProfCtrGetCycle() - tStore;
#endif
                }
#endif
#if SNPPU_BG_CACHE && SNPPURENDER_CHR64
				if (pLineCache)
				{
#if SNDBG_LOG
					Uint32 _tLineStore = ProfCtrGetCycle();
#endif
					_SnesPPUStoreBGLine(pLineCache, pRenderInfo,
						iBG, bHiresPair, TempMask[0], TempMask[1],
						bHiresPair ? SubMask[0] : NULL,
						bHiresPair ? SubMask[1] : NULL);
#if SNDBG_LOG
					g_TmgCycBGLineStore += ProfCtrGetCycle() - _tLineStore;
#endif
				}
#if SNPPU_BG_LINE_CACHE_WAYS > 1
				else if (pNormalLineCache)
				{
#if SNDBG_LOG
					Uint32 _tLineStore = ProfCtrGetCycle();
#endif
					_SnesPPUStoreBGLineNormal(pNormalLineCache, pRenderInfo,
						iBG, TempMask[0], TempMask[1]);
#if SNDBG_LOG
					g_TmgCycBGLineStore += ProfCtrGetCycle() - _tLineStore;
#endif
				}
#endif
#endif
			}
		}
		PROF_LEAVE("BGCHR");
#if SNDBG_LOG
		g_TmgCycBGChr += ProfCtrGetCycle() - _tBGChr;
#endif
	} else
	{
		// mode 7
		PROF_ENTER("BGMODE7");
#if SNDBG_LOG
		Uint32 _tM7 = ProfCtrGetCycle();
#endif
        pRenderInfo->BGMaskClass[0] = 0;
        pRenderInfo->BGMaskClass[1] = 0;
        if (uFetchLayers & (SNESPPU_MASK_BG1 | SNESPPU_MASK_BG2))
            _FetchMode7((Uint8 *)pRenderInfo->BGPlanes[0], m_pPPU, iLine,
                &pRenderInfo->BGPlanes[0][SNPPU_BGPLANE_PRI],
                &pRenderInfo->BGPlanes[0][SNPPU_BGPLANE_OPAQUE],
                (uFetchLayers & SNESPPU_MASK_BG2) ? pRenderInfo->BGPlanes[1] : NULL);
#if SNDBG_LOG
        g_TmgCycM7 += ProfCtrGetCycle() - _tM7;
#endif
        PROF_LEAVE("BGMODE7");
	}

}

void SnesPPURender::RenderLine8(Int32 iLine, SnesRender8pInfoT *pRenderInfo)
{
	SNMaskT BG3Pri;
	Bool bBG3Pri;
    SnesBGInfoT mode7Info[4];
    const SnesBGInfoT *BGInfo;
	SnesRenderObj8T *const ObjLine = m_ObjScratch;
	Int32 nObjLine;
	Int32 nObjFetchedTiles = 0;
	const SnesPPURegsT *pRegs = m_pPPU->GetRegs();
	const Uint8 uBGMode = pRegs->bgmode & 7;
	const Bool bOddField = m_pPPU->GetField();
	Uint8 tm = pRegs->tm & _tm;
	Uint8 tmw = pRegs->tmw & _tmw;
	Uint32 cgadsub =  (pRegs->cgadsub & 0x3F);
	Uint8 ts = (pRegs->ts & _ts);
	Uint8 tsw = pRegs->tsw & _tsw;
	Uint8 uFetchLayers;
	Bool bRendered;

	SNMaskT *pMain = pRenderInfo->Main;
	SNMaskT *pSub = pRenderInfo->Sub;
	SNMaskT *pBGWindow = pRenderInfo->BGWindow;
    SNMaskT *pMainAddSubMask = &pRenderInfo->MainAddSubMask;
	SNMaskT *pSubAddSubMask = &pRenderInfo->SubAddSubMask;
    SNPPUBlendInfoT &blend = pRenderInfo->BlendInfo;
    Uint8 *pMain8 = blend.uMain8;
    Uint8 *pSub8 = blend.uSub8;

	/* $2133.3 pseudo-hires displays alternating main/sub dots even when
	   ordinary color math is disabled, so TS remains a real picture source. */
	const Bool bPseudoHires =
		((pRegs->setini & SNESPPU_SETINI_PSEUDOHIR) != 0) &&
		(uBGMode != 5 && uBGMode != 6);
	const Bool bNativeHires = (uBGMode == 5 || uBGMode == 6);
#if CODE_PLATFORM == CODE_PS2
    blend.pBackdropSub = NULL;
    blend.pBackdropOpacity = NULL;
    blend.bBackdropAdd = uBGMode < 5 && !bPseudoHires &&
        (pRegs->cgwsel & 0xc2) == 0x02 && pRegs->cgadsub == 0x20 &&
        m_pPPU->GetIntensity() == 15;
#endif
	/* In modes 5/6 the sub screen is the even physical dot, not merely a
	   color-math operand. Dropping TS here throws away half of the 512-dot
	   picture and is exactly why hires text loses vertical strokes. */
	if (!bPseudoHires && !bNativeHires &&
	    (!(pRegs->cgwsel & 0x02) || cgadsub == 0))
		ts = 0;
    if (uBGMode == 7)
    {
        const Uint8 allowed = (pRegs->setini & 0x40) ? 0x13 : 0x11;
        tm &= allowed; ts &= allowed;
    }
	uFetchLayers = tm | ts;

#if SNDBG_LOG
	{
		Uint32 iLayer;
		for (iLayer = 0; iLayer < 4; iLayer++)
		{
			Uint8 uMask = (Uint8)(1u << iLayer);
			if (tm & uMask) g_DbgPPUMainLayerLines[iLayer]++;
			if (ts & uMask) g_DbgPPUSubLayerLines[iLayer]++;
			if (uFetchLayers & uMask) g_DbgPPUFetchLayerLines[iLayer]++;
		}
	}
	g_DbgBGActiveLayers +=
		((uFetchLayers & SNESPPU_MASK_BG1) ? 1u : 0u) +
		((uFetchLayers & SNESPPU_MASK_BG2) ? 1u : 0u) +
		((uFetchLayers & SNESPPU_MASK_BG3) ? 1u : 0u) +
		((uFetchLayers & SNESPPU_MASK_BG4) ? 1u : 0u);
	Uint32 _tBGInfo = ProfCtrGetCycle();
#endif

	PROF_ENTER("DecodeBGInfo");
	SNTARGET_BEGIN(_targetBGInfo);
	if (uBGMode == 7)
	{
		/* _FetchMode7 le os registradores diretamente. Depois da busca, o
		   compositor generico usa somente estes campos de BG1. */
		mode7Info[0].uBitDepth = 8;
		mode7Info[0].uScrollX = 0;
        const Bool extbg = (pRegs->setini & 0x40) != 0;
        mode7Info[0].Priority = extbg ? 8 : 7;
        mode7Info[1].uBitDepth = extbg ? 7 : 0;
        mode7Info[1].uScrollX = 0;
        mode7Info[1].Priority = 4;
		mode7Info[2].uBitDepth = 0;
		mode7Info[3].uBitDepth = 0;
        BGInfo = mode7Info;
	}
	else
	{
		BGInfo = GetBGInfo(pRegs);
	}
	PROF_LEAVE("DecodeBGInfo");
	SNTARGET_END(BGFetch, _targetBGInfo);
#if SNDBG_LOG
	g_TmgCycBGInfo += ProfCtrGetCycle() - _tBGInfo;
#endif

	// fetch obj chr for visible objs
	PROF_ENTER("FetchOBJ");
#if SNDBG_LOG
	Uint32 _tObjA = ProfCtrGetCycle();
#endif
	if (uFetchLayers & SNESPPU_MASK_OBJ)
	{
		SNTARGET_BEGIN(_targetOBJFetch);
		nObjLine = _FetchOBJ(m_Objs, m_ObjLine[iLine], m_nObjLine[iLine],
			ObjLine, SNPPU_MAXOBJCHR, iLine, (pRegs->obsel & 7) << 13,
			_SnesPPUOBJNameSelect(pRegs->obsel), m_pPPU->GetVramPtr(0),
			m_pPPU->IsObjInterlace(), bOddField,
			&nObjFetchedTiles);
		SNTARGET_END(OBJ, _targetOBJFetch);
	}
	else
		nObjLine = 0;
#if SNDBG_LOG
	{
		Uint32 _dObjFetch = ProfCtrGetCycle() - _tObjA;
		g_TmgCycObj += _dObjFetch;
		g_TmgCycObjFetch += _dObjFetch;
	}
	{
		Bool _objEnabled = ((tm | ts) & SNESPPU_MASK_OBJ) != 0;
		#if SNDBG_DEEP
		Int32 _i;
		Uint32 _opaque = 0;
		for (_i = 0; _i < nObjLine; _i++)
			if (ObjLine[_i].uData[SNPPU_BGPLANE_OPAQUE] != 0) _opaque++;
		#endif

		if (_objEnabled) g_DbgObjEnabledLines++;
		g_DbgObjOamRefs += m_nObjLine[iLine];
		g_DbgObjTiles += nObjFetchedTiles;
		#if SNDBG_DEEP
		g_DbgObjOpaqueTiles += _opaque;
		if (_objEnabled && nObjFetchedTiles > 0 && _opaque == 0) g_DbgObjEmptyLines++;
		#endif
		if (m_nObjLine[iLine] >= SNPPU_MAXOBJ) g_DbgObjRangeLimitLines++;
		if (nObjFetchedTiles >= SNPPU_MAXOBJCHR) g_DbgObjLimitLines++;
		g_DbgObjOBSEL = pRegs->obsel;
		g_DbgObjTM = pRegs->tm;
		g_DbgObjTS = pRegs->ts;
		g_DbgObjPriority = pRegs->oampri.w;
	}
#endif
	PROF_LEAVE("FetchOBJ");
    // Borrow decoded pixels (and Mode 2 masks) for this scanline only.
    // No cached pointer escapes into persistent render state.
    SNMaskT *composePlanes[4] = {pRenderInfo->BGPlanes[0],
        pRenderInfo->BGPlanes[1], pRenderInfo->BGPlanes[2], pRenderInfo->BGPlanes[3]};
    const Uint8 *composePixels[4] = {(const Uint8 *)composePlanes[0],
        (const Uint8 *)composePlanes[1], (const Uint8 *)composePlanes[2],
        (const Uint8 *)composePlanes[3]};

	SNTARGET_BEGIN(_targetBGFetch);
	FetchLineBackgrounds(iLine, pRenderInfo, BGInfo, pRegs, uBGMode, uFetchLayers, composePlanes, composePixels);
	SNTARGET_END(BGFetch, _targetBGFetch);
	PROF_ENTER("RenderBG");
	SNTARGET_BEGIN(_targetBGMain);
#if SNDBG_LOG
	Uint32 _tBGMain = ProfCtrGetCycle();
#endif

	if (cgadsub & 0x20)
	{
		SNMaskSet(pMainAddSubMask);
	} else
	{
		SNMaskClear(pMainAddSubMask);
	}

	bBG3Pri = (pRegs->bgmode&8) && (tm & SNESPPU_MASK_BG3) && ((pRegs->bgmode&7)==1);

	// clear main screen
	SNMaskClear(&pMain[SNPPU_BGPLANE_PLANE7]);
	SNMaskClear(&pMain[SNPPU_BGPLANE_LAYER0]);
	SNMaskClear(&pMain[SNPPU_BGPLANE_LAYER1]);
	bRendered=FALSE;

	// render bg layers to main screen
	if (tm & SNESPPU_MASK_BG4)
		_RenderBG8(pMain8, pMain, composePlanes[3], composePixels[3], (tmw&SNESPPU_MASK_BG4) ? &pBGWindow[3] : NULL, BGInfo[3].uBitDepth,  pMainAddSubMask, cgadsub & SNESPPU_MASK_BG4, NULL, NULL, BGInfo[3].Priority, bRendered, BGInfo[3].uScrollX, pRenderInfo->BGMaskClass[3] );
	if (tm & SNESPPU_MASK_BG3)
		_RenderBG8(pMain8, pMain, composePlanes[2], composePixels[2], (tmw&SNESPPU_MASK_BG3) ? &pBGWindow[2] : NULL, BGInfo[2].uBitDepth,  pMainAddSubMask, cgadsub & SNESPPU_MASK_BG3, &BG3Pri, NULL, BGInfo[2].Priority, bRendered, BGInfo[2].uScrollX, pRenderInfo->BGMaskClass[2]);
	if (tm & SNESPPU_MASK_BG2)
		_RenderBG8(pMain8, pMain, composePlanes[1], composePixels[1], (tmw&SNESPPU_MASK_BG2) ? &pBGWindow[1] : NULL, BGInfo[1].uBitDepth,  pMainAddSubMask, cgadsub & SNESPPU_MASK_BG2, NULL, bBG3Pri ? &BG3Pri : NULL, BGInfo[1].Priority, bRendered, BGInfo[1].uScrollX, pRenderInfo->BGMaskClass[1]);
	if (tm & SNESPPU_MASK_BG1)
		_RenderBG8(pMain8, pMain, composePlanes[0], composePixels[0], (tmw&SNESPPU_MASK_BG1) ? &pBGWindow[0] : NULL, BGInfo[0].uBitDepth,  pMainAddSubMask, cgadsub & SNESPPU_MASK_BG1, NULL, bBG3Pri ? &BG3Pri : NULL, BGInfo[0].Priority, bRendered, BGInfo[0].uScrollX, pRenderInfo->BGMaskClass[0]);
	if (!bRendered)
		_ClearLinePlanar((SNMaskT *)pMain8, 8);
	SNTARGET_END(BGDraw, _targetBGMain);
#if SNDBG_LOG
	g_TmgCycBGMain += ProfCtrGetCycle() - _tBGMain;
#endif
	if (tm & SNESPPU_MASK_OBJ)
	{
#if SNDBG_LOG
		Uint32 _tObjB = ProfCtrGetCycle();
#endif
		_SnesPPURenderOBJ8(pMain8, pMain, ObjLine, nObjLine,  (tmw&SNESPPU_MASK_OBJ) ? &pBGWindow[4] : NULL, bBG3Pri ? &BG3Pri : NULL,
			pMainAddSubMask, (cgadsub & 0x10) ? 1 : 0,
			(uBGMode == 7 && (pRegs->cgwsel & 1)) ? &pMain[SNPPU_BGPLANE_PLANE7] : NULL);
#if SNDBG_LOG
		{
			Uint32 _dObjDraw = ProfCtrGetCycle() - _tObjB;
			g_TmgCycObj += _dObjDraw;
			g_TmgCycObjDraw += _dObjDraw;
		}
#endif
	}

	/* Main composition has resolved priorities, windows and OBJ palettes.
	   Without any eligible main pixel, neither sub colour nor halving can
	   affect this line. Preserve TS when it supplies visible hires dots. */
	if (!bPseudoHires && !bNativeHires && SNMaskIsEmpty(pMainAddSubMask))
	{
		SNMaskClear(pSubAddSubMask);
		PROF_LEAVE("RenderBG");
		return;
	}

#if CODE_PLATFORM == CODE_PS2
	/* O caminho direto do GS, escolhido logo depois por RenderLine(), usa
	   apenas a tela principal. Evite montar uma subtela que sera descartada. */
	if (!bPseudoHires && !bNativeHires &&
	    cgadsub == 0 && (pRegs->cgwsel & 0xC0) == 0 &&
	    m_pPPU->GetIntensity() == 15)
	{
		PROF_LEAVE("RenderBG");
		return;
	}

	/* With CGWSEL.1 clear, normal-resolution colour math always uses COLdata
	   as its second operand.  TS was already removed from uFetchLayers above;
	   leave its half-colour eligibility fully enabled, then let the GS fixed-
	   colour chain avoid clearing and transporting a dead 256-byte line. */
	if (!bPseudoHires && !bNativeHires && !(pRegs->cgwsel & 0x02u))
	{
		SNMaskSet(pSubAddSubMask);
		PROF_LEAVE("RenderBG");
		return;
	}
#endif

#if SNDBG_LOG
	Uint32 _tBGSub = ProfCtrGetCycle();
#endif
	SNTARGET_BEGIN(_targetBGSub);
#if CODE_PLATFORM == CODE_PS2
    // A lone BG cannot overlap another subscreen source. Backdrop addition
    // needs its indices and opacity, but never its priority or a second row.
    if (blend.bBackdropAdd && ts && !(ts & (ts - 1)) && (ts & 0x0f))
    {
        const unsigned bg = (unsigned)__builtin_ctz((unsigned)ts);
        if (BGInfo[bg].uBitDepth)
        {
            const SNMaskT &opaque = composePlanes[bg][SNPPU_BGPLANE_OPAQUE];
            if (tsw & ts)
                SNMaskANDN(pSubAddSubMask, &opaque, &pBGWindow[bg]);
            else
                SNMaskCopy(pSubAddSubMask, &opaque);
            blend.pBackdropSub = composePixels[bg] + (BGInfo[bg].uScrollX & 7);
            blend.pBackdropOpacity = pSubAddSubMask->uMask8;
#if SNDBG_LOG
            g_TmgCycBGSub += ProfCtrGetCycle() - _tBGSub;
#endif
            SNTARGET_END(BGDraw, _targetBGSub);
            PROF_LEAVE("RenderBG");
            return;
        }
    }
#endif
	if (pRegs->cgwsel & 0x02)
	{
		// coloradd/sub subscreen
		SNMaskClear(pSubAddSubMask);		// the bg of the subscreen is not 1/2'd
	} else
	{
		// coloradd/sub fixed color only
		SNMaskSet(pSubAddSubMask);           //all pixels are 1/2!
	}

	// do fancy BG3 priority stuff?
	bBG3Pri = (pRegs->bgmode&8) && (ts & SNESPPU_MASK_BG3) && ((pRegs->bgmode&7)==1);;

	// clear Sub screen
	SNMaskClear(&pSub[SNPPU_BGPLANE_PLANE7]);
	SNMaskClear(&pSub[SNPPU_BGPLANE_LAYER0]);
	SNMaskClear(&pSub[SNPPU_BGPLANE_LAYER1]);
	bRendered = FALSE;

	// render bg layers to sub screen
	if (ts & SNESPPU_MASK_BG4)
		_RenderBG8(pSub8, pSub, composePlanes[3], composePixels[3], (tsw&SNESPPU_MASK_BG4) ? &pBGWindow[3] : NULL, BGInfo[3].uBitDepth, pSubAddSubMask, 1, NULL, NULL, BGInfo[3].Priority, bRendered, BGInfo[3].uScrollX, pRenderInfo->BGMaskClass[3]);
	if (ts & SNESPPU_MASK_BG3)
		_RenderBG8(pSub8, pSub, composePlanes[2], composePixels[2], (tsw&SNESPPU_MASK_BG3) ? &pBGWindow[2] : NULL, BGInfo[2].uBitDepth, pSubAddSubMask, 1, &BG3Pri, NULL, BGInfo[2].Priority, bRendered, BGInfo[2].uScrollX, pRenderInfo->BGMaskClass[2]);
	if (ts & SNESPPU_MASK_BG2)
		_RenderBG8(pSub8, pSub,
			(uBGMode == 5 || uBGMode == 6) ? composePlanes[3] : composePlanes[1],
            (uBGMode == 5 || uBGMode == 6) ? composePixels[3] : composePixels[1],
			(tsw&SNESPPU_MASK_BG2) ? &pBGWindow[1] : NULL, BGInfo[1].uBitDepth,
			pSubAddSubMask, 1, NULL, bBG3Pri ? &BG3Pri : NULL,
			BGInfo[1].Priority, bRendered, BGInfo[1].uScrollX, pRenderInfo->BGMaskClass[(uBGMode == 5 || uBGMode == 6) ? 3 : 1]);
	if (ts & SNESPPU_MASK_BG1)
		_RenderBG8(pSub8, pSub,
			(uBGMode == 5 || uBGMode == 6) ? composePlanes[2] : composePlanes[0],
            (uBGMode == 5 || uBGMode == 6) ? composePixels[2] : composePixels[0],
			(tsw&SNESPPU_MASK_BG1) ? &pBGWindow[0] : NULL, BGInfo[0].uBitDepth,
			pSubAddSubMask, 1, NULL, bBG3Pri ? &BG3Pri : NULL,
			BGInfo[0].Priority, bRendered, BGInfo[0].uScrollX, pRenderInfo->BGMaskClass[(uBGMode == 5 || uBGMode == 6) ? 2 : 0]);
	if (!bRendered)
		_ClearLinePlanar((SNMaskT *)pSub8, 8);
	SNTARGET_END(BGDraw, _targetBGSub);
#if SNDBG_LOG
	g_TmgCycBGSub += ProfCtrGetCycle() - _tBGSub;
#endif
	if (ts & SNESPPU_MASK_OBJ)
	{
#if SNDBG_LOG
		Uint32 _tObjC = ProfCtrGetCycle();
#endif
		_SnesPPURenderOBJ8(pSub8, pSub, ObjLine, nObjLine,  (tsw&SNESPPU_MASK_OBJ) ? &pBGWindow[4] : NULL, bBG3Pri ? &BG3Pri : NULL,
			pSubAddSubMask, 4|1);
#if SNDBG_LOG
		{
			Uint32 _dObjDraw = ProfCtrGetCycle() - _tObjC;
			g_TmgCycObj += _dObjDraw;
			g_TmgCycObjDraw += _dObjDraw;
		}
#endif
	}

	PROF_LEAVE("RenderBG");
}

void RenderLine8Mode7(Int32 iLine,  SnesRender8pInfoT *pRenderInfo)
{

}

static void _FetchMode7Priority(Uint8 *pPriority, Uint8 *pLine, Int32 nPixels)
{
	Uint64 uMask64;
	Uint64 *pLine64 = (Uint64 *)pLine;

	uMask64 = 0x8080808080808080;

	while (nPixels > 0)
	{
		Uint64 uData64;
		Uint64 uPriority = 0;
		Uint64 uPri64;

		// fetch 8 pixels
		uData64 = pLine64[0];

		// get priority bits
		uPri64 = uData64 & uMask64;

		uPriority = SnesPPUMode7ByteHighBits(uPri64);

		// remove priority bits
		uData64 &= ~uMask64;

		// store priority
		pPriority[0] = (Uint8)uPriority;
		pPriority++;

		// store line data
		pLine64[0] = uData64;
		pLine64++;

		nPixels-=8;
	}
}

#if CODE_PLATFORM == CODE_PS2
static void _FetchMode7Opaque(Uint8 *pMask, Uint8 *pLine, Int32 nPixels)
{
    const Uint64 *src = (const Uint64 *)pLine;
    while (nPixels > 0) {
        Uint64 equal = *src++;
        __asm__ ("pceqb %0,%0,$0" : "+r" (equal));
        *pMask++ = SnesPPUMode7ByteHighBits(~equal);
        nPixels -= 8;
    }
}
#else

static void _FetchMode7Opaque(Uint8 *pMask, Uint8 *pLine, Int32 nPixels)
{
	Uint64 *pLine64 = (Uint64 *)pLine;

	while (nPixels > 0)
	{
		Uint64 uData64;
		Uint64 uOpaque = 0;

		// fetch 8 pixels
		uData64 = pLine64[0];
		pLine64++;

        uOpaque = SnesPPUMode7OpaqueBits(uData64);
		// store priority
		pMask[0] = (Uint8)uOpaque;
		pMask++;
		nPixels-=8;
	}
}
#endif
static void _FinishMode7Layers(Uint8 *pLine, SNMaskT *pPriority,
    SNMaskT *pOpaque, SNMaskT *pBG2, Uint8 mosaicReg)
{
    /* Only BG2 consumes bit 7 as priority. BG1 retains all 8 bits.
       Horizontal mosaic is independent; vertical timing remains separate. */
    const Uint32 mosaic = (mosaicReg >> 4) + 1;
    if (pBG2)
    {
        Uint8 *pixels2 = (Uint8 *)pBG2;
        memcpy(pixels2, pLine, 256);
        if (mosaic > 1 && (mosaicReg & 2)) _MosaicBG8(pixels2, 256, mosaic);
        _FetchMode7Priority(pBG2[SNPPU_BGPLANE_PRI].uMask8, pixels2, 256);
        _FetchMode7Opaque(pBG2[SNPPU_BGPLANE_OPAQUE].uMask8, pixels2, 256);
    }
    if (mosaic > 1 && (mosaicReg & 1)) _MosaicBG8(pLine, 256, mosaic);
    if (pPriority) SNMaskSet(pPriority);
    _FetchMode7Opaque(pOpaque->uMask8, pLine, 256);
}

static void _FetchMode7(Uint8 *pLine, SnesPPU *pPPU, Int32 iLine, SNMaskT *pPriority, SNMaskT *pOpaque, SNMaskT *pBG2)
{
	const SnesPPURegsT *pRegs = pPPU->GetRegs();
	SnesPPUMode7LineT Line;
	Uint8 *pVram;

	pVram = (Uint8 *)pPPU->GetVramPtr(0);
	Line = SnesPPUMode7MakeLine(
		pRegs->m7hofs.w, pRegs->m7vofs.w,
		pRegs->m7x.w, pRegs->m7y.w,
		(Int16)pRegs->m7a.w, (Int16)pRegs->m7b.w,
		(Int16)pRegs->m7c.w, (Int16)pRegs->m7d.w,
		pRegs->m7sel, pPPU->GetMode7MosaicLine(iLine));

#if CODE_PLATFORM == CODE_PS2 && defined(SNES_VU0_SHADOW) && SNES_VU0_SHADOW
	/* Original renderer remains authoritative. Compare raw bytes before EXTBG
	   priority extraction or sprite composition; no candidate reaches GS. */
	static bool disabled = false;
	static Uint32 calls = 0, checked = 0, bypass = 0, mismatches = 0;
	static Uint64 refCycles = 0, vuCycles = 0;
	static SnesVU0CoordGroup coords[64];
	Uint8 candidate[256] _ALIGN(16);
	const bool eligible = !disabled && SnesVU0Mode7Eligible(Line);
	Uint32 startRef = ProfCtrGetCycle();
	switch (pRegs->m7sel>>6)
	{
	case 0: // screen repetition if outside of screen area
	case 1: // mode 1 also wraps like mode 0
		SnesPPUMode7FetchRepeat(pLine, 256, pVram,
			Line.x, Line.y, Line.dx, Line.dy);
		break;
	case 3: // character 0x00 repetition if outside of screen area
		SnesPPUMode7FetchClamp(pLine, 256, pVram,
			Line.x, Line.y, Line.dx, Line.dy);
		break;
	case 2: // outside of the screen area is the back drop screen in single color
	default:
		SnesPPUMode7FetchBlack(pLine, 256, pVram,
			Line.x, Line.y, Line.dx, Line.dy);
		break;
	}

	if (eligible) {
		refCycles += ProfCtrGetCycle() - startRef;
		const Uint32 startVU = ProfCtrGetCycle();
		SnesVU0Mode7TargetCoords(coords, Line);
		SnesVU0Mode7FetchCoords(candidate, pVram, coords, pRegs->m7sel >> 6);
		vuCycles += ProfCtrGetCycle() - startVU;
		++checked;
		if (!SnesVU0Mode7Compare(pLine, candidate, disabled)) {
			++mismatches;
			unsigned pixel = 0;
			while (pixel < 256 && pLine[pixel] == candidate[pixel]) ++pixel;
			DLog("[snes-vu0] mismatch line=%d pixel=%u mode=%u disabled=1\n", iLine, pixel, (unsigned)(pRegs->m7sel >> 6));
		}
	} else ++bypass;
	++calls;
	if (calls == 1 || calls % 2240 == 0) {
		DLog("[snes-vu0] shadow=1 calls=%u checked=%u bypass=%u mismatch=%u disabled=%u ref-cyc=%llu vu-cyc=%llu\n",
			calls, checked, bypass, mismatches, (unsigned)disabled,
			(unsigned long long)refCycles, (unsigned long long)vuCycles);
	}
#else
    _SnesPPU_Mode7Cache.Fetch(pLine, pVram, iLine, Line, pRegs->m7sel >> 6);
#endif

    _FinishMode7Layers(pLine, pPriority, pOpaque, pBG2, (Uint8)pRegs->mosaic);
}
