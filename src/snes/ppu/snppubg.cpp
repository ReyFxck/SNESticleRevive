/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snppubg behavior for SNES picture processing.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "types.h"
#include "console.h"
#include "snppu.h"
#include "snppurender.h"
#include "rendersurface.h"
#include "snmask.h"
#include "snmaskop.h"
#include "prof.h"
#include "sndbglog.h"

static Uint32 _SnesPPU_ScrSizeOffset[4][4]=
{
	{0x0000, 0x0000, 0x0000, 0x0000},
	{0x0000, 0x0400, 0x0000, 0x0400},
	{0x0000, 0x0000, 0x0400, 0x0400},
	{0x0000, 0x0400, 0x0800, 0x0C00}
};

static Uint8 _SNPPUBg_Tile16Pos[4][4] =
{
	{ 0,  1}, // normal
	{ 1,  0}, // flipx
	{16, 17}, // flipy
	{17, 16}, // flipxy
};

#ifndef SNPPU_WINDOW_MASK_CACHE
#define SNPPU_WINDOW_MASK_CACHE (TRUE)
#endif

#if CODE_PLATFORM == CODE_PS2 && SNPPU_WINDOW_MASK_CACHE
struct SnesPPUWindowMaskCacheEntryT
{
	Uint64 uKey0;
	Uint32 uKey1;
	Uint32 uReady;
	SNMaskT BGWindow[SNPPU_BGWINDOW_NUM];
};

/* HDMA window effects normally replay the same register sequence on the same
   scanline every frame. Cache the fully resolved six layer/color masks by
   scanline. A hit is exact: all four WH coordinates and all five selector /
   logic registers must match, so this cannot hide a mid-frame window change. */
static SnesPPUWindowMaskCacheEntryT
	_SnesPPU_WindowMaskCache[SNPPU_MAXLINE] _ALIGN(64);

static _INLINE Uint64 _SnesPPUWindowKey0(const SnesPPURegsT *pRegs)
{
	return ((Uint64)pRegs->wh0) |
	       ((Uint64)pRegs->wh1 << 8) |
	       ((Uint64)pRegs->wh2 << 16) |
	       ((Uint64)pRegs->wh3 << 24) |
	       ((Uint64)pRegs->w12sel << 32) |
	       ((Uint64)pRegs->w34sel << 40) |
	       ((Uint64)pRegs->wobjsel << 48) |
	       ((Uint64)pRegs->wbglog << 56);
}
#endif

// BG Fetch

/* Move one tile row down in the abstract ss-yyyyy-xxxxx tilemap address.
   A plain +32 would carry row 31 into the horizontal screen-select bit. */
static Uint16 _SNPPUOffsetNextRow(Uint16 uAddr)
{
	if ((uAddr & 0x03E0) != 0x03E0)
		return (Uint16)(uAddr + 0x20);

	uAddr &= (Uint16)~(0x1F << 5);
	uAddr ^= 0x0800;
	return uAddr;
}

static Uint32 _FetchOffset(Uint16 uAddr, Uint16 *pOffset, Int32 nTiles, SnesPPUScreenT **ppScreen)
{
    Uint32 uOffsetOR = 0;
    PROF_ENTER("_FetchOffset");
    // The first target tile is exempt; preserve the interleaved other stream.
    if (nTiles > 0) {
        *pOffset = 0;
        pOffset += 2;
        --nTiles;
    }
    while (nTiles > 0)
    {
        const Uint16 *src = (const Uint16 *)ppScreen[(uAddr >> 10) & 3] + (uAddr & 0x3ffu);
        const Int32 rowRemaining = 32 - (uAddr & 31u);
        const Int32 run = nTiles < rowRemaining ? nTiles : rowRemaining;
        for (Int32 i = 0; i < run; ++i) {
            const Uint16 word = src[i];
            pOffset[i * 2] = word;
            uOffsetOR |= word;
        }
        pOffset += run * 2;
        nTiles -= run;
        if (nTiles > 0) uAddr = (Uint16)(((uAddr + run) - 32u) ^ 0x400u);
    }
    PROF_LEAVE("_FetchOffset");
    return uOffsetOR;
}

static void _FetchBG8x8(Uint32 uAddr, SnesRenderTileT *pTile, Int32 nTiles, SnesPPUScreenT **ppScreen)
{
	PROF_ENTER("_FetchBG8x8");
	while (nTiles > 0)
	{
		const Uint16 *pScrData = (const Uint16 *)ppScreen[(uAddr >> 10) & 3] + (uAddr & 0x03FFu);
		Int32 nRun = 32 - (uAddr & 31u);
		if (nRun > nTiles) nRun = nTiles;
		for (Int32 i = 0; i < nRun; ++i)
		{
			const Uint16 uScrData = pScrData[i];
			pTile->uFlip = (uScrData >> 14) & 3;
			pTile->uPal = (uScrData >> 10) & 0xF;
			pTile->uTile = uScrData & 0x3FF;
			pTile->uOffsetY = 0;
			++pTile;
		}
		nTiles -= nRun;
		/* Only a full run can continue into the adjacent horizontal screen. */
		if (nTiles > 0)
			uAddr = ((uAddr + (Uint32)nRun) - 32u) ^ 0x400u;
	}
	PROF_LEAVE("_FetchBG8x8");
}

static void _FetchBG16x16(Uint32 uAddr, SnesRenderTileT *pTile, Int32 nTiles, SnesPPUScreenT **ppScreen, Uint32 uFlipXOR)
{
    PROF_ENTER("_FetchBG16x16");
    // Split the initial odd 8px half once. Every following map cell emits
    // two descriptors, apart from a possible one-descriptor final cell.
    if (nTiles > 0 && (uFlipXOR & 1u))
    {
        const Uint16 word = ((const Uint16 *)ppScreen[(uAddr >> 10) & 3])[uAddr & 0x3ffu];
        const Uint32 flip = word >> 14;
        pTile->uTile = (word & 0x3ffu) + _SNPPUBg_Tile16Pos[flip ^ uFlipXOR][0];
        pTile->uPal = (word >> 10) & 15u;
        pTile->uFlip = flip;
        pTile->uOffsetY = 0;
        ++pTile;
        --nTiles;
        ++uAddr;
        if (!(uAddr & 31u)) uAddr = (uAddr - 32u) ^ 0x400u;
        uFlipXOR &= ~1u;
    }
    while (nTiles > 0)
    {
        const Uint16 *src = (const Uint16 *)ppScreen[(uAddr >> 10) & 3] + (uAddr & 0x3ffu);
        const Int32 rowRemaining = 32 - (uAddr & 31u);
        const Int32 pairs = nTiles / 2 < rowRemaining ? nTiles / 2 : rowRemaining;
        for (Int32 i = 0; i < pairs; ++i)
        {
            const Uint16 word = src[i];
            const Uint32 flip = word >> 14, pal = (word >> 10) & 15u, tile = word & 0x3ffu;
            const Uint8 *offset = _SNPPUBg_Tile16Pos[flip ^ uFlipXOR];
            pTile[0].uTile = tile + offset[0];
            pTile[1].uTile = tile + offset[1];
            pTile[0].uPal = pTile[1].uPal = pal;
            pTile[0].uFlip = pTile[1].uFlip = flip;
            pTile[0].uOffsetY = pTile[1].uOffsetY = 0;
            pTile += 2;
        }
        nTiles -= pairs * 2;
        if (!nTiles) break;
        if (pairs < rowRemaining)
        {
            // Final odd descriptor must not write past the requested count.
            const Uint16 word = src[pairs];
            const Uint32 flip = word >> 14;
            pTile->uTile = (word & 0x3ffu) + _SNPPUBg_Tile16Pos[flip ^ uFlipXOR][0];
            pTile->uPal = (word >> 10) & 15u;
            pTile->uFlip = flip;
            pTile->uOffsetY = 0;
            break;
        }
        uAddr = ((uAddr + pairs) - 32u) ^ 0x400u;
    }
    PROF_LEAVE("_FetchBG16x16");
}

// The 8x8 map needs coarse X only. OPT replaces coarse scroll while
// preserving the original fine X, which the compositor consumes later.
// Work in tile-column units from the start and hoist default Y + line.
static inline void _DecodeOffset8Cell(SnesRenderTileT *tile,
    Uint16 word, Uint32 pixelY)
{
    tile->uFlip = (word >> 14) & 3u;
    tile->uPal = (word >> 10) & 15u;
    tile->uTile = word & 1023u;
    tile->uOffsetY = pixelY & 7u;
}

static inline void _FetchOffset8Cell(SnesRenderTileT *tile,
    SnesPPUScreenT **screens, Uint32 tileX, Uint32 pixelY)
{
    const Uint32 x = tileX & 63u;
    const Uint32 y = (pixelY >> 3) & 63u;
    const Uint16 word = ((Uint16 *)screens[(x >> 5) | ((y >> 5) << 1)])
        [(x & 31u) | ((y & 31u) << 5)];
    _DecodeOffset8Cell(tile, word, pixelY);
}

static void _FetchBG8x8Offset(Uint32 uScrollX, Uint32 uScrollY, Int32 iLine,
    SnesRenderTileT *pTile, Int32 nTiles, SnesPPUScreenT **ppScreen,
    Uint16 *pOffset, Uint32 uOffsetMask)
{
    PROF_ENTER("_FetchBG8x8Offset");
    const Uint32 defaultX = uScrollX >> 3;
    const Uint32 defaultY = uScrollY + iLine;
    // Horizontal-only OPT (or disabled vertical OPT for this BG) shares
    // one physical tilemap row, even as columns change screens. Resolve
    // the two possible row bases once instead of per tile.
    const Uint32 pageY = ((defaultY >> 8) & 1u) << 1;
    const Uint32 rowY = ((defaultY >> 3) & 31u) << 5;
    const Uint16 *rows[2] = {
        (const Uint16 *)ppScreen[pageY] + rowY,
        (const Uint16 *)ppScreen[pageY | 1u] + rowY
    };
    for (Int32 column = 0; column < nTiles; ++column, pOffset += 2)
    {
        const Uint32 ox = pOffset[0], oy = pOffset[1];
        const Uint32 x = ((ox & uOffsetMask) ? ((ox >> 3) & 127u) : defaultX) + column;
        if (oy & uOffsetMask)
            _FetchOffset8Cell(pTile + column, ppScreen, x, (oy & 1023u) + iLine);
        else
            _DecodeOffset8Cell(pTile + column, rows[(x >> 5) & 1u][x & 31u], defaultY);
    }
    PROF_LEAVE("_FetchBG8x8Offset");
}

#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
// Independent pixel-coordinate reference for the horizontal/default-row
// specialization. Includes all map mirroring layouts and mixed H/V OPT.
Bool SnesPPUCheckOffset8Row()
{
    static Uint16 maps[4][1024];
    Uint32 seed = 0xa173f49bu;
    auto next = [&]() -> Uint32 {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed;
    };
    for (auto &map : maps)
        for (auto &word : map) word = (Uint16)next();
    for (Uint32 layout = 0; layout < 4; ++layout)
    {
        SnesPPUScreenT *screens[4];
        for (Uint32 p = 0; p < 4; ++p)
            screens[p] = (SnesPPUScreenT *)maps[p & layout];
        for (Uint32 trial = 0; trial < 2048; ++trial)
        {
            Uint32 sx = next() & 1023u, sy = next() & 1023u;
            Int32 line = (Int32)(next() % 240u);
            Uint32 mask = (trial & 1) ? 0x2000 : 0x4000;
            Uint16 offsets[66];
            SnesRenderTileT out[33] = {};
            for (Uint32 n = 0; n < 66; ++n)
                offsets[n] = (Uint16)next();
            if (trial & 2)
                for (Uint32 n = 1; n < 66; n += 2) offsets[n] &= ~mask;
            _FetchBG8x8Offset(sx, sy, line, out, 33, screens, offsets, mask);
            for (Uint32 n = 0; n < 33; ++n)
            {
                Uint32 x = ((offsets[2*n] & mask) ?
                    ((offsets[2*n] & 0x3f8u) | (sx & 7u)) : sx) + 8*n;
                Uint32 y = ((offsets[2*n+1] & mask) ?
                    (offsets[2*n+1] & 1023u) : sy) + line;
                Uint32 tx = (x / 8) % 64, ty = (y / 8) % 64;
                Uint32 page = (tx / 32 + (ty / 32)*2) & layout;
                Uint16 word = maps[page][(ty % 32)*32 + tx % 32];
                if (out[n].uTile != (word & 1023u) ||
                    out[n].uPal != ((word >> 10) & 15u) ||
                    out[n].uFlip != (word >> 14) ||
                    out[n].uOffsetY != (y & 7u)) return FALSE;
            }
        }
    }
    return TRUE;
}
#endif

static void _FetchBG8x8Offset2(Uint32 uScrollX, Uint32 uScrollY, Int32 iLine,
    SnesRenderTileT *pTile, Int32 nTiles, SnesPPUScreenT **ppScreen,
    Uint16 *pOffset, Uint32 uOffsetMask)
{
    PROF_ENTER("_FetchBG8x8Offset2");
    const Uint32 defaultX = uScrollX >> 3;
    const Uint32 defaultY = uScrollY + iLine;
    for (Int32 column = 0; column < nTiles; ++column, pOffset += 2)
    {
        Uint32 x = defaultX, y = defaultY;
        const Uint32 offset = pOffset[0];
        if (offset & uOffsetMask)
        {
            if (offset & 0x8000u) y = (offset & 1023u) + iLine;
            else x = (offset >> 3) & 127u;
        }
        _FetchOffset8Cell(pTile + column, ppScreen, x + column, y);
    }
    PROF_LEAVE("_FetchBG8x8Offset2");
}

static void _GetScreenPtrs(SnesPPUScreenT **ppScreen, SnesPPU *pPPU, Uint32 uScrAddr, Uint32 uScrSize)
{
	// get pointers to screens
	ppScreen[0] = (SnesPPUScreenT *)pPPU->GetVramPtr(uScrAddr + _SnesPPU_ScrSizeOffset[uScrSize][0]);
	ppScreen[1] = (SnesPPUScreenT *)pPPU->GetVramPtr(uScrAddr + _SnesPPU_ScrSizeOffset[uScrSize][1]);
	ppScreen[2] = (SnesPPUScreenT *)pPPU->GetVramPtr(uScrAddr + _SnesPPU_ScrSizeOffset[uScrSize][2]);
	ppScreen[3] = (SnesPPUScreenT *)pPPU->GetVramPtr(uScrAddr + _SnesPPU_ScrSizeOffset[uScrSize][3]);
}

#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
Uint32 g_RomLabBGMapReloads = 0;
#endif

Uint32 SnesPPURender::FetchBG(const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine, Uint32 &uOldVramAddr)
{
	Uint32 uScrollX, uScrollY;
	Uint32 uTileX, uTileY;
	Uint32 uVramAddr = 0;
	Uint32 uFlipXOR;
	SnesPPUScreenT *pScreen[4];
	Uint32 uResult = 0;

	if (!pBGInfo->uBitDepth)
	{
		// no fetching
		return uResult;
	}

	{
		const SnesPPURegsT *pRegs = m_pPPU->GetRegs();
		const Uint8 uMode = (Uint8)(pRegs->bgmode & 7);
		iLine = _SnesPPUVerticalFetchLine(
			iLine, pBGInfo->uMosaic, uMode,
			(pRegs->setini & SNESPPU_SETINI_INTERLACE) ? TRUE : FALSE,
			m_pPPU->GetField());
	}

	uScrollX = pBGInfo->uScrollX;
	uScrollY = pBGInfo->uScrollY + iLine;

	// determine if fine scrollX has changed
	if (((uOldVramAddr>>16)&7)!=(uScrollX&7))
	{
		// force palette fetch
		uResult |= SNPPU_BGFLAGS_FETCHPAL;
	}

	// determine if fine scrollY has changed
	if (((uOldVramAddr>>24)&7)!=(uScrollY&7))
	{
		// force chr fetch
		uResult |= SNPPU_BGFLAGS_FETCHCHR;
	}

	/* Revive 1.1.1 PPU accuracy (cross-checked against MesenCE and
	   SNESticle Aurora): Modes 5/6 are horizontally hi-res. A large BG
	   map cell is 16 physical dots wide but only 8 pixels wide in this
	   256-pixel carrier, while remaining 16 pixels tall. */
	{
		const Uint8 uBGMode = (Uint8)(m_pPPU->GetRegs()->bgmode & 7);
		if ((uBGMode == 5 || uBGMode == 6) && pBGInfo->uChrSize)
		{
			Uint32 uVHalf = (uScrollY >> 3) & 1;
			Int32 iTile;

			uTileX = (uScrollX >> 3) & 63;
			uTileY = (uScrollY >> 4) & 63;

			uVramAddr  = (uTileX & 0x1F);
			uVramAddr |= (uTileY & 0x1F) << 5;
			uVramAddr |= (uTileX >> 5) << 10;
			uVramAddr |= (uTileY >> 5) << 11;
			/* Keep the vertical half in the cache key. */
			uVramAddr |= uVHalf << 13;

			if (uVramAddr != (uOldVramAddr & 0xFFFF))
			{
#if SNDBG_LOG
				g_DbgBGMapReloads++;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                ++g_RomLabBGMapReloads;
#endif
				_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr,
					pBGInfo->uScrSize);
				_FetchBG8x8(uVramAddr & 0x0FFF, pTiles, nTiles, pScreen);

				for (iTile = 0; iTile < nTiles; iTile++)
				{
					/* Lower half of a 16px-tall hires tile is character +16;
					   vertical flip swaps the halves. */
					if (uVHalf ^ ((pTiles[iTile].uFlip >> 1) & 1))
						pTiles[iTile].uTile =
							(Uint16)((pTiles[iTile].uTile + 16) & 0x03FF);
				}
				uResult |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
			}

			uVramAddr |= (uScrollX & 7) << 16;
			uVramAddr |= (uScrollY & 7) << 24;
			uOldVramAddr = uVramAddr;
			return uResult;
		}
	}

	// perform BG line caching
	switch(pBGInfo->uChrSize)
	{
	case 0:
		// fetch tiles (8x8)
		// calculate tile x/y
		uTileX = (uScrollX >> 3) & 63;
		uTileY = (uScrollY >> 3) & 63;

		// calculate vram tile address (ssyyyyyxxxxx)
		uVramAddr = (uTileX & 0x1F) << 0 ;
		uVramAddr|= (uTileY & 0x1F) << 5 ;
		uVramAddr|= (uTileX >>   5) << 10;
		uVramAddr|= (uTileY >>   5) << 11;

		if (uVramAddr != (uOldVramAddr&0xFFFF))
		{
#if SNDBG_LOG
			g_DbgBGMapReloads++;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                ++g_RomLabBGMapReloads;
#endif
			// get pointers to screens
			_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr, pBGInfo->uScrSize);

			_FetchBG8x8(uVramAddr, pTiles, nTiles, pScreen);

			// force chr+pal fetch
			uResult |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
		}
		break;
	case 1:
		// fetch tiles (16x16)
		// calculate tile x/y
		uTileX = (uScrollX >> 4) & 63;
		uTileY = (uScrollY >> 4) & 63;

		// calculate tile flip
		uFlipXOR = 0;
		if (uScrollX & 8) uFlipXOR|=1;
		if (uScrollY & 8) uFlipXOR|=2;

		// calculate vram tile address (ssyyyyyxxxxx)
		uVramAddr = (uTileX & 0x1F) << 0 ;
		uVramAddr|= (uTileY & 0x1F) << 5 ;
		uVramAddr|= (uTileX >>   5) << 10;
		uVramAddr|= (uTileY >>   5) << 11;
		uVramAddr|= uFlipXOR << 12;

		if (uVramAddr != (uOldVramAddr&0xFFFF))
		{
#if SNDBG_LOG
			g_DbgBGMapReloads++;
#endif
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
                ++g_RomLabBGMapReloads;
#endif
			// get pointers to screens
			_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr, pBGInfo->uScrSize);

			_FetchBG16x16(uVramAddr & 0xFFF, pTiles, nTiles, pScreen, uFlipXOR);

			// force chr+pal fetch
			uResult |= SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL;
		}
		break;

	default:
		assert(0);
		break;

	}

	uVramAddr|= (uScrollX&7)<<16;
	uVramAddr|= (uScrollY&7)<<24;

	// set vram addr
	uOldVramAddr = uVramAddr;

    return uResult;
}

/* Offset-per-tile is evaluated in 8-pixel screen columns even when the
   target BG uses 16x16 map tiles.  Resolve the enclosing map entry, then
   select its 8x8 quadrant. */
static void _FetchBG16x16Offset(
	Uint32 uScrollX,
	Uint32 uScrollY,
	Int32 iLine,
	SnesRenderTileT *pTile,
	Int32 nTiles,
	SnesPPUScreenT **ppScreen,
	Uint16 *pOffset,
	Uint32 uOffsetMask,
	Bool bMode4)
{
	Uint32 uX = 0;

	PROF_ENTER("_FetchBG16x16Offset");

	while (nTiles > 0)
	{
		Uint32 uTileScrollX = uScrollX;
		Uint32 uTileScrollY = uScrollY;
		Uint16 *pOpt = (uX >= 16) ? (pOffset - 2) : NULL;

		if (pOpt)
		{
			if (bMode4)
			{
				/* Mode 4 shares one word; bit 15 selects vertical OPT. */
				if (pOpt[0] & uOffsetMask)
				{
					if (pOpt[0] & 0x8000)
						uTileScrollY = pOpt[0] & 0x3FF;
					else
						uTileScrollX =
							(uScrollX & 7) | (pOpt[0] & 0x3F8);
				}
			}
			else
			{
				if (pOpt[0] & uOffsetMask)
					uTileScrollX =
						(uScrollX & 7) | (pOpt[0] & 0x3F8);
				if (pOpt[1] & uOffsetMask)
					uTileScrollY = pOpt[1] & 0x3FF;
			}
		}

		uTileScrollX += uX;
		uTileScrollY += iLine;

		Uint32 uTileX = (uTileScrollX >> 4) & 63;
		Uint32 uTileY = (uTileScrollY >> 4) & 63;
		Uint32 uSubX = (uTileScrollX >> 3) & 1;
		Uint32 uSubY = (uTileScrollY >> 3) & 1;
		Uint32 uAddr = (uTileX & 0x1F) |
			((uTileY & 0x1F) << 5) |
			((uTileX >> 5) << 10) |
			((uTileY >> 5) << 11);
		Uint16 *pScrData = (Uint16 *)ppScreen[(uAddr >> 10) & 3];
		Uint16 uScrData = pScrData[uAddr & 0x03FF];
		Uint32 uTile16 = uScrData & 0x03FF;
		Uint32 uFlip = (uScrData >> 14) & 3;
		Uint32 uQuadrant = uSubX | (uSubY << 1);
		Uint8 *pSubTile = _SNPPUBg_Tile16Pos[uFlip ^ uQuadrant];

		pTile->uTile = (Uint16)((uTile16 + pSubTile[0]) & 0x03FF);
		pTile->uFlip = (Uint8)uFlip;
		pTile->uPal = (Uint8)((uScrData >> 10) & 0x0F);
		pTile->uOffsetY = (Uint8)(uTileScrollY & 7);

		pTile++;
		pOffset += 2;
		uX += 8;
		nTiles--;
	}

	PROF_LEAVE("_FetchBG16x16Offset");
}

/* Mode 6 uses a 16-dot-wide/16px-tall large BG cell. In the
   256-pixel carrier that is 8x16, unlike the normal 16x16 path. */
static void _FetchBGMode6LargeOffset(
	Uint32 uScrollX,
	Uint32 uScrollY,
	Int32 iLine,
	SnesRenderTileT *pTile,
	Int32 nTiles,
	SnesPPUScreenT **ppScreen,
	Uint16 *pOffset,
	Uint32 uOffsetMask)
{
	Uint32 uX = 0;
	const Uint32 uFineX = uScrollX & 7;

	while (nTiles > 0)
	{
		Uint32 sx = uScrollX;
		Uint32 sy = uScrollY;
		Uint32 tx, ty, addr;
		Uint16 scr;
		Uint16 ox = pOffset[0];
		Uint16 oy = pOffset[1];

		if (ox & uOffsetMask)
			sx = uFineX | (ox & 0x3F8);
		if (oy & uOffsetMask)
			sy = oy & 0x3FF;

		sx += uX;
		sy += iLine;
		tx = (sx >> 3) & 63;
		ty = (sy >> 4) & 63;
		addr = (tx & 0x1F) | ((ty & 0x1F) << 5) |
			((tx >> 5) << 10) | ((ty >> 5) << 11);
		scr = ((Uint16 *)ppScreen[(addr >> 10) & 3])[addr & 0x03FF];

		pTile->uFlip = (Uint8)((scr >> 14) & 3);
		pTile->uPal = (Uint8)((scr >> 10) & 0x0F);
		pTile->uTile = (Uint16)(scr & 0x03FF);
		if (((sy >> 3) & 1) ^ ((pTile->uFlip >> 1) & 1))
			pTile->uTile = (Uint16)((pTile->uTile + 16) & 0x03FF);
		pTile->uOffsetY = (Uint8)(sy & 7);

		pTile++;
		pOffset += 2;
		uX += 8;
		nTiles--;
	}
}

Uint32 SnesPPURender::FetchBGOffset(const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine, Uint16 *pOffset, Uint32 uOffsetMask, Bool bVOffset)
{
	SnesPPUScreenT *pScreen[4];

	if (!pBGInfo->uBitDepth)
	{
		// no fetching
		return 0;
	}

	{
		const SnesPPURegsT *pRegs = m_pPPU->GetRegs();
		const Uint8 uMode = (Uint8)(pRegs->bgmode & 7);
		if (uMode == 6 && (pRegs->setini & SNESPPU_SETINI_INTERLACE))
		{
			iLine = _SnesPPUVerticalFetchLine(
				iLine, pBGInfo->uMosaic, uMode, TRUE,
				m_pPPU->GetField());
		}
	}

#if SNDBG_LOG
	g_DbgBGMapReloads++;
#endif

	// perform BG line caching
	switch(pBGInfo->uChrSize)
	{
	case 0:
		// get pointers to screens
		_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr, pBGInfo->uScrSize);

		if (bVOffset)
		{
			_FetchBG8x8Offset2(pBGInfo->uScrollX, pBGInfo->uScrollY, iLine, pTiles, nTiles, pScreen, pOffset, uOffsetMask);
		} else
		{
			_FetchBG8x8Offset(pBGInfo->uScrollX, pBGInfo->uScrollY, iLine, pTiles, nTiles, pScreen, pOffset, uOffsetMask);
		}
		break;
	case 1:
		_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr,
			pBGInfo->uScrSize);
		if ((m_pPPU->GetRegs()->bgmode & 7) == 6)
		{
			_FetchBGMode6LargeOffset(pBGInfo->uScrollX, pBGInfo->uScrollY,
				iLine, pTiles, nTiles, pScreen, pOffset, uOffsetMask);
		}
		else
		{
			_FetchBG16x16Offset(pBGInfo->uScrollX, pBGInfo->uScrollY,
				iLine, pTiles, nTiles, pScreen, pOffset, uOffsetMask,
				bVOffset);
		}
		break;

	default:
		assert(0);
		break;

	}

	return SNPPU_BGFLAGS_FETCHCHR | SNPPU_BGFLAGS_FETCHPAL | SNPPU_BGFLAGS_OFFSET;
}

static Uint16 _SNPPUReadOffset16Cell(
	Uint32 uPixelX,
	Uint32 uPixelY,
	SnesPPUScreenT **ppScreen)
{
	Uint32 uTileX = (uPixelX >> 4) & 63;
	Uint32 uTileY = (uPixelY >> 4) & 63;
	Uint32 uAddr = (uTileX & 0x1F) |
		((uTileY & 0x1F) << 5) |
		((uTileX >> 5) << 10) |
		((uTileY >> 5) << 11);

	return ((Uint16 *)ppScreen[(uAddr >> 10) & 3])[uAddr & 0x03FF];
}

static Uint32 _FetchOffset16x16Map(
	Uint32 uScrollX,
	Uint32 uScrollY,
	Uint16 *pOffset,
	SnesPPUScreenT **ppScreen,
	Bool bVOffset)
{
	Uint32 uOffsetOR = 0;
	Int32 i;

	pOffset[0] = 0;
	pOffset[1] = 0;

	/* OPT lookups advance every eight screen pixels even when BG3's own
	   tilemap consists of 16x16 cells. */
	for (i = 1; i < 33; i++)
	{
		Uint32 uX = (uScrollX & ~7U) + ((Uint32)(i - 1) << 3);
		Uint16 h = _SNPPUReadOffset16Cell(uX, uScrollY, ppScreen);

		pOffset[i * 2] = h;
		uOffsetOR |= h;

		if (bVOffset)
		{
			Uint16 v = _SNPPUReadOffset16Cell(uX, uScrollY + 8,
				ppScreen);
			pOffset[i * 2 + 1] = v;
			uOffsetOR |= v;
		}
		else
		{
			pOffset[i * 2 + 1] = 0;
		}
	}

	return uOffsetOR;
}

static Uint16 _SNPPUReadOffsetMode6LargeCell(
	Uint32 uPixelX, Uint32 uPixelY, SnesPPUScreenT **ppScreen)
{
	Uint32 tx = (uPixelX >> 3) & 63;
	Uint32 ty = (uPixelY >> 4) & 63;
	Uint32 addr = (tx & 0x1F) | ((ty & 0x1F) << 5) |
		((tx >> 5) << 10) | ((ty >> 5) << 11);
	return ((Uint16 *)ppScreen[(addr >> 10) & 3])[addr & 0x03FF];
}

static Uint32 _FetchOffsetMode6LargeMap(
	Uint32 uScrollX, Uint32 uScrollY, Uint16 *pOffset,
	SnesPPUScreenT **ppScreen)
{
	Uint32 uOffsetOR = 0;
	Int32 i;
	pOffset[0] = 0;
	pOffset[1] = 0;
	for (i = 1; i < 33; i++)
	{
		Uint32 x = (uScrollX & ~7U) + ((Uint32)(i - 1) << 3);
		Uint16 h = _SNPPUReadOffsetMode6LargeCell(x, uScrollY, ppScreen);
		Uint16 v = _SNPPUReadOffsetMode6LargeCell(x, uScrollY + 8, ppScreen);
		pOffset[i * 2] = h;
		pOffset[i * 2 + 1] = v;
		uOffsetOR |= h | v;
	}
	return uOffsetOR;
}

Uint32 SnesPPURender::FetchOffset(const SnesBGInfoT *pBGInfo, Uint16 *pOffset,
	Int32 iLine, Uint32 &uOldVramAddr, Bool bVOffset)
{
	Uint32 uScrollX = pBGInfo->uScrollX;
	Uint32 uScrollY = pBGInfo->uScrollY;
	Uint32 uOffsetOR = 0;
	Uint32 uCacheKey;
	SnesPPUScreenT *pScreen[4];

	/* BG3VOFS chooses the horizontal OPT row.  In Mode 2 the vertical
	   stream comes from the corresponding row eight pixels below. */
	(void)iLine;

	/* Include map layout and eight-pixel phase so 16x16 cells are not
	   incorrectly reused after an eight-pixel scroll. */
	uCacheKey =
		((uScrollX >> 3) & 0x7F) |
		(((uScrollY >> 3) & 0x7F) << 7) |
		(((pBGInfo->uScrAddr >> 10) & 0x1F) << 14) |
		((pBGInfo->uScrSize & 3) << 19) |
		((pBGInfo->uChrSize & 1) << 21) |
		((bVOffset ? 1U : 0U) << 22) |
		(((m_pPPU->GetRegs()->bgmode & 7) & 7U) << 23);

	if (uCacheKey != uOldVramAddr)
	{
		_GetScreenPtrs(pScreen, m_pPPU, pBGInfo->uScrAddr,
			pBGInfo->uScrSize);

		if (pBGInfo->uChrSize == 0)
		{
			Uint32 uTileX = (uScrollX >> 3) & 63;
			Uint32 uTileY = (uScrollY >> 3) & 63;
			Uint16 uVramAddr = (Uint16)((uTileX & 0x1F) |
				((uTileY & 0x1F) << 5) |
				((uTileX >> 5) << 10) |
				((uTileY >> 5) << 11));

			uOffsetOR = _FetchOffset(uVramAddr, pOffset, 33, pScreen);

			if (bVOffset)
			{
				uOffsetOR |= _FetchOffset(_SNPPUOffsetNextRow(uVramAddr),
					pOffset + 1, 33, pScreen);
			}
			else
			{
				Int32 i;
				for (i = 0; i < 33; i++)
					pOffset[i * 2 + 1] = 0;
			}
		}
		else
		{
			if ((m_pPPU->GetRegs()->bgmode & 7) == 6)
				uOffsetOR = _FetchOffsetMode6LargeMap(uScrollX, uScrollY,
					pOffset, pScreen);
			else
				uOffsetOR = _FetchOffset16x16Map(uScrollX, uScrollY,
					pOffset, pScreen, bVOffset);
		}

		uOldVramAddr = uCacheKey;
		/* BGOffset[0..65] contains 33 pairs.  Slot 66 is the cache;
		   the former slot 64 overwrote the last horizontal entry. */
		pOffset[66] = (Uint16)uOffsetOR;
	}
	else
	{
		uOffsetOR = pOffset[66];
	}

	return uOffsetOR;
}

void _SetBGMask(SNMaskT *pMask, SNMaskT *pWindow, Uint8 uWSel, Uint8 uWLog)
{
	SNMaskT *pWindow1=NULL;
	SNMaskT *pWindow2 = NULL;

	// get pointers to windows
	if (uWSel & 2)
		pWindow1 = (uWSel & 1) ? &pWindow[2] : &pWindow[0];
	if (uWSel & 8)
		pWindow2 = (uWSel & 4) ? &pWindow[3] : &pWindow[1];

	if (pWindow1)
	{
		if (pWindow2)
		{
			// logically combine windows
			switch (uWLog & 3)
			{
			case 0: // OR
				SNMaskOR(pMask, pWindow1, pWindow2);
				break;
			case 1: // AND
				SNMaskAND(pMask, pWindow1, pWindow2);
				break;
			case 2: // XOR
				SNMaskXOR(pMask, pWindow1, pWindow2);
				break;
			case 3: // XNOR
				SNMaskXNOR(pMask, pWindow1, pWindow2);
				break;
			}
		} else
		{
			// use window 1
			SNMaskCopy(pMask, pWindow1);
		}

	} else
	{
		if (pWindow2)
		{
			// use window 1
			SNMaskCopy(pMask, pWindow2);
		} else
		{
			// use no windows
			SNMaskClear(pMask);
		}
	}

}

#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
Bool g_RomLabScanlineMetaCache = TRUE;
Uint32 g_RomLabBGInfoHits = 0, g_RomLabBGInfoDecodes = 0;
Uint32 g_RomLabOBJRangeUses = 0;
#endif

const SnesBGInfoT *SnesPPURender::GetBGInfo(const SnesPPURegsT *pRegs)
{
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
    if (!g_RomLabScanlineMetaCache)
    {
        ++g_RomLabBGInfoDecodes;
        DecodeBGInfo(m_BGInfo);
        m_BGInfoValid = FALSE;
        return m_BGInfo;
    }
#endif
    /* Exact byte key: the eight configuration registers, then all eight
       scroll words. Copy unaligned words safely; never read a padding byte.
       HDMA and direct register changes match only when all inputs match. */
    static_assert(offsetof(SnesPPURegsT, bg34nba) -
                  offsetof(SnesPPURegsT, bgmode) == 7, "BG config layout");
    static_assert(offsetof(SnesPPURegsT, bg4vofs) -
                  offsetof(SnesPPURegsT, bg1hofs) == 14 &&
                  sizeof(SnesReg16T) == 2, "BG scroll layout");
    const Uint8 *raw = (const Uint8 *)pRegs;
    Uint64 config, scroll0, scroll1;
    __builtin_memcpy(&config, raw + offsetof(SnesPPURegsT, bgmode), 8);
    __builtin_memcpy(&scroll0, raw + offsetof(SnesPPURegsT, bg1hofs), 8);
    __builtin_memcpy(&scroll1, raw + offsetof(SnesPPURegsT, bg3hofs), 8);
    if (m_BGInfoValid && m_BGInfoKey[0] == config &&
        m_BGInfoKey[1] == scroll0 && m_BGInfoKey[2] == scroll1)
    {
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
        ++g_RomLabBGInfoHits;
#endif
        return m_BGInfo;
    }
    DecodeBGInfo(m_BGInfo);
    m_BGInfoKey[0] = config;
    m_BGInfoKey[1] = scroll0;
    m_BGInfoKey[2] = scroll1;
    m_BGInfoValid = TRUE;
#if defined(SNESTICLE_ROMLAB) && SNESTICLE_ROMLAB
    ++g_RomLabBGInfoDecodes;
#endif
    return m_BGInfo;
}

void SnesPPURender::DecodeBGInfo(SnesBGInfoT *pBGInfo)
{
	const SnesPPURegsT *pRegs = m_pPPU->GetRegs();

	/* Several modes do not assign every palette/priority/depth field below.
	   Leaving this scanline-local structure uninitialized can enable phantom
	   BG layers and add a large amount of useless tile work. */
	memset(pBGInfo, 0, sizeof(*pBGInfo) * 4);

	pBGInfo[0].uScrollX = pRegs->bg1hofs.w & 0x3FF;
	pBGInfo[0].uScrollY = pRegs->bg1vofs.w & 0x3FF;
	pBGInfo[0].uScrAddr = (pRegs->bg1sc >> 2) << 10;
	pBGInfo[0].uScrSize =  pRegs->bg1sc & 3;
	pBGInfo[0].uChrAddr =  ((pRegs->bg12nba >> 0) & 0x7) << 12;
	pBGInfo[0].uChrSize =  (pRegs->bgmode >> 4) & 1;
	pBGInfo[0].uMosaic  = (pRegs->mosaic&1) ? (pRegs->mosaic>>4) : 0;

	pBGInfo[1].uScrollX = pRegs->bg2hofs.w & 0x3FF;
	pBGInfo[1].uScrollY = pRegs->bg2vofs.w & 0x3FF;
	pBGInfo[1].uScrAddr = (pRegs->bg2sc >> 2) << 10;
	pBGInfo[1].uScrSize =  pRegs->bg2sc & 3;
	pBGInfo[1].uChrAddr =  ((pRegs->bg12nba >> 4) & 0x7) << 12;
	pBGInfo[1].uChrSize =  (pRegs->bgmode >> 5) & 1;
	pBGInfo[1].uMosaic  = (pRegs->mosaic&2) ? (pRegs->mosaic>>4) : 0;

	pBGInfo[2].uScrollX = pRegs->bg3hofs.w & 0x3FF;
	pBGInfo[2].uScrollY = pRegs->bg3vofs.w & 0x3FF;
	pBGInfo[2].uScrAddr = (pRegs->bg3sc >> 2) << 10;
	pBGInfo[2].uScrSize =  pRegs->bg3sc & 3;
	pBGInfo[2].uChrAddr =  ((pRegs->bg34nba >> 0) & 0x7) << 12;
	pBGInfo[2].uChrSize =  (pRegs->bgmode >> 6) & 1;
	pBGInfo[2].uMosaic  = (pRegs->mosaic&4) ? (pRegs->mosaic>>4) : 0;

	pBGInfo[3].uScrollX = pRegs->bg4hofs.w & 0x3FF;
	pBGInfo[3].uScrollY = pRegs->bg4vofs.w & 0x3FF;
	pBGInfo[3].uScrAddr = (pRegs->bg4sc >> 2) << 10;
	pBGInfo[3].uScrSize =  pRegs->bg4sc & 3;
	pBGInfo[3].uChrAddr =  ((pRegs->bg34nba >> 4) & 0x7) << 12;
	pBGInfo[3].uChrSize =  (pRegs->bgmode >> 7) & 1;
	pBGInfo[3].uMosaic  = (pRegs->mosaic&8) ? (pRegs->mosaic>>4) : 0;

	switch (pRegs->bgmode & 7)
	{
	case 0:
		pBGInfo[0].uBitDepth= 2;
		pBGInfo[1].uBitDepth= 2;
		pBGInfo[2].uBitDepth= 2;
		pBGInfo[3].uBitDepth= 2;
		pBGInfo[0].uPalBase = 0x0;
		pBGInfo[1].uPalBase = 0x1;
		pBGInfo[2].uPalBase = 0x2;
		pBGInfo[3].uPalBase = 0x3;
		pBGInfo[0].Priority  =  3;
		pBGInfo[1].Priority  =  2;
		pBGInfo[2].Priority  =  1;
		pBGInfo[3].Priority  =  0;
		break;

	case 1:
		pBGInfo[0].uBitDepth= 4;
		pBGInfo[1].uBitDepth= 4;
		pBGInfo[2].uBitDepth= 2;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].uPalBase = 0x00;
		pBGInfo[1].uPalBase = 0x00;
		pBGInfo[2].uPalBase = 0x00;
		pBGInfo[3].uPalBase = 0x00;
		pBGInfo[0].Priority  =  3;
		pBGInfo[1].Priority  =  2;
		pBGInfo[2].Priority  =  1;
		pBGInfo[3].Priority  =  0;
		break;

	case 3:
		pBGInfo[0].uBitDepth= 8;
		pBGInfo[1].uBitDepth= 4;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
        pBGInfo[0].Priority  =  5;
		pBGInfo[1].Priority  =  4;
		break;

	// these have offset per tile!
	case 2:
        pBGInfo[0].uBitDepth= 4;
		pBGInfo[1].uBitDepth= 4;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].Priority  =  5;
		pBGInfo[1].Priority  =  4;
		break;
		// these have offset per tile!
	case 4:
		pBGInfo[0].uBitDepth= 8;
		pBGInfo[1].uBitDepth= 2;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].uPalBase = 0x00;
		pBGInfo[1].uPalBase = 0x00;
		pBGInfo[0].Priority  =  5;
		pBGInfo[1].Priority  =  4;
		break;

	case 5: // hi-res
		pBGInfo[0].uBitDepth= 4;
		pBGInfo[1].uBitDepth= 2;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].uPalBase = 0x00;
		pBGInfo[1].uPalBase = 0x00;
		pBGInfo[0].Priority  =  5;
		pBGInfo[1].Priority  =  4;
		break;

	case 6: // hi-res + offset-per-tile
		/* Mode 6 uses a single 4bpp BG1 in forced hi-res.  The old
		   8bpp setting over-fetched CHR planes and disagreed with the
		   SNES PPU layout used by MesenCE/Aurora. */
		pBGInfo[0].uBitDepth= 4;
		pBGInfo[1].uBitDepth= 0;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].uPalBase = 0x00;
		pBGInfo[0].Priority  =  5;
		pBGInfo[1].Priority  =  4;
		break;

	case 7:
		pBGInfo[0].uBitDepth= 8;
		pBGInfo[1].uBitDepth= 0;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		pBGInfo[0].uScrollX = 0;
		pBGInfo[0].uScrollY = 0;

		pBGInfo[0].Priority  =
		pBGInfo[1].Priority  =
		pBGInfo[2].Priority  =
		pBGInfo[3].Priority  =  7;

		break;

	default:
		pBGInfo[0].uBitDepth= 0;
		pBGInfo[1].uBitDepth= 0;
		pBGInfo[2].uBitDepth= 0;
		pBGInfo[3].uBitDepth= 0;
		break;
	}
}

void SnesPPURender::DecodeWindows(SNMaskT *pWindow, SNMaskT *pBGWindow, Int32 iLine)
{
    const SnesPPURegsT *pRegs = m_pPPU->GetRegs();

	PROF_ENTER("DecodeWindows");

#if CODE_PLATFORM == CODE_PS2 && SNPPU_WINDOW_MASK_CACHE
	if (iLine >= 0 && iLine < SNPPU_MAXLINE)
	{
		SnesPPUWindowMaskCacheEntryT *pCache =
			&_SnesPPU_WindowMaskCache[iLine];
		const Uint64 uKey0 = _SnesPPUWindowKey0(pRegs);
		const Uint32 uKey1 = (Uint32)pRegs->wobjlog;

		if (pCache->uReady && pCache->uKey0 == uKey0 &&
		    pCache->uKey1 == uKey1)
		{
			/* WindowMask[] is only scratch input to _SetBGMask(); all later
			   rendering consumes BGWindow[], so a hit needs to restore only
			   the six resolved masks (192 bytes). */
			memcpy(pBGWindow, pCache->BGWindow, sizeof(pCache->BGWindow));
#if SNDBG_LOG
			g_DbgWindowMaskCacheHits++;
#endif
			PROF_LEAVE("DecodeWindows");
			return;
		}
#if SNDBG_LOG
		g_DbgWindowMaskCacheMisses++;
#endif
	}
#if SNDBG_LOG
	else
	{
		g_DbgWindowMaskCacheBypasses++;
	}
#endif
#endif

	// create windows & inverted windows
	// confirmed:
	// window range is INCLUSIVE
	//    40->41 is two pixels wide
	//    40->40 is one pixel wide
	//    40->39 is 0 pixels wide
	SNMaskRange(&pWindow[0], pRegs->wh0,  pRegs->wh1, false);
	SNMaskRange(&pWindow[1], pRegs->wh2,  pRegs->wh3, false);
	SNMaskNOT(&pWindow[2], &pWindow[0]);
	SNMaskNOT(&pWindow[3], &pWindow[1]);

	// create windows for each BG Layer & color window
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_BG1],   pWindow, (pRegs->w12sel >> 0) & 0xF, (pRegs->wbglog >> 0) & 3);
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_BG2],   pWindow, (pRegs->w12sel >> 4) & 0xF, (pRegs->wbglog >> 2) & 3);
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_BG3],   pWindow, (pRegs->w34sel >> 0) & 0xF, (pRegs->wbglog >> 4) & 3);
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_BG4],   pWindow, (pRegs->w34sel >> 4) & 0xF, (pRegs->wbglog >> 6) & 3);
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_OBJ],   pWindow, (pRegs->wobjsel>> 0) & 0xF, (pRegs->wobjlog>> 0) & 3);
	_SetBGMask(&pBGWindow[SNPPU_BGWINDOW_COLOR], pWindow, (pRegs->wobjsel>> 4) & 0xF, (pRegs->wobjlog>> 2) & 3);

#if CODE_PLATFORM == CODE_PS2 && SNPPU_WINDOW_MASK_CACHE
	if (iLine >= 0 && iLine < SNPPU_MAXLINE)
	{
		SnesPPUWindowMaskCacheEntryT *pCache =
			&_SnesPPU_WindowMaskCache[iLine];
		pCache->uKey0 = _SnesPPUWindowKey0(pRegs);
		pCache->uKey1 = (Uint32)pRegs->wobjlog;
		memcpy(pCache->BGWindow, pBGWindow, sizeof(pCache->BGWindow));
		pCache->uReady = TRUE;
	}
#endif

	PROF_LEAVE("DecodeWindows");
}
