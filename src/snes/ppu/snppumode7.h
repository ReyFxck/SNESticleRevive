/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppumode7 interface for SNES picture processing.
 */

#ifndef _SNPPUMODE7_H
#define _SNPPUMODE7_H

#include "types.h"
#include <string.h>

/*
 * Coordenadas 24.8 usadas pelo Mode 7 para o primeiro pixel da linha.
 *
 * O PPU nao faz uma multiplicacao matricial comum: cada produto perde os
 * seis bits inferiores antes da soma.  Jogos que alimentam A/B/C/D por HDMA,
 * como Pilotwings, dependem desse arredondamento em todas as scanlines.
 */
struct SnesPPUMode7LineT
{
	Int32 x;
	Int32 y;
	Int32 dx;
	Int32 dy;
};

_INLINE Int32 SnesPPUMode7Sign13(Uint16 uValue)
{
	Int32 nValue = (Int32)(uValue & 0x1FFFu);
	return (nValue & 0x1000) ? nValue - 0x2000 : nValue;
}

/* Reproduz o recorte interno de 10 bits do PPU, inclusive o bit de sinal. */
_INLINE Int32 SnesPPUMode7Clip(Int32 nValue)
{
	Int32 nLow = nValue & 0x03FF;
	return (nValue & 0x2000) ? nLow - 0x0400 : nLow;
}

_INLINE Int32 SnesPPUMode7Product(Int32 nLeft, Int32 nRight)
{
	return (nLeft * nRight) & ~63;
}

_INLINE SnesPPUMode7LineT SnesPPUMode7MakeLine(
	Uint16 uHOffset, Uint16 uVOffset,
	Uint16 uCenterX, Uint16 uCenterY,
	Int16 nA, Int16 nB, Int16 nC, Int16 nD,
	Uint8 uMode7Select, Int32 iLine)
{
	SnesPPUMode7LineT Line;
	Int32 nHOffset = SnesPPUMode7Sign13(uHOffset);
	Int32 nVOffset = SnesPPUMode7Sign13(uVOffset);
	Int32 nCenterX = SnesPPUMode7Sign13(uCenterX);
	Int32 nCenterY = SnesPPUMode7Sign13(uCenterY);
	Int32 nRealY = (uMode7Select & 0x02) ? 255 - iLine : iLine;

	Line.x =
		SnesPPUMode7Product((Int32)nA,
			SnesPPUMode7Clip(nHOffset - nCenterX)) +
		SnesPPUMode7Product((Int32)nB, nRealY) +
		SnesPPUMode7Product((Int32)nB,
			SnesPPUMode7Clip(nVOffset - nCenterY)) +
		nCenterX * 256;

	Line.y =
		SnesPPUMode7Product((Int32)nC,
			SnesPPUMode7Clip(nHOffset - nCenterX)) +
		SnesPPUMode7Product((Int32)nD, nRealY) +
		SnesPPUMode7Product((Int32)nD,
			SnesPPUMode7Clip(nVOffset - nCenterY)) +
		nCenterY * 256;

	Line.dx = (Int32)nA;
	Line.dy = (Int32)nC;

	if (uMode7Select & 0x01)
	{
		/* Comeca no pixel 255 e caminha para tras. */
		Line.x += Line.dx * 255;
		Line.y += Line.dy * 255;
		Line.dx = -Line.dx;
		Line.dy = -Line.dy;
	}

	return Line;
}

/*
 * Busca escalar dos pixels do Mode 7.
 *
 * A VRAM nao pode mudar enquanto RenderLine() produz uma scanline. Portanto,
 * pixels consecutivos que caem no mesmo tile 8x8 podem reutilizar o byte do
 * tilemap sem alterar o resultado emulado. As variantes clamp/black tambem
 * evitam leituras cujo valor o PPU descartaria por estar fora de 0..1023.
 */
_INLINE Uint32 SnesPPUMode7TileByteAddress(Int32 x, Int32 y)
{
	return (((Uint32)y >> 3) & 0x7F00u) |
	       (((Uint32)x >> 10) & 0xFEu);
}

_INLINE Uint32 SnesPPUMode7PixelByteOffset(Int32 x, Int32 y)
{
	return (((Uint32)x >> 7) & 0x0Eu) |
	       (((Uint32)y >> 4) & 0x70u) | 1u;
}

_INLINE Uint8 SnesPPUMode7ByteHighBits(Uint64 uData)
{
	Uint32 lo = (Uint32)uData & 0x80808080u;
	Uint32 hi = (Uint32)(uData >> 32) & 0x80808080u;
	return (Uint8)(((lo * 0x00204081u) >> 28) |
		(((hi * 0x00204081u) >> 28) << 4));
}

_INLINE Uint8 SnesPPUMode7RepeatPixel(const Uint8 *pVram,
	Uint32 uTileAddr, Int32 x, Int32 y,
	Uint32 &uLastTileAddr, Uint32 &uChrBase)
{
	if (uTileAddr != uLastTileAddr)
	{
		uChrBase = (Uint32)pVram[uTileAddr] << 7;
		uLastTileAddr = uTileAddr;
	}
	return pVram[uChrBase | SnesPPUMode7PixelByteOffset(x, y)];
}

/* 0=mixed/unknown, 1=inside, 2=outside one edge. Guard endpoint arithmetic. */
_INLINE Int32 SnesPPUMode7LineBounds(Int32 n, Int32 x, Int32 y, Int32 dx, Int32 dy)
{
    if (n <= 0 || n > 256 || (Uint32)dx + 32768u > 65536u ||
        (Uint32)dy + 32768u > 65536u ||
        (Uint32)x + 0x20000000u >= 0x40000000u ||
        (Uint32)y + 0x20000000u >= 0x40000000u) return 0;
    const Int32 ex = x + dx * (n - 1), ey = y + dy * (n - 1);
    if (((Uint32)x | (Uint32)y | (Uint32)ex | (Uint32)ey) < 0x40000u) return 1;
    if ((x < 0 && ex < 0) || (y < 0 && ey < 0) ||
        (x >= 0x40000 && ex >= 0x40000) || (y >= 0x40000 && ey >= 0x40000)) return 2;
    return 0;
}

/* Exact nonzero mask, with no carries across byte boundaries. */
_INLINE Uint8 SnesPPUMode7OpaqueBits(Uint64 data)
{
    const Uint64 low = 0x7F7F7F7F7F7F7F7Full;
    return SnesPPUMode7ByteHighBits(((data & low) + low) | data);
}

_INLINE void SnesPPUMode7Fill(Uint8 *pLine, Uint8 value, Int32 nPixels)
{
    /* Also usable by the freestanding R5900 differential test. */
    while (nPixels-- > 0) *pLine++ = value;
}

_INLINE Uint8 SnesPPUMode7WidePixel(const Uint8 *pVram, Uint64 xy)
{
    const Uint32 tile=((xy >> 35)&0x7F00u)|((xy >> 10)&0xFEu);
    const Uint32 chr=(Uint32)pVram[tile]<<7;
    return pVram[chr|((xy >> 7)&0x0Eu)|((xy >> 36)&0x70u)|1u];
}
_INLINE void SnesPPUMode7FetchRepeat(
	Uint8 *pLine, Int32 nPixels, const Uint8 *pVram,
	Int32 x, Int32 y, Int32 dx, Int32 dy)
{
    if (nPixels <= 0) return;
    if (dx == 0 && dy == 0)
    {
        const Uint32 base = (Uint32)pVram[SnesPPUMode7TileByteAddress(x, y)] << 7;
        SnesPPUMode7Fill(pLine, pVram[base | SnesPPUMode7PixelByteOffset(x, y)], nPixels);
        return;
    }
    /* A horizontal affine row has constant map row and character row.
       Hoist both out of the pixel loop; no change to transform rounding,
       wrapping, transparency or tile ownership. Use unsigned induction
       because only the low wrap bits of x are observed. */
    if (dy == 0)
    {
        const Uint8 *map = pVram + (((Uint32)y >> 3) & 0x7F00u);
        const Uint8 *chr = pVram + ((((Uint32)y >> 4) & 0x70u) | 1u);
        Uint32 ux = (Uint32)x, last = 0xFFFFFFFFu, base = 0;
        while (nPixels-- > 0)
        {
            const Uint32 col = (ux >> 10) & 0xFEu;
            if (col != last) { base = (Uint32)map[col] << 7; last = col; }
            *pLine++ = chr[base | ((ux >> 7) & 0x0Eu)];
            ux += (Uint32)dx;
        }
        return;
    }
    // At least one axis advances by a complete tile at each dot.
    // In the 16-bit affine matrix range consecutive pixels cannot
    // return to the same wrapped tile. Skip tile-ID comparisons.
    if (nPixels <= 256 && (Uint32)dx + 32768u <= 65536u &&
        (Uint32)dy + 32768u <= 65536u &&
        (dx >= 2048 || dx <= -2048 || dy >= 2048 || dy <= -2048) &&
        (Uint32)x + 0x20000000u < 0x40000000u)
    {
        Uint64 xy = ((Uint64)(Uint32)y << 32) | ((Uint32)x + 0x40000000u);
        Uint64 step = ((Uint64)(Uint32)(dy - (dx < 0)) << 32) | (Uint32)dx;
        while (nPixels >= 4) {
#if defined(__GNUC__)
            __asm__ __volatile__("" : "+r"(xy));
#endif
            const Uint64 p1=xy+step,p2=p1+step,p3=p2+step;
            pLine[0]=SnesPPUMode7WidePixel(pVram,xy);
            pLine[1]=SnesPPUMode7WidePixel(pVram,p1);
            pLine[2]=SnesPPUMode7WidePixel(pVram,p2);
            pLine[3]=SnesPPUMode7WidePixel(pVram,p3);
            xy=p3+step; pLine+=4; nPixels-=4;
        }
        while (nPixels-- > 0) {
            *pLine++=SnesPPUMode7WidePixel(pVram,xy);
            xy+=step;
        }
        return;
    }
	Uint32 uLastTileAddr = 0xFFFFFFFFu;
	Uint32 uChrBase = 0;

	/* Pack x/y into one 64-bit accumulator. Bias x by a multiple of the
	   1024-pixel wrap period, then compensate the low-word carry of a
	   negative dx in the high-word increment. The guard leaves ample
	   headroom for all 256 signed-16-bit steps; no cross-word overflow can
	   change y. Endpoint equality still proves a shared tile for four dots.
	   Unusual caller ranges retain the scalar path below. */
	if ((Uint32)dx + 32768u <= 65536u && (Uint32)dy + 32768u <= 65536u &&
	    nPixels <= 256 && (Uint32)x + 0x20000000u < 0x40000000u)
	{
		Uint64 xy = ((Uint64)(Uint32)y << 32) | ((Uint32)x + 0x40000000u);
		Uint64 step = ((Uint64)(Uint32)(dy - (dx < 0)) << 32) | (Uint32)dx;
		while (nPixels >= 4)
		{
#if defined(__GNUC__)
			/* Prevent GCC from replacing the induction with __muldi3 on
			   R5900, which has native 64-bit add but no DMULT instruction. */
			__asm__ __volatile__("" : "+r"(xy));
#endif
			Uint64 p1 = xy + step, p2 = p1 + step, p3 = p2 + step;
			Uint32 first = ((xy >> 35) & 0x7F00u) | ((xy >> 10) & 0xFEu);
			Uint32 last = ((p3 >> 35) & 0x7F00u) | ((p3 >> 10) & 0xFEu);
			if (first == last)
			{
				if (first != uLastTileAddr)
				{
					uChrBase = (Uint32)pVram[first] << 7;
					uLastTileAddr = first;
				}
				pLine[0] = pVram[uChrBase | ((xy >> 7) & 0x0Eu) | ((xy >> 36) & 0x70u) | 1u];
				pLine[1] = pVram[uChrBase | ((p1 >> 7) & 0x0Eu) | ((p1 >> 36) & 0x70u) | 1u];
				pLine[2] = pVram[uChrBase | ((p2 >> 7) & 0x0Eu) | ((p2 >> 36) & 0x70u) | 1u];
				pLine[3] = pVram[uChrBase | ((p3 >> 7) & 0x0Eu) | ((p3 >> 36) & 0x70u) | 1u];
			}
			else
			{
				Uint32 tile0 = ((xy >> 35) & 0x7F00u) | ((xy >> 10) & 0xFEu);
				if (tile0 != uLastTileAddr)
				{
					uChrBase = (Uint32)pVram[tile0] << 7;
					uLastTileAddr = tile0;
				}
				pLine[0] = pVram[uChrBase | ((xy >> 7) & 0x0Eu) | ((xy >> 36) & 0x70u) | 1u];
				Uint32 tile1 = ((p1 >> 35) & 0x7F00u) | ((p1 >> 10) & 0xFEu);
				if (tile1 != uLastTileAddr)
				{
					uChrBase = (Uint32)pVram[tile1] << 7;
					uLastTileAddr = tile1;
				}
				pLine[1] = pVram[uChrBase | ((p1 >> 7) & 0x0Eu) | ((p1 >> 36) & 0x70u) | 1u];
				Uint32 tile2 = ((p2 >> 35) & 0x7F00u) | ((p2 >> 10) & 0xFEu);
				if (tile2 != uLastTileAddr)
				{
					uChrBase = (Uint32)pVram[tile2] << 7;
					uLastTileAddr = tile2;
				}
				pLine[2] = pVram[uChrBase | ((p2 >> 7) & 0x0Eu) | ((p2 >> 36) & 0x70u) | 1u];
				Uint32 tile3 = ((p3 >> 35) & 0x7F00u) | ((p3 >> 10) & 0xFEu);
				if (tile3 != uLastTileAddr)
				{
					uChrBase = (Uint32)pVram[tile3] << 7;
					uLastTileAddr = tile3;
				}
				pLine[3] = pVram[uChrBase | ((p3 >> 7) & 0x0Eu) | ((p3 >> 36) & 0x70u) | 1u];

			}
			xy = p3 + step;
			pLine += 4;
			nPixels -= 4;
		}
		x = (Int32)((Uint32)xy - 0x40000000u);
		y = (Int32)(xy >> 32);
	}

	while (nPixels-- > 0)
	{
		/* Select byte-address fields directly from the 24.8 coordinates.
		   Map bytes are even; CHR bytes are odd. The fields do not overlap,
		   so OR replaces the pixel/tile shifts and additions without changing
		   wrapping, fractional bits or the PPU's transform rounding. */
		*pLine++ = SnesPPUMode7RepeatPixel(pVram,
			SnesPPUMode7TileByteAddress(x, y), x, y,
			uLastTileAddr, uChrBase);
		x += dx;
		y += dy;
	}
}

_INLINE void SnesPPUMode7FetchClamp(
	Uint8 *pLine, Int32 nPixels, const Uint8 *pVram,
	Int32 x, Int32 y, Int32 dx, Int32 dy)
{
    if (nPixels <= 0) return;
    const Int32 bounds = SnesPPUMode7LineBounds(nPixels, x, y, dx, dy);
    if (bounds == 1)
    {
        SnesPPUMode7FetchRepeat(pLine, nPixels, pVram, x, y, dx, dy);
        return;
    }
    if (bounds == 2)
    {
        while (nPixels-- > 0)
        {
            *pLine++ = pVram[SnesPPUMode7PixelByteOffset(x, y)];
            x += dx; y += dy;
        }
        return;
    }
	Uint32 uLastTileAddr = 0xFFFFFFFFu;
	Uint32 uChrBase = 0;
	while (nPixels-- > 0)
	{
		/* 24.8 coordinates: a single unsigned test covers both axes,
		   including negative positions. Reuse the repeat-mode byte fields. */
		if (((Uint32)x | (Uint32)y) >= 0x40000u)
			*pLine++ = pVram[SnesPPUMode7PixelByteOffset(x, y)];
		else
			*pLine++ = SnesPPUMode7RepeatPixel(pVram,
				SnesPPUMode7TileByteAddress(x, y), x, y,
				uLastTileAddr, uChrBase);
		x += dx;
		y += dy;
	}
}

_INLINE void SnesPPUMode7FetchBlack(
	Uint8 *pLine, Int32 nPixels, const Uint8 *pVram,
	Int32 x, Int32 y, Int32 dx, Int32 dy)
{
    if (nPixels <= 0) return;
    const Int32 bounds = SnesPPUMode7LineBounds(nPixels, x, y, dx, dy);
    if (bounds == 1)
    {
        SnesPPUMode7FetchRepeat(pLine, nPixels, pVram, x, y, dx, dy);
        return;
    }
    if (bounds == 2) { SnesPPUMode7Fill(pLine, 0, nPixels); return; }
	Uint32 uLastTileAddr = 0xFFFFFFFFu;
	Uint32 uChrBase = 0;
	while (nPixels-- > 0)
	{
		if (((Uint32)x | (Uint32)y) >= 0x40000u)
			*pLine++ = 0;
		else
			*pLine++ = SnesPPUMode7RepeatPixel(pVram,
				SnesPPUMode7TileByteAddress(x, y), x, y,
				uLastTileAddr, uChrBase);
		x += dx;
		y += dy;
	}
}

/* Raw indexed pixels, before mosaic/EXTBG, palette, windows or blending.
 * Admission requires two identical consecutive requests for the same screen
 * line: moving affine scenes do not pay for copying a cache entry on misses.
 * All Mode 7 map/CHR byte addresses are below 0x8000 (0x4000 VRAM words).
 * Writes in the upper half alone therefore cannot change these pixels. */
struct SnesPPUMode7CacheT
{
    struct Entry
    {
        SnesPPUMode7LineT line;
        Uint32 generation;
        Uint8 mode, ready;
        Uint8 pixels[256] _ALIGN(16);
    };
    Entry entries[256] = {};
    Uint32 generation = 0; // first owner/reset assigns a nonzero generation
    const Uint8 *owner = NULL;

    void Invalidate(Uint32 word, Uint32 count)
    {
        if (!count) return;
        word &= 0x7FFFu;
        if (word >= 0x4000u && count <= 0x8000u - word) return;
        if (++generation == 0)
        {
            memset(entries, 0, sizeof(entries));
            generation = 1;
        }
    }

    // Returns true on a hit; otherwise produces exactly the ordinary fetch.
    Bool Fetch(Uint8 *out, const Uint8 *vram, Int32 screenLine,
        const SnesPPUMode7LineT &line, Uint8 mode)
    {
        if (owner != vram)
        {
            Invalidate(0, 0x8000);
            owner = vram;
        }
        Entry &entry = entries[(Uint32)screenLine & 255u];
        const Bool same = entry.generation == generation && entry.mode == mode &&
            entry.line.x == line.x && entry.line.y == line.y &&
            entry.line.dx == line.dx && entry.line.dy == line.dy;
        if (same && entry.ready)
        {
            memcpy(out, entry.pixels, 256);
            return TRUE;
        }

        switch (mode)
        {
        case 0: case 1:
            SnesPPUMode7FetchRepeat(out, 256, vram, line.x, line.y, line.dx, line.dy);
            break;
        case 3:
            SnesPPUMode7FetchClamp(out, 256, vram, line.x, line.y, line.dx, line.dy);
            break;
        default:
            SnesPPUMode7FetchBlack(out, 256, vram, line.x, line.y, line.dx, line.dy);
            break;
        }
        if (same)
        {
            memcpy(entry.pixels, out, 256);
            entry.ready = 1;
        }
        else
        {
            entry.line = line;
            entry.generation = generation;
            entry.mode = mode;
            entry.ready = 0;
        }
        return FALSE;
    }
};

#endif
