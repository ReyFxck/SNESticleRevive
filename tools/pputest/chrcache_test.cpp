/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises chrcache test behavior in the pputest regression suite.
 */

#include <cstdio>
#include <cstring>

#include "types.h"
#include "snppuchrcache.h"

static int g_Failures;
static SnesPPUChrCacheT g_Cache;

static void Check(const char *pName, Uint64 uGot, Uint64 uExpected)
{
	if (uGot != uExpected)
	{
		std::printf("FAIL %s: %llX != %llX\n", pName,
			(unsigned long long)uGot, (unsigned long long)uExpected);
		g_Failures++;
	}
}

static void CheckRanges()
{
    Uint32 rng = 0x3286fed;
    auto next = [&]() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
    static Uint8 expected4[SNPPU_CHR4_TILE_COUNT];
#if SNPPU_BG_CHR_CACHE
    static Uint8 expected2[SNPPU_CHR2_TILE_COUNT];
    static Uint8 expected8[SNPPU_CHR8_TILE_COUNT];
#endif
    for (unsigned pass = 0; pass < 4096; ++pass)
    {
        const Uint32 start = next() & 0xffff;
        const Uint32 n = pass < 2048 ? pass % 33 : next() & 0x7fff;
        for (auto &v : g_Cache.uValid4) v = (Uint8)next();
        memcpy(expected4, g_Cache.uValid4, sizeof(expected4));
#if SNPPU_BG_CHR_CACHE
        for (auto &v : g_Cache.uValid2) v = (Uint8)next();
        memcpy(expected2, g_Cache.uValid2, sizeof(expected2));
        for (auto &v : g_Cache.uValid8) v = (Uint8)next();
        memcpy(expected8, g_Cache.uValid8, sizeof(expected8));
#endif
        for (Uint32 i = 0; i < n; ++i)
        {
            const Uint32 address = (start + i) & 0x7fff;
            const Uint8 mask = (Uint8)~(1u << (address & 7));
            expected4[address >> 4] &= mask;
#if SNPPU_BG_CHR_CACHE
            expected2[address >> 3] &= mask;
            expected8[address >> 5] &= mask;
#endif
        }
        SnesPPUChrCacheInvalidateRange(&g_Cache, start, n);
        Check("4bpp exact range", memcmp(expected4,g_Cache.uValid4,sizeof(expected4)) == 0, TRUE);
#if SNPPU_BG_CHR_CACHE
        Check("2bpp exact range", memcmp(expected2,g_Cache.uValid2,sizeof(expected2)) == 0, TRUE);
        Check("8bpp exact range", memcmp(expected8,g_Cache.uValid8,sizeof(expected8)) == 0, TRUE);
#endif
    }
    puts("CHR invalidation: 4096 exact row-mask ranges");
}

int main()
{
	Uint64 uData = 0;
	Uint32 uOpaque = 0;
	Uint32 nInvalidated;
	Uint32 nInvalidated2 = 0;
	Uint32 nInvalidated4 = 0;

	std::memset(&g_Cache, 0, sizeof(g_Cache));
#if SNPPU_BG_CHR_CACHE
	Check("shared CHR cache bytes", sizeof(g_Cache), 448512 + SNPPU_CHR8_CACHE_BYTES);
#else
	Check("OBJ-only CHR cache bytes", sizeof(g_Cache), 149504);
#endif
	Check("4bpp cold miss", SnesPPUChrCacheLookup4(&g_Cache,
		0x2345, FALSE, &uData, &uOpaque), FALSE);

	/* A entrada OBJ guarda indices crus; paleta nao faz parte da chave. */
	SnesPPUChrCacheStore4(&g_Cache, 0x2345,
		0x0F0E0D0C0B0A0908ULL, 0x96);
	Check("4bpp OBJ hit", SnesPPUChrCacheLookup4(&g_Cache,
		0x2345, FALSE, &uData, &uOpaque), TRUE);
	Check("4bpp data", uData, 0x0F0E0D0C0B0A0908ULL);
	Check("4bpp hflip hit", SnesPPUChrCacheLookup4(&g_Cache,
		0x2345, TRUE, &uData, &uOpaque), TRUE);
	Check("4bpp hflip data", uData, 0x08090A0B0C0D0E0FULL);
	Check("4bpp hflip opaque", uOpaque, 0x69);

    // Transparent replacement must hide any old payload even on HFLIP,
    // and a later non-transparent replacement must restore the new data.
    SnesPPUChrCacheStore4(&g_Cache, 0x2345, 0, 0);
    Check("4bpp blank hit", SnesPPUChrCacheLookup4(&g_Cache,
        0x2345, TRUE, &uData, &uOpaque), TRUE);
    Check("4bpp blank data", uData, 0);
    Check("4bpp blank mask", uOpaque, 0);
    SnesPPUChrCacheStore4(&g_Cache, 0x2345, 0x1234, 0x03);
    Check("4bpp restored hit", SnesPPUChrCacheLookup4(&g_Cache,
        0x2345, FALSE, &uData, &uOpaque), TRUE);
    Check("4bpp restored data", uData, 0x1234);
#if SNPPU_BG_CHR_CACHE
    SnesPPUChrCacheStore2(&g_Cache, 0x1234, 0x030201, 7);
    SnesPPUChrCacheStore2(&g_Cache, 0x1234, 0, 0);
    Check("2bpp blank hit", SnesPPUChrCacheLookup2(&g_Cache,
        0x1234, TRUE, &uData, &uOpaque), TRUE);
    Check("2bpp blank data", uData, 0);
    Check("2bpp blank mask", uOpaque, 0);
    SnesPPUChrCacheStore2(&g_Cache, 0x1234, 0x0301, 3);
    Check("2bpp restored hit", SnesPPUChrCacheLookup2(&g_Cache,
        0x1234, FALSE, &uData, &uOpaque), TRUE);
    Check("2bpp restored data", uData, 0x0301);
#endif

	/* Uma palavra tocada invalida so o tile OBJ fisico correspondente. */
	SnesPPUChrCacheStore4(&g_Cache, 0x3451, 0x22, 2);
	SnesPPUChrCacheStore4(&g_Cache, 0x3457, 0x44, 4);
	SnesPPUChrCacheStore4(&g_Cache, 0x3461, 0x33, 3);
	nInvalidated = SnesPPUChrCacheInvalidateRange(&g_Cache, 0x3457, 1);
	Check("single write invalidated tiles", nInvalidated, 1);
	Check("single write clears 4bpp", SnesPPUChrCacheLookup4(&g_Cache,
		0x3457, FALSE, &uData, &uOpaque), FALSE);
	Check("single write keeps other row", SnesPPUChrCacheLookup4(&g_Cache,
		0x3451, FALSE, &uData, &uOpaque), TRUE);
	Check("single write keeps neighbor", SnesPPUChrCacheLookup4(&g_Cache,
		0x3461, FALSE, &uData, &uOpaque), TRUE);

	/* O burst pode cruzar $7FFF->$0000; os dois lados devem ser limpos. */
	SnesPPUChrCacheStore4(&g_Cache, 0x7FFF, 0x55, 5);
	SnesPPUChrCacheStore4(&g_Cache, 0x0000, 0x77, 7);
	nInvalidated = SnesPPUChrCacheInvalidateRange(&g_Cache, 0x7FFF, 2);
	Check("wrap invalidated tiles", nInvalidated, 2);
	Check("wrap clears high 4bpp", SnesPPUChrCacheLookup4(&g_Cache,
		0x7FFF, FALSE, &uData, &uOpaque), FALSE);
	Check("wrap clears low 4bpp", SnesPPUChrCacheLookup4(&g_Cache,
		0x0000, FALSE, &uData, &uOpaque), FALSE);

	/* Full VRAM invalidation reports each physical table independently. */
#if SNPPU_BG_CHR_CACHE
	SnesPPUChrCacheStore2(&g_Cache, 0x1111, 0x88, 8);
#endif
	SnesPPUChrCacheStore4(&g_Cache, 0x2222, 0x99, 9);
	nInvalidated = SnesPPUChrCacheInvalidateRangeDetailed(&g_Cache, 0,
		0x8000, &nInvalidated2, &nInvalidated4);
#if SNPPU_BG_CHR_CACHE
	Check("full clear slot coverage", nInvalidated,
		SNPPU_CHR2_TILE_COUNT + SNPPU_CHR4_TILE_COUNT + SNPPU_CHR8_TILE_COUNT);
	Check("full clear 2bpp count", nInvalidated2, SNPPU_CHR2_TILE_COUNT);
	Check("full clear 4bpp count", nInvalidated4, SNPPU_CHR4_TILE_COUNT);
	Check("full clear 2bpp", SnesPPUChrCacheLookup2(&g_Cache,
		0x1111, FALSE, &uData, &uOpaque), FALSE);
#else
	Check("OBJ-only full clear slot coverage", nInvalidated,
		SNPPU_CHR4_TILE_COUNT);
	Check("OBJ-only has no 2bpp invalidations", nInvalidated2, 0);
	Check("OBJ-only full clear 4bpp count", nInvalidated4,
		SNPPU_CHR4_TILE_COUNT);
#endif
	Check("full clear 4bpp", SnesPPUChrCacheLookup4(&g_Cache,
		0x2222, FALSE, &uData, &uOpaque), FALSE);

	#if SNPPU_BG_CHR_CACHE
    for(unsigned plane=0; plane<4; ++plane) {
        SnesPPUChrCacheStore8(&g_Cache,0x2003,0x0807060504030201ULL,0x96);
        SnesPPUChrCacheStore8(&g_Cache,0x2004,0x22,0x02);
        Check("8bpp flip hit",SnesPPUChrCacheLookup8(&g_Cache,0x2003,TRUE,&uData,&uOpaque),TRUE);
        Check("8bpp flip pixels",uData,0x0102030405060708ULL);
        Check("8bpp flip mask",uOpaque,0x69);
        SnesPPUChrCacheInvalidateRange(&g_Cache,0x2003+8*plane,1);
        Check("8bpp each plane invalidates row",SnesPPUChrCacheLookup8(&g_Cache,0x2003,FALSE,&uData,&uOpaque),FALSE);
        Check("8bpp unrelated row stays",SnesPPUChrCacheLookup8(&g_Cache,0x2004,FALSE,&uData,&uOpaque),TRUE);
    }
#endif
    CheckRanges();
	std::puts(g_Failures ? "FAIL" : "PASS");
	return g_Failures ? 1 : 0;
}
