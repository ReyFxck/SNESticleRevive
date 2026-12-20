/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises mode7 test behavior in the pputest regression suite.
 */

#include <cstdio>
#include <cstring>

#include "types.h"
#include "snppumode7.h"

static int g_Failures;

static void Check(const char *pName, Int32 nGot, Int32 nExpected)
{
	if (nGot != nExpected)
	{
		std::printf("FAIL %s: %d != %d\n", pName, nGot, nExpected);
		g_Failures++;
	}
}

static Int32 ReferenceSign13(Uint16 uValue)
{
	Int32 nValue = uValue & 0x1FFF;
	return nValue >= 0x1000 ? nValue - 0x2000 : nValue;
}

static Int32 ReferenceClip(Int32 nValue)
{
	return (nValue & 0x2000) ? (nValue | ~0x03FF) : (nValue & 0x03FF);
}

static SnesPPUMode7LineT ReferenceLine(
	Uint16 uHOffset, Uint16 uVOffset, Uint16 uCenterX, Uint16 uCenterY,
	Int16 nA, Int16 nB, Int16 nC, Int16 nD, Uint8 uSelect, Int32 iLine)
{
	SnesPPUMode7LineT Result;
	Int32 nH = ReferenceSign13(uHOffset);
	Int32 nV = ReferenceSign13(uVOffset);
	Int32 nX = ReferenceSign13(uCenterX);
	Int32 nY = ReferenceSign13(uCenterY);
	Int32 nRealY = (uSelect & 2) ? 255 - iLine : iLine;

	Result.x =
		((nA * ReferenceClip(nH - nX)) & ~63) +
		((nB * nRealY) & ~63) +
		((nB * ReferenceClip(nV - nY)) & ~63) + nX * 256;
	Result.y =
		((nC * ReferenceClip(nH - nX)) & ~63) +
		((nD * nRealY) & ~63) +
		((nD * ReferenceClip(nV - nY)) & ~63) + nY * 256;
	Result.dx = nA;
	Result.dy = nC;

	if (uSelect & 1)
	{
		Result.x += Result.dx * 255;
		Result.y += Result.dy * 255;
		Result.dx = -Result.dx;
		Result.dy = -Result.dy;
	}
	return Result;
}

static Uint32 NextRandom(Uint32 *pState)
{
	Uint32 x = *pState;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*pState = x;
	return x;
}

static void ReferenceFetchRepeat(Uint8 *pLine, Int32 nPixels,
	const Uint8 *pVram, Int32 x, Int32 y, Int32 dx, Int32 dy)
{
	while (nPixels-- > 0)
	{
		Int32 x2 = (x >> 8) & 0x3FF;
		Int32 y2 = (y >> 8) & 0x3FF;
		Uint32 uTileAddr = (((Uint32)y2 >> 3) << 7) |
		                       ((Uint32)x2 >> 3);
		Uint32 uChrAddr = (Uint32)pVram[uTileAddr * 2] << 6;

		x += dx;
		y += dy;
		uChrAddr += (Uint32)(x2 & 7) + ((Uint32)(y2 & 7) << 3);
		*pLine++ = pVram[uChrAddr * 2 + 1];
	}
}

static void ReferenceFetchClamp(Uint8 *pLine, Int32 nPixels,
	const Uint8 *pVram, Int32 x, Int32 y, Int32 dx, Int32 dy)
{
	while (nPixels-- > 0)
	{
		Int32 x2 = x >> 8;
		Int32 y2 = y >> 8;
		Uint32 uTileAddr = (((Uint32)(y2 >> 3) << 7) |
		                       (Uint32)(x2 >> 3)) & 0x3FFFu;
		Uint32 uChrAddr = pVram[uTileAddr * 2];

		x += dx;
		y += dy;
		if ((x2 | y2) >> 10) uChrAddr = 0;
		uChrAddr = (uChrAddr << 6) + (Uint32)(x2 & 7) +
		           ((Uint32)(y2 & 7) << 3);
		*pLine++ = pVram[uChrAddr * 2 + 1];
	}
}

static void ReferenceFetchBlack(Uint8 *pLine, Int32 nPixels,
	const Uint8 *pVram, Int32 x, Int32 y, Int32 dx, Int32 dy)
{
	while (nPixels-- > 0)
	{
		Int32 x2 = x >> 8;
		Int32 y2 = y >> 8;
		Uint32 uTileAddr = (((Uint32)(y2 >> 3) << 7) |
		                       (Uint32)(x2 >> 3)) & 0x3FFFu;
		Uint32 uChrAddr = (Uint32)pVram[uTileAddr * 2] << 6;

		x += dx;
		y += dy;
		uChrAddr += (Uint32)(x2 & 7) + ((Uint32)(y2 & 7) << 3);
		Uint8 uPixel = pVram[uChrAddr * 2 + 1];
		if ((x2 | y2) >> 10) uPixel = 0;
		*pLine++ = uPixel;
	}
}

static void CheckFetchEquivalence()
{
	static Uint8 Vram[0x20000];
	Uint8 Expected[256];
	Uint8 Got[256];
	Uint32 uRandom = 0x71C4A93Du;
	Int32 i;

	for (i = 0; i < (Int32)sizeof(Vram); i++)
		Vram[i] = (Uint8)NextRandom(&uRandom);

	for (i = 0; i < 10000 && !g_Failures; i++)
	{
		Int32 x = (Int32)(NextRandom(&uRandom) & 0x7FFFFFu) - 0x400000;
		Int32 y = (Int32)(NextRandom(&uRandom) & 0x7FFFFFu) - 0x400000;
		Int32 dx = (Int16)NextRandom(&uRandom);
		Int32 dy = (Int16)NextRandom(&uRandom);
		if ((i & 3) == 0) dy = 0; // horizontal affine rows

		ReferenceFetchRepeat(Expected, 256, Vram, x, y, dx, dy);
		SnesPPUMode7FetchRepeat(Got, 256, Vram, x, y, dx, dy);
		if (std::memcmp(Expected, Got, sizeof(Got)) != 0)
		{
			std::printf("FAIL repeat fetch at vector %d\n", i);
			g_Failures++;
			break;
		}

		ReferenceFetchClamp(Expected, 256, Vram, x, y, dx, dy);
		SnesPPUMode7FetchClamp(Got, 256, Vram, x, y, dx, dy);
		if (std::memcmp(Expected, Got, sizeof(Got)) != 0)
		{
			std::printf("FAIL clamp fetch at vector %d\n", i);
			g_Failures++;
			break;
		}

		ReferenceFetchBlack(Expected, 256, Vram, x, y, dx, dy);
		SnesPPUMode7FetchBlack(Got, 256, Vram, x, y, dx, dy);
		if (std::memcmp(Expected, Got, sizeof(Got)) != 0)
		{
			std::printf("FAIL black fetch at vector %d\n", i);
			g_Failures++;
			break;
		}
	}
}

static void CheckFetchBoundaries()
{
	static Uint8 Vram[0x20000];
	static const Int32 positions[] = {
		-262145, -2049, -1, 0, 2047, 2048, 262143, 262144, 524287
	};
	static const Int32 steps[] = {
		-65536, -32769, -32768, -257, -1, 0, 1, 257, 32768, 32769, 65536
	};
	static const Int32 lengths[] = { -1, 0, 1, 2, 3, 4, 5, 7, 8, 31, 255, 256 };
	typedef void (*FetchT)(Uint8 *, Int32, const Uint8 *, Int32, Int32, Int32, Int32);
	static const FetchT reference[] = {
		ReferenceFetchRepeat, ReferenceFetchClamp, ReferenceFetchBlack
	};
	static const FetchT implementation[] = {
		SnesPPUMode7FetchRepeat, SnesPPUMode7FetchClamp, SnesPPUMode7FetchBlack
	};
	Uint32 random = 0xB07D4A11u;
	for (Uint32 i = 0; i < sizeof(Vram); i++) Vram[i] = (Uint8)NextRandom(&random);
	for (Int32 x : positions)
		for (Int32 y : positions)
			for (Int32 dx : steps)
				for (Int32 length : lengths)
					for (Int32 mode = 0; mode < 3; mode++)
					{
						Uint8 expected[264], got[264];
						std::memset(expected, 0xA5, sizeof(expected));
						std::memset(got, 0xA5, sizeof(got));
						/* Deliberately unaligned destination and unchanged guards.
						   Swap direction to cross both map/tile boundaries. */
						reference[mode](expected + 1, length, Vram, x, y, dx, -dx);
						implementation[mode](got + 1, length, Vram, x, y, dx, -dx);
						if (std::memcmp(expected, got, sizeof(got)))
						{
							std::printf("FAIL boundary fetch mode=%d x/y=%d/%d step=%d length=%d\n",
								mode, x, y, dx, length);
							g_Failures++;
							return;
						}
					}
}

static void CheckRawLineCache()
{
    static SnesPPUMode7CacheT cache;
    static Uint8 vram[0x10000], other[0x10000];
    Uint32 random = 0xA12E701u;
    for (Uint32 i = 0; i < sizeof(vram); ++i)
    {
        vram[i] = (Uint8)NextRandom(&random);
        other[i] = (Uint8)NextRandom(&random);
    }
    Uint8 got[256], expected[256];
    typedef void (*FetchT)(Uint8 *, Int32, const Uint8 *, Int32, Int32, Int32, Int32);
    FetchT refs[] = { ReferenceFetchRepeat, ReferenceFetchRepeat,
                      ReferenceFetchBlack, ReferenceFetchClamp };
    for (Int32 mode = 0; mode < 4; ++mode)
        for (Int32 i = 0; i < 256; ++i)
        {
            SnesPPUMode7LineT line = { (Int32)(NextRandom(&random) & 0x7FFFF) - 0x20000,
                (Int32)(NextRandom(&random) & 0x7FFFF) - 0x20000,
                (Int16)NextRandom(&random), (Int16)NextRandom(&random) };
            for (Int32 pass = 0; pass < 3; ++pass)
            {
                Check("cache admission/hit", cache.Fetch(got, vram, i, line, mode), pass == 2);
                refs[mode](expected, 256, vram, line.x, line.y, line.dx, line.dy);
                Check("cache bytes", memcmp(got, expected, 256), 0);
            }
        }

    const SnesPPUMode7LineT line = {0, 0, 0, 0};
    cache.Fetch(got, vram, 0, line, 0);
    cache.Fetch(got, vram, 0, line, 0);
    // Upper half writes are irrelevant, even at the last physical word.
    cache.Invalidate(0x4000, 0x4000);
    Check("upper-half retained", cache.Fetch(got, vram, 0, line, 0), TRUE);
    // A wrapped range touches the lower half. Change the tilemap and CHR.
    cache.Invalidate(0x7FFF, 2);
    vram[0] = 0;
    vram[1] = 0xC7;
    Check("wrapped range miss", cache.Fetch(got, vram, 0, line, 0), FALSE);
    Check("changed pixel", got[0], 0xC7);
    cache.Fetch(got, vram, 0, line, 0);
    vram[1] = 0x20;
    cache.Invalidate(0, 1);
    Check("CHR write miss", cache.Fetch(got, vram, 0, line, 0), FALSE);
    Check("changed CHR", got[255], 0x20);
    cache.Fetch(got, vram, 0, line, 0);
    Check("different VRAM owner", cache.Fetch(got, other, 0, line, 0), FALSE);
    Check("other owner byte", got[0], other[(Uint32)other[0] * 128 + 1]);
    cache.Fetch(got, other, 0, line, 0);
    cache.generation = 0xFFFFFFFFu;
    cache.Invalidate(0, 0x8000);
    Check("generation wrap", cache.Fetch(got, other, 0, line, 0), FALSE);
}

static void CheckByteGather()
{
	Uint32 random = 5129;
	for (Uint32 bits = 0; bits < 256; ++bits)
		for (Uint32 trial = 0; trial < 256; ++trial)
		{
			Uint64 data = 0;
			for (Uint32 b = 0; b < 8; ++b)
				data |= (Uint64)((NextRandom(&random) & 127u) |
					(((bits >> b) & 1u) << 7)) << (b * 8);
			Check("eight byte MSBs including random low bits",
				SnesPPUMode7ByteHighBits(data), bits);
		}
}

static void CheckOpaqueBits()
{
    Uint32 random=0x1245789u;
    for (Uint32 bits=0;bits<256;++bits)
        for (Uint32 trial=0;trial<256;++trial)
        {
            Uint64 data=0;
            for (Uint32 b=0;b<8;++b)
                if (bits & (1u<<b)) data|=(Uint64)(1+NextRandom(&random)%255)<<(b*8);
            Check("opaque mask",SnesPPUMode7OpaqueBits(data),bits);
        }
}

int main()
{
	CheckByteGather();
    CheckOpaqueBits();
	Uint32 uRandom = 0x4D374B91u;
	Int32 i;

	Check("sign13 max", SnesPPUMode7Sign13(0x0FFF), 4095);
	Check("sign13 min", SnesPPUMode7Sign13(0x1000), -4096);
	Check("clip positive", SnesPPUMode7Clip(0x1234), 0x234);
	Check("clip negative", SnesPPUMode7Clip(0x2001), -1023);
	CheckFetchEquivalence();
	CheckFetchBoundaries();
	CheckRawLineCache();

	for (i = 0; i < 1000000 && !g_Failures; i++)
	{
		Uint16 uH = (Uint16)NextRandom(&uRandom);
		Uint16 uV = (Uint16)NextRandom(&uRandom);
		Uint16 uX = (Uint16)NextRandom(&uRandom);
		Uint16 uY = (Uint16)NextRandom(&uRandom);
		Int16 nA = (Int16)NextRandom(&uRandom);
		Int16 nB = (Int16)NextRandom(&uRandom);
		Int16 nC = (Int16)NextRandom(&uRandom);
		Int16 nD = (Int16)NextRandom(&uRandom);
		Uint8 uSelect = (Uint8)NextRandom(&uRandom);
		Int32 iLine = (Int32)(NextRandom(&uRandom) % 240);
		SnesPPUMode7LineT Got = SnesPPUMode7MakeLine(
			uH, uV, uX, uY, nA, nB, nC, nD, uSelect, iLine);
		SnesPPUMode7LineT Expected = ReferenceLine(
			uH, uV, uX, uY, nA, nB, nC, nD, uSelect, iLine);

		if (Got.x != Expected.x || Got.y != Expected.y ||
			Got.dx != Expected.dx || Got.dy != Expected.dy)
		{
			std::printf("FAIL randomized Mode 7 transform at vector %d\n", i);
			g_Failures++;
		}
	}

	std::puts(g_Failures ? "FAIL" : "PASS");
	return g_Failures ? 1 : 0;
}
