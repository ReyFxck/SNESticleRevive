#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "snppuvramstamp.h"

static int failures;
static void Check(bool ok, const char *label)
{
	if (!ok) { std::printf("FAIL %s\n", label); ++failures; }
}

static void CheckFetchCoverage()
{
	/* Enumerate actual tilemap/CHR addresses independently of the page-stamp
	   implementation, including the +17 normal 16x16 quadrant and VRAM wrap. */
	for (Uint32 mode : { 0u, 1u, 3u, 5u })
		for (Uint32 depth : { 2u, 4u, 8u })
			for (Uint32 size : { 0u, 1u })
				for (Uint32 base : { 0u, 0x1000u, 0x7000u })
				{
					SnesBGInfoT info = {};
					info.uChrAddr = base;
					info.uBitDepth = depth;
					info.uChrSize = size;
					info.uScrAddr = 0x7C00;
					info.uScrSize = 3;
					bool used[0x8000] = {};
					for (Uint32 i = 0; i < 4096; ++i)
						used[(info.uScrAddr + i) & 0x7FFF] = true;
					for (Uint32 tile = 0; tile < 1024; ++tile)
						for (Uint32 quadrant : { 0u, 1u, 16u, 17u })
						{
							Uint32 physical = tile + (size ? quadrant : 0u);
							if (mode == 5) physical &= 1023;
							for (Uint32 word = 0; word < depth * 4; ++word)
								used[(base + physical * depth * 4 + word) & 0x7FFF] = true;
						}
					SnesPPUVramStampT stamps;
					for (Uint32 address = 0; address < 0x8000; ++address)
					{
						Uint32 before = stamps.GetBGGeneration(0, mode, &info);
						stamps.Invalidate(address, 1);
						Uint32 after = stamps.GetBGGeneration(0, mode, &info);
						if (used[address] && after == before)
						{
							Check(false, "every fetched VRAM word changes the stamp");
							return;
						}
					}
				}
}

static void CheckFineBGLineDependencies()
{
	SnesBGInfoT info = {};
	info.uScrAddr = 0x5000;
	info.uScrSize = 0;
	info.uChrAddr = 0x0000;
	info.uBitDepth = 4;
	info.uChrSize = 0;
	SnesRenderTileT tiles[33] = {};
	for (Uint32 i = 0; i < 33; ++i)
		tiles[i].uTile = 0;

	SnesPPUVramStampT stamps;
	Uint32 before = stamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u);
	stamps.Invalidate(0x5400, 1);
	Check(before == stamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u),
		"unrelated tilemap row preserves BG line");
	stamps.Invalidate(0x5000, 1);
	Check(before != stamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u),
		"used tilemap block invalidates BG line");

	SnesPPUVramStampT chrStamps;
	before = chrStamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u);
	chrStamps.Invalidate(0x0100, 1);
	Check(before == chrStamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u),
		"unreferenced CHR tile preserves BG line");
	chrStamps.Invalidate(0x0000, 1);
	Check(before != chrStamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u),
		"referenced CHR tile invalidates BG line");

	/* Normal 16x16 Mode 1 can select character +16/+17 without masking the
	   10-bit map number first.  Keep that physical addressing exact. */
	SnesPPUVramStampT largeStamps;
	info.uChrSize = 1;
	for (Uint32 i = 0; i < 33; ++i)
		tiles[i].uTile = 0x400u + 17u;
	before = largeStamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u);
	Uint32 physical = (info.uChrAddr + (0x400u + 17u) * 16u) & 0x7FFFu;
	largeStamps.Invalidate(physical, 1);
	Check(before != largeStamps.GetBGLineGeneration(0, 0u, 1u | ((Uint32)info.uChrSize << 7), 1u, &info, tiles, 33u),
		"Mode 1 large-tile physical CHR address is not prematurely masked");
}

/* Compare the optimized CHR chunk arithmetic against the old per-physical-
   tile formula, with a clean tilemap stamp and arbitrary physical epochs. */
static void CheckFastStampEquivalence()
{
	Uint32 rng = 0x12345678u;
	for (Uint32 mode : { 0u, 1u, 3u, 5u })
		for (Uint32 depth : { 2u, 4u, 8u })
			for (Uint32 size : { 0u, 1u })
				for (Uint32 base : { 0u, 0x1000u, 0x7000u, 0x7FE0u, 0x7FFFu })
				{
					SnesPPUVramStampT stamps;
					SnesBGInfoT info = {};
					info.uBitDepth = depth;
					info.uChrSize = size;
					info.uChrAddr = base;
					info.uScrAddr = 0x4000u;
					SnesRenderTileT tiles[33] = {};
					for (Uint32 run = 0; run < 32; ++run)
					{
						for (Uint32 k = 0; k < 1024; ++k)
						{
							rng = rng * 1664525u + 1013904223u;
							stamps.uChunks32[k] = rng >> 16;
						}
						stamps.uChunks32[0x4000u >> 5] = 0;
						Uint32 expected = 0;
						Uint32 count = (mode == 5 && size) ? 2u : 1u;
						for (Uint32 k = 0; k < 33; ++k)
						{
							rng = rng * 1664525u + 1013904223u;
							tiles[k].uTile = (Uint16)((rng >> 16) % 1041u);
							if (k && (k % 3u == 0)) tiles[k].uTile = tiles[k-1].uTile;
							for (Uint32 j = 0; j < count; ++j)
							{
								Uint32 tile = count == 2 ? ((tiles[k].uTile + j) & 1023u) : tiles[k].uTile;
								Uint32 chunk = ((base + tile * depth * 4u) & 0x7FFFu) >> 5;
								if (stamps.uChunks32[chunk] > expected) expected = stamps.uChunks32[chunk];
							}
						}
						Check(stamps.GetBGLineGenerationSlow(0, 0, 0, mode,
							&info, tiles, 33u, 0, 0) == expected,
							"fast CHR chunk stamp matches reference");
					}
				}
}

static void CheckMemoConfig()
{
	SnesPPUVramStampT stamps;
	SnesBGInfoT info = {};
	info.uScrAddr = 0x5000;
	info.uBitDepth = 4;
	SnesRenderTileT tiles[33] = {};
	stamps.Invalidate(32, 1);
	Uint32 oldStamp = stamps.GetBGLineGeneration(0, 0, 1, 1, &info, tiles, 33);
	info.uChrSize = 1;
	/* Same world-state bits and epoch, but changed tile-size register. */
	for (Uint32 k = 0; k < 33; ++k) tiles[k].uTile = 2;
	Check(stamps.GetBGLineGeneration(0, 0, 0x81, 1, &info, tiles, 33) > oldStamp,
		"tile-size config must reject old dependency memo");
}

static void CheckRegionMemo()
{
    Uint32 rng=0x1badb002u; unsigned cases=0, outside=0;
    for (Uint32 depth : {2u,4u})
    for (Uint32 size : {0u,1u})
    for (Uint32 mapSize=0;mapSize<4;++mapSize)
    for (Uint32 base : {0u,0x3000u,0x7000u}) {
        SnesPPUVramStampT stamps, reference;
        SnesBGInfoT info={}; info.uChrAddr=base; info.uBitDepth=depth;
        info.uChrSize=size; info.uScrAddr=0x7c00u; info.uScrSize=mapSize;
        SnesRenderTileT tiles[33]={};
        for (Uint32 i=0;i<33;++i) { rng=rng*1664525u+1013904223u; tiles[i].uTile=(rng>>16)%(size?1041u:1024u); }
        const Uint32 state=0x041fu, config=1u|(size<<7);
        for (unsigned run=0;run<256;++run) {
            Uint32 oldRegion=stamps.GetBGGeneration(0,1,&info);
            rng=rng*1664525u+1013904223u;
            Uint32 addr=run%4==0 ? ((base+tiles[run%33].uTile*depth*4)&0x7fffu) : (run%4==1 ? 0x7c1fu : ((rng>>16)&0x7fffu));
            stamps.Invalidate(addr,1); reference.Invalidate(addr,1);
            Uint32 expected=reference.GetBGLineGenerationSlow(0,state,config,1,&info,tiles,33,0,0);
            Check(stamps.GetBGLineGeneration(0,state,config,1,&info,tiles,33)==expected,"region memo equals exact walk");
            Check(stamps.GetBGLineGeneration(0,state|(7u<<16)|(7u<<24),config,1,&info,tiles,33)==expected,"fine X/Y dependency stamp");
            if(oldRegion==stamps.GetBGGeneration(0,1,&info)) ++outside;
            ++cases;
        }
    }
    SnesPPUVramStampT stamps; SnesBGInfoT info={}; info.uBitDepth=4; info.uScrAddr=0x5000;
    SnesRenderTileT tiles[33]={}; tiles[32].uTile=4; stamps.Invalidate(64,1);
    Check(stamps.GetBGLineGeneration(0,0,1,1,&info,tiles,1)==0,"one-cell dependency");
    Check(stamps.GetBGLineGeneration(0,0,1,1,&info,tiles,33)==stamps.uEpoch,"tile count rejects old memo");
    // Map writes can change the referenced tiles; a changed region must walk again.
    SnesPPUVramStampT dynamic;
    SnesRenderTileT row[33]={};
    dynamic.Invalidate(64,1);
    Check(dynamic.GetBGLineGeneration(0,0,1,1,&info,row,33)==0,"old tile references");
    dynamic.Invalidate(0x5000,1); row[0].uTile=4;
    Check(dynamic.GetBGLineGeneration(0,0,1,1,&info,row,33)==dynamic.uEpoch,"changed map invalidates memo");
    dynamic.uEpoch=0xffffffffu;
    Check(dynamic.Invalidate(0x7000,1),"region memo wrap");
    Check(dynamic.GetBGLineGeneration(0,0,1,1,&info,row,33)==0,"region memo cleared on epoch wrap");
    std::printf("Region memo: %u exact comparisons, %u writes outside region\n",cases,outside);
}

static void CheckEarlyMemo()
{
    SnesPPUVramStampT stamp;
    SnesBGInfoT info={}; info.uBitDepth=4; info.uScrAddr=0x5000;
    SnesRenderTileT tiles[33]={};
    const Uint32 cfg=1u, state=0x000010u;
    Uint32 value=0xdeadbeefu;
    Check(!stamp.TryBGLineGeneration(0,state,cfg,1,&info,33,value),
          "early probe rejects empty memo");
    const Uint32 expected=stamp.GetBGLineGeneration(0,state,cfg,1,&info,tiles,33);
    Check(stamp.TryBGLineGeneration(0,state|(7u<<16)|(7u<<24),cfg,1,&info,33,value) && value==expected,
          "early probe accepts exact fine scroll dependency");
    Check(!stamp.TryBGLineGeneration(0,state+1,cfg,1,&info,33,value), "early probe rejects map movement");
    Check(!stamp.TryBGLineGeneration(0,state,cfg|0x80,1,&info,33,value), "early probe rejects config changes");
    Check(!stamp.TryBGLineGeneration(0,state,cfg,1,&info,32,value), "early probe rejects tile count");
    stamp.Invalidate(0x7000,1);
    Check(stamp.TryBGLineGeneration(0,state,cfg,1,&info,33,value) && value==expected,
          "early probe accepts outside-region write");
    stamp.Invalidate(0x5000,1);
    Check(!stamp.TryBGLineGeneration(0,state,cfg,1,&info,33,value),
          "early probe must re-fetch after tilemap write");
    tiles[0].uTile=1;
    stamp.GetBGLineGeneration(0,state,cfg,1,&info,tiles,33);
    stamp.Invalidate(16,1);
    Check(!stamp.TryBGLineGeneration(0,state,cfg,1,&info,33,value),
          "early probe must re-fetch after CHR write");
    stamp.GetBGLineGeneration(0,state,cfg,1,&info,tiles,33);
    stamp.uEpoch=0xffffffffu;
    stamp.Invalidate(0x7000,1);
    Check(!stamp.TryBGLineGeneration(0,state,cfg,1,&info,33,value),
          "early probe rejects epoch wrap");
    puts("Early row memo: empty/key/count/region/epoch guards PASS");
}

/* The nominal CHR area of an 8bpp BG covers all VRAM, but a decoded
   line depends on just the tiles that its map actually references. */
static void CheckReferencedPages()
{
    unsigned checks=0;
    for (Uint32 mode : {0u,1u,3u})
    for (Uint32 depth : {2u,4u,8u})
    for (Uint32 large : {0u,1u})
    {
        if (depth==8 && mode!=3) continue;
        SnesPPUVramStampT stamp;
        SnesBGInfoT info={}; info.uBitDepth=depth; info.uScrAddr=0x5000;
        info.uScrSize=3; info.uChrAddr=0x7000; info.uChrSize=large;
        SnesRenderTileT tiles[33]={};
        // Ensure the high tile number and +17 path wrap to physical VRAM,
        // and a 33-cell row crosses both screen pages.
        for (unsigned i=0;i<33;++i)
            tiles[i].uTile=(i&1)?0:(large?1040:1023);
        const Uint32 cfg=mode | (large<<7), state=0x1fu;
        Uint32 old=stamp.GetBGLineGeneration(0,state,cfg,mode,&info,tiles,33);
        Uint32 observed=0;
        stamp.Invalidate(0x4000,1); // nominal range can include this page
        Check(stamp.TryBGLineGeneration(0,state,cfg,mode,&info,33,observed) &&
              observed==old,"unused physical page keeps exact row memo");
        stamp.Invalidate(0x5400,1); // second actual tilemap screen
        Check(!stamp.TryBGLineGeneration(0,state,cfg,mode,&info,33,observed),
              "second screen page rejects pre-map proof");
        old=stamp.GetBGLineGeneration(0,state,cfg,mode,&info,tiles,33);
        const Uint32 address=(info.uChrAddr + (Uint32)tiles[1].uTile*depth*4)&0x7fffu;
        stamp.Invalidate(address,1);
        Check(!stamp.TryBGLineGeneration(0,state,cfg,mode,&info,33,observed),
              "wrapped referenced CHR page rejects memo");
        Check(stamp.GetBGLineGeneration(0,state,cfg,mode,&info,tiles,33)>old,
              "wrapped CHR mutation advances exact stamp");
        checks+=4;
    }
    std::printf("Referenced page memo: %u exact guards (Mode 0/1/3, 2/4/8bpp, large and wrapped tiles)\n",checks);
}

static void CheckBulkInvalidation()
{
    SnesPPUVramStampT actual, expected;
    Uint32 seed = 0x90210u;
    for (unsigned trial=0; trial<4096; ++trial)
    {
        seed = seed * 1664525u + 1013904223u;
        const Uint32 start = seed & 0xffffu;
        const Uint32 count = trial % 31u == 0 ? 0x8000u :
            (trial % 3u == 0 ? (seed & 2047u) : ((seed >> 16) & 63u));
        actual.Invalidate(start,count);
        if (count)
        {
            ++expected.uEpoch;
            for (Uint32 j=0;j<count;++j)
            {
                const Uint32 a = (start+j)&0x7fffu;
                expected.uPages[a>>10] = expected.uEpoch;
                expected.uBlocks[a>>4] = expected.uEpoch;
                expected.uChunks32[a>>5] = expected.uEpoch;
            }
        }
        Check(actual.uEpoch==expected.uEpoch &&
              !memcmp(actual.uPages,expected.uPages,sizeof actual.uPages) &&
              !memcmp(actual.uBlocks,expected.uBlocks,sizeof actual.uBlocks) &&
              !memcmp(actual.uChunks32,expected.uChunks32,sizeof actual.uChunks32),
              "bulk invalidation matches per-word oracle");
    }
    std::puts("VRAM stamp bulk invalidation: 4096 range/wrap comparisons");
}

int main()
{
	SnesBGInfoT info = {};
	info.uScrAddr = 0x5000;
	info.uBitDepth = 4;
	SnesPPUVramStampT stamps;
	Uint32 before = stamps.GetBGGeneration(0, 5, &info);
	stamps.Invalidate(0x6000, 128);
	Check(before == stamps.GetBGGeneration(0, 5, &info), "unrelated upload keeps BG valid");
	stamps.Invalidate(0x5000, 1);
	Check(before != stamps.GetBGGeneration(0, 5, &info), "tilemap upload invalidates BG");
	before = stamps.GetBGGeneration(0, 5, &info);
	stamps.Invalidate(0xFFFF, 2);
	Check(before != stamps.GetBGGeneration(0, 5, &info), "physical address wrap reaches CHR");
	Uint32 epoch = stamps.uEpoch;
	stamps.Invalidate(0, 0);
	Check(epoch == stamps.uEpoch, "empty invalidation preserves epoch");
	stamps.Invalidate(0x1234, 0x10000);
	for (Uint32 page = 0; page < 32; ++page)
		Check(stamps.uPages[page] == stamps.uEpoch, "full upload touches every page");
	stamps.uEpoch = 0xFFFFFFFFu;
	Check(stamps.Invalidate(0x6000, 1), "counter wrap requires cache clear");
	Check(stamps.GetBGGeneration(0, 5, &info) == 0, "wrap discards old page epochs");
	info.uChrAddr = 0x6000;
	Check(stamps.GetBGGeneration(0, 5, &info) == 1, "changed dependency region is re-evaluated");
	CheckBulkInvalidation();
    CheckEarlyMemo();
    CheckReferencedPages();
	CheckFetchCoverage();
	CheckFineBGLineDependencies();
	CheckFastStampEquivalence();
	CheckMemoConfig();
	CheckRegionMemo();
	std::puts(failures ? "vramstamp_test: FAIL" : "vramstamp_test: PASS");
	return failures ? 1 : 0;
}
