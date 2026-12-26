/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Ai, ChatGPT
 *
 * Description:
 *   Exact tile-fetch key used by the decoded BG scanline cache.
 */

#ifndef _SNPPUBGLINECACHE_H
#define _SNPPUBGLINECACHE_H

#include "types.h"
#include <string.h>
#include <stdint.h>
#include "snppurender.h"

#ifndef SNPPU_BG_LINE_CACHE_LINES
#define SNPPU_BG_LINE_CACHE_LINES 512u
#endif
#if SNPPU_BG_LINE_CACHE_LINES != 256 && SNPPU_BG_LINE_CACHE_LINES != 512
#error BG line cache supports 256 or 512 world rows
#endif
#define SNPPU_BG_LINE_PIXELS      (33u * 8u)
#define SNPPU_BG_LINE_MASK_BYTES  40u
#define SNPPU_BG_LINE_SCROLL_MAX  8u

#ifndef SNPPU_BG_LINE_CACHE_WAYS
#define SNPPU_BG_LINE_CACHE_WAYS 2u
#endif
#ifndef SNPPU_BG_CACHE_EARLY_MODE1
#define SNPPU_BG_CACHE_EARLY_MODE1 1
#endif
#ifndef SNPPU_BG_CACHE_EARLY_MODE03
#define SNPPU_BG_CACHE_EARLY_MODE03 1
#endif
#ifndef SNPPU_BG_CACHE_BORROW_PIXELS
#define SNPPU_BG_CACHE_BORROW_PIXELS 1
#endif
#ifndef SNPPU_BG_CACHE_PACKED_KEY
#define SNPPU_BG_CACHE_PACKED_KEY 1
#endif

#if SNPPU_BG_CACHE_PACKED_KEY
struct SnesPPUBGLineCacheKeyT
{
	Uint64 uGenerationState;
	Uint64 uAddrPair;
	Uint64 uMeta;
};
#else
struct SnesPPUBGLineCacheKeyT
{
	Uint32 uGeneration;
	Uint32 uVramState;
	Uint32 uScrAddr;
	Uint32 uChrAddr;
	Uint8  uBG;
	Uint8  uMode;
	Uint8  uScrSize;
	Uint8  uChrSize;
	Uint8  uBitDepth;
	Uint8  uPalBase;
	Uint8  uPriority;
	/* Mosaic is part of the rendered line, unlike ordinary fine-X.  Cache
	   mosaic rows only for the exact amount and horizontal phase that
	   produced them. Non-mosaic rows keep fine-X excluded so the existing
	   cheap mask-shift reuse remains unchanged. */
	Uint8  uMosaic;
	Uint8  uMosaicFineX;
};
#endif

#if SNPPU_BG_CACHE_PACKED_KEY
_INLINE Uint32 SnesPPUBGLineCachePackMeta(Uint32 uBG, Uint32 uMode,
	const SnesBGInfoT *pInfo, Uint32 uVramState)
{
	return ((uBG & 3u) << 0) |
	       ((uMode & 7u) << 2) |
	       (((Uint32)pInfo->uScrSize & 3u) << 5) |
	       (((Uint32)pInfo->uChrSize & 1u) << 7) |
	       (((Uint32)pInfo->uBitDepth & 15u) << 8) |
	       (((Uint32)pInfo->uPalBase) << 12) |
	       (((Uint32)pInfo->Priority & 7u) << 20) |
	       (((Uint32)pInfo->uMosaic & 15u) << 23) |
	       ((pInfo->uMosaic ? ((uVramState >> 16) & 7u) : 0u) << 27);
}

_INLINE Uint32 SnesPPUBGLineCacheKeyState(const SnesPPUBGLineCacheKeyT *pKey)
{
	return (Uint32)(pKey->uGenerationState >> 32);
}
#else
_INLINE Uint32 SnesPPUBGLineCacheKeyState(const SnesPPUBGLineCacheKeyT *pKey)
{
	return pKey->uVramState;
}
#endif

/* Normal-resolution non-mosaic rows (Modes 0, 1 and 3). The abstract map address
   uses the same quadrant/half/fine bits as FetchBG's tile descriptor key. */
_INLINE Uint32 SnesPPUBGNormalFetchState(const SnesBGInfoT *info, Int32 line)
{
    const Uint32 x = info->uScrollX, y = info->uScrollY + line;
    const Uint32 shift = 3u + info->uChrSize;
    const Uint32 tx = (x >> shift) & 63u, ty = (y >> shift) & 63u;
    return (tx & 31u) | ((ty & 31u) << 5) |
           ((tx >> 5) << 10) | ((ty >> 5) << 11) |
           (info->uChrSize ? (((x & 8u) << 9) | ((y & 8u) << 10)) : 0u) |
           ((x & 7u) << 16) | ((y & 7u) << 24);
}

/* Fine X changes which 256-pixel window is selected from the decoded
   33-tile row, but not the row itself. Keep every other FetchBG state bit:
   tilemap X/Y, 16x16 half selection and fine Y. */
_INLINE Uint32 SnesPPUBGLineCacheState(Uint32 uVramState)
{
	return uVramState & ~(7u << 16);
}

/* One direct-mapped slot per wrapped world scanline. Horizontal tile changes
   replace that world's row, while pixel-by-pixel scrolling within the tile
   reuses it. A collision is harmless because the complete key is compared. */
_INLINE Uint32 SnesPPUBGLineCacheIndex(Uint32 uVramState, Uint32 uChrSize)
{
	Uint32 uTileY = ((uVramState >> 5) & 0x1Fu) |
		(((uVramState >> 11) & 1u) << 5);
	Uint32 uFineY = (uVramState >> 24) & 7u;

	if (uChrSize)
	{
		Uint32 uHalfY = (uVramState >> 13) & 1u;
		return ((uTileY << 4) | (uHalfY << 3) | uFineY) &
			(SNPPU_BG_LINE_CACHE_LINES - 1u);
	}
	return ((uTileY << 3) | uFineY) &
		(SNPPU_BG_LINE_CACHE_LINES - 1u);
}

_INLINE void SnesPPUBGLineCacheSetKey(SnesPPUBGLineCacheKeyT *pKey,
	Uint32 uGeneration, Uint32 uVramState, Uint32 uBG,
	Uint32 uMode, const SnesBGInfoT *pInfo)
{
#if SNPPU_BG_CACHE_PACKED_KEY
	const Uint32 uState = SnesPPUBGLineCacheState(uVramState);
	pKey->uGenerationState = (Uint64)uGeneration | ((Uint64)uState << 32);
	pKey->uAddrPair = (Uint64)pInfo->uScrAddr | ((Uint64)pInfo->uChrAddr << 32);
	pKey->uMeta = (Uint64)SnesPPUBGLineCachePackMeta(uBG, uMode, pInfo, uVramState);
#else
	pKey->uGeneration = uGeneration;
	pKey->uVramState = SnesPPUBGLineCacheState(uVramState);
	pKey->uScrAddr = pInfo->uScrAddr;
	pKey->uChrAddr = pInfo->uChrAddr;
	pKey->uBG = (Uint8)uBG;
	pKey->uMode = (Uint8)uMode;
	pKey->uScrSize = pInfo->uScrSize;
	pKey->uChrSize = pInfo->uChrSize;
	pKey->uBitDepth = pInfo->uBitDepth;
	pKey->uPalBase = pInfo->uPalBase;
	pKey->uPriority = pInfo->Priority;
	pKey->uMosaic = pInfo->uMosaic;
	pKey->uMosaicFineX = pInfo->uMosaic ?
		(Uint8)((uVramState >> 16) & 7u) : 0u;
#endif
}

_INLINE Bool SnesPPUBGLineCacheKeyMatches(
	const SnesPPUBGLineCacheKeyT *pKey,
	Uint32 uGeneration, Uint32 uVramState, Uint32 uBG,
	Uint32 uMode, const SnesBGInfoT *pInfo)
{
#if SNPPU_BG_CACHE_PACKED_KEY
	const Uint32 uState = SnesPPUBGLineCacheState(uVramState);
	const Uint64 uGenerationState =
		(Uint64)uGeneration | ((Uint64)uState << 32);
	const Uint64 uAddrPair =
		(Uint64)pInfo->uScrAddr | ((Uint64)pInfo->uChrAddr << 32);
	const Uint64 uMeta =
		(Uint64)SnesPPUBGLineCachePackMeta(uBG, uMode, pInfo, uVramState);
	return pKey->uGenerationState == uGenerationState &&
	       pKey->uAddrPair == uAddrPair &&
	       pKey->uMeta == uMeta;
#else
	return pKey->uGeneration == uGeneration &&
	       pKey->uVramState == SnesPPUBGLineCacheState(uVramState) &&
	       pKey->uScrAddr == pInfo->uScrAddr &&
	       pKey->uChrAddr == pInfo->uChrAddr &&
	       pKey->uBG == (Uint8)uBG &&
	       pKey->uMode == (Uint8)uMode &&
	       pKey->uScrSize == pInfo->uScrSize &&
	       pKey->uChrSize == pInfo->uChrSize &&
	       pKey->uBitDepth == pInfo->uBitDepth &&
	       pKey->uPalBase == pInfo->uPalBase &&
	       pKey->uPriority == pInfo->Priority &&
	       pKey->uMosaic == pInfo->uMosaic &&
	       pKey->uMosaicFineX == (pInfo->uMosaic ?
			(Uint8)((uVramState >> 16) & 7u) : 0u);
#endif
}

/* Reuse an overlapping 33-cell window only when every other fetch input is
   exact. Normal 16x16 maps have two 8-dot cells per horizontal map entry;
   native hires has one logical cell (two physical CHR halves) per entry. */
_INLINE Int32 SnesPPUBGLineCacheScrollStep(
	const SnesPPUBGLineCacheKeyT *pKey, Uint32 uGeneration,
	Uint32 uVramState, Uint32 uBG, Uint32 uMode, const SnesBGInfoT *pInfo)
{
	/* Cached mosaic pixels are screen-phase dependent.  Exact-key hits are
	   safe (and catch the vertically repeated mosaic lines), but moving an
	   already-mosaicked 8-pixel cell window can change the phase whenever
	   the mosaic period does not divide that move. Decode the exposed row
	   normally instead of attempting overlap reuse. */
	if (pInfo->uMosaic)
		return 0;

	const Bool bHalfX = (uMode == 0u || uMode == 1u || uMode == 3u) && pInfo->uChrSize;
	const Uint32 uXMask = 0x041Fu | (bHalfX ? 0x1000u : 0u);
	Uint32 uSameXState = (uVramState & ~uXMask) | (SnesPPUBGLineCacheKeyState(pKey) & uXMask);
	if (!SnesPPUBGLineCacheKeyMatches(pKey, uGeneration,
		uSameXState, uBG, uMode, pInfo)) return 0;
	Uint32 uOldX = (SnesPPUBGLineCacheKeyState(pKey) & 31u) | ((SnesPPUBGLineCacheKeyState(pKey) >> 5) & 32u);
	Uint32 uNewX = (uVramState & 31u) | ((uVramState >> 5) & 32u);
	if (bHalfX)
	{
		uOldX = (uOldX << 1) | ((SnesPPUBGLineCacheKeyState(pKey) >> 12) & 1u);
		uNewX = (uNewX << 1) | ((uVramState >> 12) & 1u);
	}
	Uint32 uMask = bHalfX ? 127u : 63u;
	Uint32 uDelta = (uNewX - uOldX) & uMask;
	if (uDelta && uDelta <= SNPPU_BG_LINE_SCROLL_MAX)
		return (Int32)uDelta;
	Uint32 uReverseDelta = (uOldX - uNewX) & uMask;
	return uReverseDelta && uReverseDelta <= SNPPU_BG_LINE_SCROLL_MAX
		? -(Int32)uReverseDelta : 0;
}

/* Raw masks contain 33 meaningful bytes and are at least 8-byte aligned.
   Copy the first 32 and explicitly zero-pad the final 8-byte word. Never
   read the seven bytes beyond the last logical tile. */
_INLINE void SnesPPUBGLineCacheStoreMask(Uint8 *pDest, const Uint8 *pSource)
{
    memcpy(pDest, pSource, 32u);
    const Uint8 uTail[8] = {pSource[32], 0, 0, 0, 0, 0, 0, 0};
    memcpy(pDest + 32u, uTail, sizeof(uTail));
}

/* Copy exactly 33 decoded cells. Both cache rows and BGPlanes are
   16-byte aligned in the renderer. The EE path avoids the generic memcpy
   prologue/byte loop and never writes into the following mask. */
#ifndef SNPPU_BG_CACHE_FAST_COPY
#define SNPPU_BG_CACHE_FAST_COPY 1
#endif
_INLINE void SnesPPUBGLineCacheCopyPixels(Uint8 *pDest, const Uint8 *pSource)
{
#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE_FAST_COPY
	if ((((uintptr_t)pDest | (uintptr_t)pSource) & 15u) == 0)
	{
		for (Uint32 i = 0; i < 4; ++i)
		{
			__asm__ __volatile__(
				"lq $8, 0x00(%1)\n\t"
				"lq $9, 0x10(%1)\n\t"
				"lq $10, 0x20(%1)\n\t"
				"lq $11, 0x30(%1)\n\t"
				"sq $8, 0x00(%0)\n\t"
				"sq $9, 0x10(%0)\n\t"
				"sq $10, 0x20(%0)\n\t"
				"sq $11, 0x30(%0)\n\t"
				: : "r"(pDest), "r"(pSource)
				: "$8", "$9", "$10", "$11", "memory");
			pDest += 64;
			pSource += 64;
		}
		__asm__ __volatile__("ld $8, 0(%1)\n\tsd $8, 0(%0)"
			: : "r"(pDest), "r"(pSource) : "$8", "memory");
		return;
	}
#endif
	memcpy(pDest, pSource, SNPPU_BG_LINE_PIXELS);
}

/* Both pixel buffers are 8-byte aligned. Retain at least 25 cells; beyond
   eight exposed cells use the ordinary decoder instead of paying for a
   mostly discarded row. Sources and destinations are separate buffers. */
_INLINE void SnesPPUBGLineCacheCopyOverlap(
	Uint8 *pDest, Uint8 *pOpaque, Uint8 *pPriority,
	const Uint8 *pSource, const Uint8 *pSourceOpaque,
	const Uint8 *pSourcePriority, Int32 nStep)
{
	Uint32 nExposed = (Uint32)(nStep > 0 ? nStep : -nStep);
	Uint32 nOverlap = 33u - nExposed;
	Uint32 uSourceCell = nStep > 0 ? nExposed : 0u;
	Uint32 uDestCell = nStep > 0 ? 0u : nExposed;
    Uint8 *dst = pDest + uDestCell * 8u;
    const Uint8 *src = pSource + uSourceCell * 8u;
    Uint32 cells = nOverlap;
#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE_FAST_COPY
    // Identical alignment: peel one 8-byte cell, then copy two per LQ/SQ.
    // Different alignment: use a four-cell LD/SD batch. Never touch the
    // exposed cells, since they are decoded by the caller afterwards.
    if ((((uintptr_t)dst | (uintptr_t)src) & 7u) == 0)
    {
        if ((((uintptr_t)dst ^ (uintptr_t)src) & 15u) == 0)
        {
            if (((uintptr_t)dst & 15u) && cells)
            {
                __asm__ __volatile__("ld $8, 0(%1)\n\tsd $8, 0(%0)"
                    : : "r"(dst), "r"(src) : "$8", "memory");
                dst += 8; src += 8; --cells;
            }
            while (cells >= 8)
            {
                __asm__ __volatile__(
                    "lq $8, 0(%1)\n\tlq $9, 16(%1)\n\tlq $10, 32(%1)\n\tlq $11, 48(%1)\n\t"
                    "sq $8, 0(%0)\n\tsq $9, 16(%0)\n\tsq $10, 32(%0)\n\tsq $11, 48(%0)"
                    : : "r"(dst), "r"(src) : "$8", "$9", "$10", "$11", "memory");
                dst += 64; src += 64; cells -= 8;
            }
            while (cells >= 2)
            {
                __asm__ __volatile__("lq $8, 0(%1)\n\tsq $8, 0(%0)"
                    : : "r"(dst), "r"(src) : "$8", "memory");
                dst += 16; src += 16; cells -= 2;
            }
        }
        while (cells >= 4)
        {
            __asm__ __volatile__(
                "ld $8, 0(%1)\n\tld $9, 8(%1)\n\tld $10, 16(%1)\n\tld $11, 24(%1)\n\t"
                "sd $8, 0(%0)\n\tsd $9, 8(%0)\n\tsd $10, 16(%0)\n\tsd $11, 24(%0)"
                : : "r"(dst), "r"(src) : "$8", "$9", "$10", "$11", "memory");
            dst += 32; src += 32; cells -= 4;
        }
        while (cells)
        {
            __asm__ __volatile__("ld $8, 0(%1)\n\tsd $8, 0(%0)"
                : : "r"(dst), "r"(src) : "$8", "memory");
            dst += 8; src += 8; --cells;
        }
    }
#endif
    if (cells) memcpy(dst, src, cells * 8u);
	memcpy(pOpaque + uDestCell, pSourceOpaque + uSourceCell, nOverlap);
	memcpy(pPriority + uDestCell, pSourcePriority + uSourceCell, nOverlap);
}

#endif // _SNPPUBGLINECACHE_H
