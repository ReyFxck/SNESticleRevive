/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppuchrcache interface for SNES picture processing.
 */

#ifndef _SNPPUCHRCACHE_H
#define _SNPPUCHRCACHE_H

#include <string.h>
#include "types.h"

#ifndef SNPPU_OBJ_CACHE
#define SNPPU_OBJ_CACHE 1
#endif

#ifndef SNPPU_BG_CHR_CACHE
#define SNPPU_BG_CHR_CACHE 1
#endif

/*
 * Cache fisico de CHR 2bpp/4bpp/8bpp compartilhado por BG e OBJ.
 *
 * O cache e indexado pela posicao fisica na VRAM, nao pelo numero logico do
 * tilemap. Isso permite reutilizar a mesma linha entre BGs, paletas e fases
 * hires sem confundir BGNBA. Escritas em $2118/$2119 invalidam diretamente
 * os tiles fisicos afetados.
 */

#define SNPPU_CHR2_TILE_WORDS 8u
#define SNPPU_CHR2_TILE_COUNT 4096u
#define SNPPU_CHR4_TILE_WORDS 16u
#define SNPPU_CHR4_TILE_COUNT 2048u
#define SNPPU_CHR8_TILE_WORDS 32u
#define SNPPU_CHR8_TILE_COUNT 1024u
#define SNPPU_CHR8_CACHE_BYTES 74752u
#define SNPPU_VRAM_WORD_MASK  0x7FFFu
#define SNPPU_CHR2_CACHE_BYTES 299008u
#define SNPPU_CHR4_CACHE_BYTES 149504u

struct SnesPPUChrCacheT
{
	/* Physical VRAM row cache shared by BG and OBJ.  Entries contain only
	   decoded color indices; palette/priority stay outside so the same row
	   survives CGRAM and tilemap changes. */
#if SNPPU_BG_CHR_CACHE
	Uint64 uData2[SNPPU_CHR2_TILE_COUNT][8];
	Uint8  uOpaque2[SNPPU_CHR2_TILE_COUNT][8];
	Uint8  uValid2[SNPPU_CHR2_TILE_COUNT];
	Uint64 uData8[SNPPU_CHR8_TILE_COUNT][8];
	Uint8 uOpaque8[SNPPU_CHR8_TILE_COUNT][8];
	Uint8 uValid8[SNPPU_CHR8_TILE_COUNT];
#endif

#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
	Uint64 uData4[SNPPU_CHR4_TILE_COUNT][8];
	Uint8  uOpaque4[SNPPU_CHR4_TILE_COUNT][8];
	Uint8  uValid4[SNPPU_CHR4_TILE_COUNT];
#endif
};

_INLINE Uint64 SnesPPUChrCacheReverseBytes(Uint64 uData)
{
	uData = ((uData & 0x00FF00FF00FF00FFULL) << 8) |
	        ((uData & 0xFF00FF00FF00FF00ULL) >> 8);
	uData = ((uData & 0x0000FFFF0000FFFFULL) << 16) |
	        ((uData & 0xFFFF0000FFFF0000ULL) >> 16);
	return (uData << 32) | (uData >> 32);
}

_INLINE Uint8 SnesPPUChrCacheReverseMask(Uint8 uMask)
{
	uMask = (Uint8)(((uMask & 0x55u) << 1) | ((uMask & 0xAAu) >> 1));
	uMask = (Uint8)(((uMask & 0x33u) << 2) | ((uMask & 0xCCu) >> 2));
	return (Uint8)((uMask << 4) | (uMask >> 4));
}

_INLINE void SnesPPUChrCacheFlipRow(Uint64 *pData, Uint32 *pOpaque)
{
	*pData = SnesPPUChrCacheReverseBytes(*pData);
	*pOpaque = SnesPPUChrCacheReverseMask((Uint8)*pOpaque);
}

#if SNPPU_BG_CHR_CACHE
_INLINE Bool SnesPPUChrCacheLookup2(const SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Bool bHFlip, Uint64 *pData, Uint32 *pOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 3;
	Uint32 uRow = uAddress & 7u;

	if (!(pCache->uValid2[uTile] & (1u << uRow)))
		return FALSE;

	Uint32 uOpaque = pCache->uOpaque2[uTile][uRow];
	*pOpaque = uOpaque;
	/* A transparent decoded row is necessarily all color-zero pixels. Avoid
	   the 64-bit data load and byte reversal for this common case. */
	if (!uOpaque)
	{
		*pData = 0;
		return TRUE;
	}
	*pData = pCache->uData2[uTile][uRow];
	if (bHFlip)
		SnesPPUChrCacheFlipRow(pData, pOpaque);
	return TRUE;
}

_INLINE void SnesPPUChrCacheStore2(SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Uint64 uData, Uint32 uOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 3;
	Uint32 uRow = uAddress & 7u;

	pCache->uData2[uTile][uRow] = uData;
	pCache->uOpaque2[uTile][uRow] = (Uint8)uOpaque;
	pCache->uValid2[uTile] |= (Uint8)(1u << uRow);
}
_INLINE Bool SnesPPUChrCacheLookup8(const SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Bool bHFlip, Uint64 *pData, Uint32 *pOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 5;
	Uint32 uRow = uAddress & 7u;

	if (!(pCache->uValid8[uTile] & (1u << uRow)))
		return FALSE;

	Uint32 uOpaque = pCache->uOpaque8[uTile][uRow];
	*pOpaque = uOpaque;
	/* A transparent decoded row is necessarily all color-zero pixels. Avoid
	   the 64-bit data load and byte reversal for this common case. */
	if (!uOpaque)
	{
		*pData = 0;
		return TRUE;
	}
	*pData = pCache->uData8[uTile][uRow];
	if (bHFlip)
		SnesPPUChrCacheFlipRow(pData, pOpaque);
	return TRUE;
}

_INLINE void SnesPPUChrCacheStore8(SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Uint64 uData, Uint32 uOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 5;
	Uint32 uRow = uAddress & 7u;

	pCache->uData8[uTile][uRow] = uData;
	pCache->uOpaque8[uTile][uRow] = (Uint8)uOpaque;
	pCache->uValid8[uTile] |= (Uint8)(1u << uRow);
}
#endif

#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
_INLINE Bool SnesPPUChrCacheLookup4(const SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Bool bHFlip, Uint64 *pData, Uint32 *pOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 4;
	Uint32 uRow = uAddress & 7u;

	if (!(pCache->uValid4[uTile] & (1u << uRow)))
		return FALSE;

	Uint32 uOpaque = pCache->uOpaque4[uTile][uRow];
	*pOpaque = uOpaque;
	if (!uOpaque)
	{
		*pData = 0;
		return TRUE;
	}
	*pData = pCache->uData4[uTile][uRow];
	if (bHFlip)
		SnesPPUChrCacheFlipRow(pData, pOpaque);
	return TRUE;
}

_INLINE void SnesPPUChrCacheStore4(SnesPPUChrCacheT *pCache,
	Uint32 uRowAddress, Uint64 uData, Uint32 uOpaque)
{
	Uint32 uAddress = uRowAddress & SNPPU_VRAM_WORD_MASK;
	Uint32 uTile = uAddress >> 4;
	Uint32 uRow = uAddress & 7u;

	pCache->uData4[uTile][uRow] = uData;
	pCache->uOpaque4[uTile][uRow] = (Uint8)uOpaque;
	pCache->uValid4[uTile] |= (Uint8)(1u << uRow);
}
#endif

_INLINE void SnesPPUChrCacheInvalidateAll(SnesPPUChrCacheT *pCache)
{
#if SNPPU_BG_CHR_CACHE
	memset(pCache->uValid2, 0, sizeof(pCache->uValid2));
	memset(pCache->uValid8, 0, sizeof(pCache->uValid8));
#endif
#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
	memset(pCache->uValid4, 0, sizeof(pCache->uValid4));
#endif
}

_INLINE Uint32 SnesPPUChrCacheInvalidateRangeDetailed(
	SnesPPUChrCacheT *pCache, Uint32 uWordAddress, Uint32 nWords,
	Uint32 *pInvalidated2, Uint32 *pInvalidated4, Uint32 *pInvalidated8 = 0)
{
	Uint32 nValid2 = 0;
	Uint32 nValid4 = 0;
	Uint32 nValid8 = 0;
	Uint32 uStart;
	Uint32 nRemain;

	if (pInvalidated2) *pInvalidated2 = 0;
	if (pInvalidated4) *pInvalidated4 = 0;
	if (pInvalidated8) *pInvalidated8 = 0;
	if (!nWords)
		return 0;

	if (nWords >= 0x8000u)
	{
		SnesPPUChrCacheInvalidateAll(pCache);
#if SNPPU_BG_CHR_CACHE
		nValid2 = SNPPU_CHR2_TILE_COUNT;
		nValid8 = SNPPU_CHR8_TILE_COUNT;
#endif
#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
		nValid4 = SNPPU_CHR4_TILE_COUNT;
#endif
		if (pInvalidated2) *pInvalidated2 = nValid2;
		if (pInvalidated4) *pInvalidated4 = nValid4;
		if (pInvalidated8) *pInvalidated8 = nValid8;
		return nValid2 + nValid4 + nValid8;
	}

    // Each decoded row depends on one word in a 2bpp tile, or two
    // words eight apart in 4bpp (four in 8bpp). Preserve other rows on partial
    // writes: the validity byte already has one bit per row.
    if (nWords == 1)
    {
        const Uint32 address = uWordAddress & SNPPU_VRAM_WORD_MASK;
        const Uint8 bit = (Uint8)(1u << (address & 7u));
#if SNPPU_BG_CHR_CACHE
        Uint8 &valid2 = pCache->uValid2[address >> 3];
        nValid2 = (valid2 & bit) != 0;
        valid2 &= (Uint8)~bit;
        Uint8 &valid8 = pCache->uValid8[address >> 5];
        nValid8 = (valid8 & bit) != 0;
        valid8 &= (Uint8)~bit;
#endif
#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
        Uint8 &valid4 = pCache->uValid4[address >> 4];
        nValid4 = (valid4 & bit) != 0;
        valid4 &= (Uint8)~bit;
#endif
    }
    else
    {
#if SNPPU_BG_CHR_CACHE
        uStart = uWordAddress;
        nRemain = nWords;
        while (nRemain)
        {
            const Uint32 address = uStart & SNPPU_VRAM_WORD_MASK;
            Uint32 step = 8u - (address & 7u);
            if (step > nRemain) step = nRemain;
            const Uint8 mask = (Uint8)(((1u << step) - 1u) << (address & 7u));
            Uint8 &valid = pCache->uValid2[address >> 3];
            if (valid & mask) { valid &= (Uint8)~mask; ++nValid2; }
            uStart = address + step;
            nRemain -= step;
        }
        // All four bitplane pairs of an 8bpp tile share the same eight rows.
        uStart = uWordAddress;
        nRemain = nWords;
        while (nRemain)
        {
            const Uint32 address = uStart & SNPPU_VRAM_WORD_MASK;
            Uint32 step = 32u - (address & 31u);
            if (step > nRemain) step = nRemain;
            const Uint32 bits = step >= 8u ? 0xffu :
                ((1u << step) - 1u) << (address & 7u);
            const Uint8 mask = (Uint8)(bits | (bits >> 8));
            Uint8 &valid = pCache->uValid8[address >> 5];
            if (valid & mask) { valid &= (Uint8)~mask; ++nValid8; }
            uStart = address + step;
            nRemain -= step;
        }
#endif
#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
        uStart = uWordAddress;
        nRemain = nWords;
        while (nRemain)
        {
            const Uint32 address = uStart & SNPPU_VRAM_WORD_MASK;
            Uint32 step = 16u - (address & 15u);
            if (step > nRemain) step = nRemain;
            // Plane 0/1 and plane 2/3 reside 8 words apart, so fold
            // the touched word bits into the same eight row bits.
            Uint32 bits = ((1u << step) - 1u) << (address & 7u);
            const Uint8 mask = step >= 8 ? 0xffu : (Uint8)(bits | (bits >> 8));
            Uint8 &valid = pCache->uValid4[address >> 4];
            if (valid & mask) { valid &= (Uint8)~mask; ++nValid4; }
            uStart = address + step;
            nRemain -= step;
        }
#endif
    }

	if (pInvalidated2) *pInvalidated2 = nValid2;
	if (pInvalidated4) *pInvalidated4 = nValid4;
	if (pInvalidated8) *pInvalidated8 = nValid8;
	return nValid2 + nValid4 + nValid8;
}

_INLINE Uint32 SnesPPUChrCacheInvalidateRange(SnesPPUChrCacheT *pCache,
	Uint32 uWordAddress, Uint32 nWords)
{
	return SnesPPUChrCacheInvalidateRangeDetailed(pCache, uWordAddress,
		nWords, 0, 0);
}

/* Implementado em snppurender8.cpp; chamado pelo caminho de escrita da PPU. */
void SnesPPUInvalidateChrCache(Uint32 uWordAddress, Uint32 nWords);

#endif // _SNPPUCHRCACHE_H
