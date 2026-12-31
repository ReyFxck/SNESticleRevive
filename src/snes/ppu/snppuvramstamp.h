/* Conservative VRAM dependency stamps for decoded Mode 0/1/3/5 BG lines. */
#ifndef _SNPPUVRAMSTAMP_H
#define _SNPPUVRAMSTAMP_H

#include <string.h>
#include "types.h"
#include "snppurender.h"

#ifndef SNPPU_BG_CACHE_FAST_STAMP
#define SNPPU_BG_CACHE_FAST_STAMP 1
#endif

#ifndef SNPPU_BG_CACHE_ROWMEMO
#define SNPPU_BG_CACHE_ROWMEMO 1
#endif
#ifndef SNPPU_BG_CACHE_ROWMEMO_MULTI
#define SNPPU_BG_CACHE_ROWMEMO_MULTI 1
#endif
#if SNPPU_BG_CACHE_ROWMEMO_MULTI
#define SNPPU_BG_ROWMEMO_SLOTS 128u
#else
#define SNPPU_BG_ROWMEMO_SLOTS 1u
#endif

struct SnesPPUVramStampT
{
	struct RegionT
	{
		Uint32 uEpoch, uKey, uStamp;
	};
#if SNPPU_BG_CACHE_ROWMEMO
	/* Normal BG and Mode 5 use the same tile dependency set for the eight fine-Y
	   scanlines inside one tile row.  Cache the dependency generation while
	   VRAM's epoch is unchanged so hits do not re-walk all 33 tiles. */
	struct LineMemoT
	{
		Uint32 uEpoch;
		Uint32 uState;
		Uint32 uConfig;
		Uint32 uStamp;
		Uint32 uDependencyPages; // physical map/CHR pages used by the exact walk
		Uint32 nTiles;
	};
#endif
	Uint32 uEpoch;
	Uint32 uPages[32]; // 1024 words per page; legacy coarse dependency tests
	Uint32 uBlocks[2048]; // 16 words per block; exact/debug dependency tests
	Uint32 uChunks32[1024]; // 32 words; fast conservative BG-line validation
	RegionT Regions[4];
#if SNPPU_BG_CACHE_ROWMEMO
	LineMemoT LineMemo[4][SNPPU_BG_ROWMEMO_SLOTS];
#endif

	SnesPPUVramStampT()
	{
		memset(this, 0, sizeof(*this));
		uEpoch = 1;
	}

	/* Returns TRUE on counter wrap, when callers must discard old entries. */
	Bool Invalidate(Uint32 uWordAddress, Uint32 nWords)
	{
		if (!nWords) return FALSE;
		Bool bWrapped = ++uEpoch == 0;
		if (bWrapped)
		{
			memset(uPages, 0, sizeof(uPages));
			memset(uBlocks, 0, sizeof(uBlocks));
			memset(uChunks32, 0, sizeof(uChunks32));
			memset(Regions, 0, sizeof(Regions));
#if SNPPU_BG_CACHE_ROWMEMO
			memset(LineMemo, 0, sizeof(LineMemo));
#endif
			uEpoch = 1;
		}
		if (nWords >= 0x8000u)
		{
			for (Uint32 i = 0; i < 32; ++i) uPages[i] = uEpoch;
			for (Uint32 i = 0; i < 2048; ++i) uBlocks[i] = uEpoch;
			for (Uint32 i = 0; i < 1024; ++i) uChunks32[i] = uEpoch;
			return bWrapped;
		}
        // Common single-word and short writes touch just one 16-word block.
        const Uint32 start = uWordAddress & 0x7FFFu;
        if (nWords <= 16u - (start & 15u))
        {
            uPages[start >> 10] = uEpoch;
            uBlocks[start >> 4] = uEpoch;
            uChunks32[start >> 5] = uEpoch;
            return bWrapped;
        }
        // A bulk DMA touches consecutive stamps, with at most one VRAM wrap.
        // Mark each dependency granularity once instead of rewriting the
        // same page and 32-word stamp for every 16-word block.
        Uint32 first = start;
        while (nWords)
        {
            const Uint32 count = nWords < 0x8000u - first ?
                nWords : 0x8000u - first;
            const Uint32 last = first + count - 1u;
            for (Uint32 i = first >> 4; i <= (last >> 4); ++i) uBlocks[i] = uEpoch;
            for (Uint32 i = first >> 5; i <= (last >> 5); ++i) uChunks32[i] = uEpoch;
            for (Uint32 i = first >> 10; i <= (last >> 10); ++i) uPages[i] = uEpoch;
            nWords -= count;
            first = 0;
        }
		return bWrapped;
	}

	Uint32 GetBGGeneration(Uint32 iBG, Uint32 uMode,
		const SnesBGInfoT *pInfo)
	{
		Uint32 uScreenPage = (pInfo->uScrAddr >> 10) & 31u;
		Uint32 nScreenPages = pInfo->uScrSize == 3u ? 4u :
			(pInfo->uScrSize ? 2u : 1u);
		Uint32 uChrPage = (pInfo->uChrAddr >> 10) & 31u;
		Uint32 nChrPages = pInfo->uBitDepth == 2u ? 8u :
			(pInfo->uBitDepth == 4u ? 16u : 32u);
		/* Normal 16x16 fetch can add 17 to the 10-bit tile number.
		   Native-hires fetch masks each physical half back to 10 bits. */
		if ((uMode == 0u || uMode == 1u || uMode == 3u) &&
		    pInfo->uChrSize && nChrPages < 32u) ++nChrPages;
		Uint32 uKey = uScreenPage | (nScreenPages << 5) |
			(uChrPage << 8) | (nChrPages << 13);
		RegionT *pRegion = &Regions[iBG];
		if (pRegion->uEpoch != uEpoch || pRegion->uKey != uKey)
		{
			Uint32 uStamp = 0;
			for (Uint32 i = 0; i < nScreenPages; ++i)
			{
				Uint32 uPageStamp = uPages[(uScreenPage + i) & 31u];
				if (uPageStamp > uStamp) uStamp = uPageStamp;
			}
			for (Uint32 i = 0; i < nChrPages; ++i)
			{
				Uint32 uPageStamp = uPages[(uChrPage + i) & 31u];
				if (uPageStamp > uStamp) uStamp = uPageStamp;
			}
			pRegion->uEpoch = uEpoch;
			pRegion->uKey = uKey;
			pRegion->uStamp = uStamp;
		}
		return pRegion->uStamp;
	}
	/* Only real, register-aligned normal-resolution layouts are eligible. For other
	   layouts retain the exact per-epoch dependency walk. A 16x16 tile
	   can add 17 to its index; GetBGGeneration includes the extra page. */
	static inline Bool CanReuseRegion(Uint32 uMode, const SnesBGInfoT *pInfo,
		Uint32 nTiles)
	{
		return (uMode == 0u || uMode == 1u || uMode == 3u) && nTiles == 33u &&
			(pInfo->uBitDepth == 2u || pInfo->uBitDepth == 4u ||
			 (uMode == 3u && pInfo->uBitDepth == 8u)) &&
			!(pInfo->uScrAddr & 1023u) && !(pInfo->uChrAddr & 4095u) &&
			pInfo->uScrSize <= 3u && pInfo->uChrSize <= 1u;
	}

	/* Fast conservative dependency generation for the ordinary Mode 0/1/3/5 BG
	   line cache.  The previous implementation re-walked every tilemap word
	   plus every physical CHR tile before *every* cache lookup.  On EE that
	   made a 95%+ line-cache hit cost about as much as decoding the row.

	   Tilemap: a cached 33-cell carrier spans at most two physical 32-word
	   tilemap rows, so validate those row-sized chunks directly.

	   CHR: validate 32-word chunks (two 4bpp tiles / four 2bpp tiles).  This
	   is deliberately conservative: a neighbour in the same chunk can cause
	   an extra miss, but can never leave stale pixels.  Consecutive physical
	   tiles in the same chunk are collapsed to one stamp load.

	   The generation remains the maximum write epoch among dependencies.
	   Because every VRAM invalidation advances the global epoch, a later write
	   to any dependency always produces a generation newer than the cached one. */
	/* Hot-path wrapper for decoded BG-line dependency validation.
	   uConfigKey is an exact/conservative packing of the PPU registers that
	   define this BG's map/CHR layout (mode, BGxSC and BG12/34NBA). Fine X/Y
	   are removed because they select pixels inside the same dependency set. */
    /* Probe the same exact row memo without touching tile descriptors.
       A miss means the caller must fetch descriptors and walk dependencies. */
#if SNPPU_BG_CACHE_ROWMEMO
    static inline Uint32 MemoState(Uint32 state)
    {
        return state & ~((7u << 16) | (7u << 24));
    }
    static inline Uint32 MemoIndex(Uint32 state, Uint32 config)
    {
#if SNPPU_BG_CACHE_ROWMEMO_MULTI
        return (state ^ (state >> 5) ^ (state >> 10) ^
                (state >> 16) ^ config) & (SNPPU_BG_ROWMEMO_SLOTS - 1u);
#else
        (void)state; (void)config;
        return 0;
#endif
    }
    /* A page write after the memo epoch invalidates its proof. Writes in
       other pages (even inside the BG's nominal CHR range) cannot change
       either the tile descriptors or the physical CHR rows used here.
       Keep this uncommon, per-epoch page walk out of the scanline path. */
    __attribute__((noinline)) Bool MemoPagesUnchanged(Uint32 pages, Uint32 epoch) const
    {
        if (!pages) return FALSE;
        do
        {
            const Uint32 page = 31u - (Uint32)__builtin_clz(pages);
            if (uPages[page] > epoch) return FALSE;
            pages ^= 1u << page;
        } while (pages);
        return TRUE;
    }
    inline __attribute__((always_inline)) Bool TryMemo(Uint32 iBG,
        Uint32 memoState, Uint32 config, Uint32 mode, const SnesBGInfoT *info,
        Uint32 nTiles, Uint32 memoIndex, Uint32 &stamp)
    {
        LineMemoT &memo = LineMemo[iBG & 3u][memoIndex];
        if (!memo.uEpoch || memo.uState != memoState ||
            memo.uConfig != config || memo.nTiles != nTiles)
            return FALSE;
        if (memo.uEpoch != uEpoch)
        {
            if (!MemoPagesUnchanged(memo.uDependencyPages, memo.uEpoch))
                return FALSE;
            memo.uEpoch = uEpoch;
        }
        stamp = memo.uStamp;
        return TRUE;
    }
#endif
    inline __attribute__((always_inline)) Bool TryBGLineGeneration(Uint32 iBG,
        Uint32 state, Uint32 config, Uint32 mode, const SnesBGInfoT *info,
        Uint32 nTiles, Uint32 &stamp)
    {
#if SNPPU_BG_CACHE_ROWMEMO
        const Uint32 memoState = MemoState(state);
        const Uint32 index = MemoIndex(memoState, config);
        if (!LineMemo[iBG & 3u][index].uDependencyPages) return FALSE;
        return TryMemo(iBG, memoState, config, mode, info, nTiles, index, stamp);
#else
        (void)iBG; (void)state; (void)config; (void)mode;
        (void)info; (void)nTiles; (void)stamp;
        return FALSE;
#endif
    }

    inline __attribute__((always_inline)) Uint32 GetBGLineGeneration(Uint32 iBG, Uint32 uVramState,
        Uint32 uConfigKey, Uint32 uMode, const SnesBGInfoT *pInfo,
        const SnesRenderTileT *pTiles, Uint32 nTiles)
    {
#if SNPPU_BG_CACHE_ROWMEMO
        const Uint32 uMemoState = MemoState(uVramState);
        const Uint32 uMemoIndex = MemoIndex(uMemoState, uConfigKey);
        Uint32 stamp;
        if (TryMemo(iBG, uMemoState, uConfigKey, uMode, pInfo, nTiles, uMemoIndex, stamp))
            return stamp;
        return GetBGLineGenerationSlow(iBG, uVramState, uConfigKey, uMode,
            pInfo, pTiles, nTiles, uMemoState, uMemoIndex);
#else
        return GetBGLineGenerationSlow(iBG, uVramState, uConfigKey, uMode,
            pInfo, pTiles, nTiles, 0u, 0u);
#endif
    }

	/* Cold path. Correctness rules are unchanged from faststamp-v3; keeping
	   the large dependency walk out of the wrapper lets GCC inline the common
	   row-memo hit on EE. */
	__attribute__((noinline)) Uint32 GetBGLineGenerationSlow(Uint32 iBG, Uint32 uVramState,
		Uint32 uConfigKey, Uint32 uMode, const SnesBGInfoT *pInfo,
		const SnesRenderTileT *pTiles, Uint32 nTiles, Uint32 uMemoState, Uint32 uMemoIndex)
	{
		static const Uint16 ScrSizeOffset[4][4] =
		{
			{0x0000, 0x0000, 0x0000, 0x0000},
			{0x0000, 0x0400, 0x0000, 0x0400},
			{0x0000, 0x0000, 0x0400, 0x0400},
			{0x0000, 0x0400, 0x0800, 0x0C00}
		};
		Uint32 uStamp = 0;
#if SNPPU_BG_CACHE_ROWMEMO
        Uint32 dependencyPages = 0;
#endif

		Uint32 uAddr = uVramState & 0x0FFFu;
		Uint32 nMapWords = ((uMode == 0u || uMode == 1u || uMode == 3u) && pInfo->uChrSize)
			? ((nTiles + 1u) >> 1) : nTiles;
		while (nMapWords)
		{
			Uint32 uScreen = (uAddr >> 10) & 3u;
			Uint32 uPhysical = (pInfo->uScrAddr +
				ScrSizeOffset[pInfo->uScrSize & 3u][uScreen] +
				(uAddr & 0x03FFu)) & 0x7FFFu;
			Uint32 uChunkStamp = uChunks32[uPhysical >> 5];
			if (uChunkStamp > uStamp) uStamp = uChunkStamp;
#if SNPPU_BG_CACHE_ROWMEMO
            dependencyPages |= 1u << (uPhysical >> 10);
#endif

			Uint32 nStep = 32u - (uAddr & 0x1Fu);
			if (nStep > nMapWords) nStep = nMapWords;
			uAddr += nStep;
			nMapWords -= nStep;
			if (!(uAddr & 0x1Fu))
			{
				uAddr -= 32u;
				uAddr ^= (1u << 10);
			}
		}

		const Uint32 uTileShift = pInfo->uBitDepth == 2u ? 3u :
			(pInfo->uBitDepth == 4u ? 4u : 5u);
		const Uint32 nPhysicalTiles =
			(uMode == 5u && pInfo->uBitDepth && pInfo->uChrSize) ? 2u : 1u;
		Uint32 uLastChunk = 0xFFFFFFFFu;
#if SNPPU_BG_CACHE_FAST_STAMP
        /* With an aligned CHR base each 2/4-bpp tile is contained in
           one 16-word block. Use its existing fine stamp so writing a
           neighboring 4-bpp tile cannot evict this decoded BG line.
           An 8-bpp tile still requires the whole 32-word chunk. */
        if (nPhysicalTiles == 1u && !(pInfo->uChrAddr & 31u))
        {
            const bool fine = uTileShift < 5u;
            const Uint32 addressShift = fine ? 4u : 5u;
            const Uint32 base = pInfo->uChrAddr >> addressShift;
            const Uint32 tileToStamp = addressShift - uTileShift;
            const Uint32 wrap = 0x7fffu >> addressShift;
            const Uint32 *stamps = fine ? uBlocks : uChunks32;
            for (Uint32 i = 0; i < nTiles; ++i)
            {
                const Uint32 index = (base + ((Uint32)pTiles[i].uTile >> tileToStamp)) & wrap;
                if (index != uLastChunk)
                {
                    const Uint32 stamp = stamps[index];
                    if (stamp > uStamp) uStamp = stamp;
#if SNPPU_BG_CACHE_ROWMEMO
                    dependencyPages |= 1u << (index >> (10u - addressShift));
#endif
                    uLastChunk = index;
                }
            }
        }
		else
#endif
		for (Uint32 i = 0; i < nTiles; ++i)
		{
			const Uint32 uTile = pTiles[i].uTile;
			for (Uint32 j = 0; j < nPhysicalTiles; ++j)
			{
				const Uint32 uPhysicalTile = nPhysicalTiles > 1u
					? ((uTile + j) & 0x03FFu) : uTile;
				const Uint32 uPhysical = (pInfo->uChrAddr +
					(uPhysicalTile << uTileShift)) & 0x7FFFu;
				const Uint32 uChunk = uPhysical >> 5;
				if (uChunk != uLastChunk)
				{
					const Uint32 uChunkStamp = uChunks32[uChunk];
					if (uChunkStamp > uStamp) uStamp = uChunkStamp;
#if SNPPU_BG_CACHE_ROWMEMO
                    dependencyPages |= 1u << (uChunk >> 5);
#endif
					uLastChunk = uChunk;
				}
			}
		}

#if SNPPU_BG_CACHE_ROWMEMO
		LineMemoT *pMemo = &LineMemo[iBG & 3u][uMemoIndex];
		pMemo->uEpoch = uEpoch;
		pMemo->uState = uMemoState;
		pMemo->uConfig = uConfigKey;
		pMemo->uStamp = uStamp;
		pMemo->nTiles = nTiles;
        pMemo->uDependencyPages = CanReuseRegion(uMode, pInfo, nTiles) ?
            dependencyPages : 0u;
#else
		(void)iBG;
		(void)uConfigKey;
		(void)uMemoState;
		(void)uMemoIndex;
#endif
		return uStamp;
	}

};

#endif
