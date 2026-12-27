/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises oam test behavior in the pputest regression suite.
 */

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>

#include "types.h"
/* Exercise the actual buffered transfer, not a copy of its mode dispatch. */
#define private public
#include "sndma.h"
#undef private
extern "C" {
#include "sncpu.h"
}
#include "snppu.h"
/* Minimal B-bus fixture for HDMA memory ports and queue-full fallback. */
static SnesPPU *g_HDMATestPPU;
static Uint32 g_HDMATestLine;
static Uint32 g_HDMATestWrites;
extern "C" void SNCPUWrite8(SNCpuT *cpu, Uint32 addr, Uint8 data)
{
    cpu->uOpenBus = data;
    if (cpu->Bank[addr >> SNCPU_BANK_SHIFT].bRAM)
    {
        cpu->Bank[addr >> SNCPU_BANK_SHIFT].pMem[addr] = data;
        return;
    }
    if (!g_HDMATestPPU || addr < 0x2100 || addr >= 0x2140) std::abort();
    if (addr == 0x2122) {
        g_HDMATestPPU->Sync(g_HDMATestLine);
        g_HDMATestPPU->WriteTimed(addr, data, g_HDMATestLine,
            SNCPUGetCounter(cpu, SNCPU_COUNTER_LINE));
    } else {
        while (!g_HDMATestPPU->EnqueueWrite(g_HDMATestLine,addr,data))
            g_HDMATestPPU->Sync(g_HDMATestLine);
    }
    ++g_HDMATestWrites;
}

class TestRender : public ISnesPPURender
{
public:
	Uint32 uSingleCalls;
	Uint32 uRangeCalls;
	Uint32 uFirstAddress;
	Uint32 uLastAddress;
	Uint32 nLastWords;
	Uint32 uCGRAMCalls;
	Uint32 uLastCGRAMAddress;
	Uint16 uLastCGRAMData;
	Uint16 uInternalOAMAddress;
	Uint16 uInternalCGRAMAddress;

	TestRender()
	{
		m_UpdateFlags = 0;
		m_pPPU = NULL;
		ClearStats();
	}

	void BeginRender(CRenderSurface *) {}
	void EndRender() {}
	void RenderLine(Int32) {}
	void UpdateVRAM(Uint32 uAddress)
	{
		if (!uSingleCalls) uFirstAddress = uAddress;
		uLastAddress = uAddress;
		uSingleCalls++;
	}
	void UpdateVRAMRange(Uint32 uAddress, Uint32 nWords)
	{
		uFirstAddress = uAddress;
		uLastAddress = uAddress;
		nLastWords = nWords;
		uRangeCalls++;
	}
	void UpdateCGRAM(Uint32 uAddress, Uint16 uData)
	{
		uCGRAMCalls++;
		uLastCGRAMAddress = uAddress;
		uLastCGRAMData = uData;
	}
	Uint16 GetInternalOAMAddress(Uint32, Uint32)
	{
		return uInternalOAMAddress;
	}
	Uint16 GetInternalCGRAMAddress(Uint32, Uint32)
	{
		return uInternalCGRAMAddress;
	}
	void ClearStats()
	{
		uSingleCalls = 0;
		uRangeCalls = 0;
		uFirstAddress = 0;
		uLastAddress = 0;
		nLastWords = 0;
		uCGRAMCalls = 0;
		uLastCGRAMAddress = 0;
		uLastCGRAMData = 0;
		uInternalOAMAddress = 0xFFFF;
		uInternalCGRAMAddress = 0;
	}
};

static int g_Failures;

static void Check(const char *pName, int nGot, int nExpected)
{
	if (nGot != nExpected)
	{
		std::printf("FAIL %s: %d != %d\n", pName, nGot, nExpected);
		g_Failures++;
	}
}

static void CheckVRAMBlockEquivalence()
{
	static const Uint8 vmainValues[] =
	{
		0x00, 0x01, 0x02, 0x04, 0x08, 0x0C,
		0x80, 0x81, 0x82, 0x84, 0x88, 0x8C
	};
	static const Uint16 startValues[] =
	{
		0x0000, 0x001F, 0x00FF, 0x1234, 0x7FFE, 0x7FFF
	};
	Uint8 data[517];
	Uint32 seed = 0x65816;
	int i, j, n;

	for (i = 0; i < (int)sizeof(data); i++)
	{
		seed = seed * 1664525u + 1013904223u;
		data[i] = (Uint8)(seed >> 24);
	}

	for (i = 0; i < (int)(sizeof(vmainValues) / sizeof(vmainValues[0])); i++)
	for (j = 0; j < (int)(sizeof(startValues) / sizeof(startValues[0])); j++)
	for (n = 1; n <= 517; n += (n < 17 ? 1 : 37))
	{
		SnesPPU reference;
		SnesPPU candidate;
		TestRender referenceRender;
		TestRender candidateRender;
		int k;

		reference.SetPPURender(&referenceRender);
		referenceRender.SetPPU(&reference);
		candidate.SetPPURender(&candidateRender);
		candidateRender.SetPPU(&candidate);
		reference.Reset();
		candidate.Reset();
		// The block path is only valid during accessible VRAM periods.
		reference.Write8(0x2100, 0x80);
		candidate.Write8(0x2100, 0x80);

		reference.Write8(0x2115, vmainValues[i]);
		candidate.Write8(0x2115, vmainValues[i]);
		reference.Write8(0x2116, (Uint8)startValues[j]);
		candidate.Write8(0x2116, (Uint8)startValues[j]);
		reference.Write8(0x2117, (Uint8)(startValues[j] >> 8));
		candidate.Write8(0x2117, (Uint8)(startValues[j] >> 8));

		for (k = 0; k < n; k++)
		{
			if (k & 1)
				reference.WriteVMDATAH(data[k]);
			else
				reference.WriteVMDATAL(data[k]);
		}
		candidate.WriteVMDATABlock(data, n);

		if (std::memcmp(reference.GetVramPtr(0), candidate.GetVramPtr(0),
		                SNESPPU_VRAM_NUMWORDS * sizeof(Uint16)) != 0 ||
		    reference.GetRegs()->vmaddr.w != candidate.GetRegs()->vmaddr.w ||
		    reference.GetRegs()->vmreadlatch.w != candidate.GetRegs()->vmreadlatch.w)
		{
			std::printf("FAIL VRAM block equivalence: vmain=%02X start=%04X bytes=%d addr=%04X/%04X latch=%04X/%04X\n",
			            (unsigned)vmainValues[i], (unsigned)startValues[j], n,
			            (unsigned)reference.GetRegs()->vmaddr.w,
			            (unsigned)candidate.GetRegs()->vmaddr.w,
			            (unsigned)reference.GetRegs()->vmreadlatch.w,
			            (unsigned)candidate.GetRegs()->vmreadlatch.w);
			g_Failures++;
			return;
		}
	}
}

static void CheckUnchangedVRAMWrites()
{
    SnesPPU ppu; TestRender render;
    ppu.SetPPURender(&render); render.SetPPU(&ppu);
    ppu.Reset();
    ppu.Write8(0x2100,0x80); // forced blank: DMA may access VRAM
    const Uint8 bytes[] = {0x11,0x22,0x33,0x44,0x55,0x66,0x77};
    const Uint8 changed[] = {0x11,0x22,0x33,0x44,0x99,0x66,0x77};
    ppu.Write8(0x2115,0x80);
    ppu.Write8(0x2116,0xFE); ppu.Write8(0x2117,0x7F);
    ppu.WriteVMDATABlock(bytes,sizeof(bytes));
    ppu.Write8(0x2116,0xFE); ppu.Write8(0x2117,0x7F);
    render.ClearStats();
    Uint16 latch=ppu.GetRegs()->vmreadlatch.w;
    ppu.WriteVMDATABlock(bytes,sizeof(bytes));
    Check("unchanged DMA avoids range invalidation",render.uRangeCalls,0);
    Check("unchanged odd tail avoids invalidation",render.uSingleCalls,0);
    Check("unchanged DMA advances VMADDR",ppu.GetRegs()->vmaddr.w,0x8001);
    Check("unchanged DMA preserves latch",ppu.GetRegs()->vmreadlatch.w,latch);
    ppu.Write8(0x2116,0xFE); ppu.Write8(0x2117,0x7F);
    render.ClearStats();
    ppu.WriteVMDATABlock(changed,sizeof(changed));
    Check("changed word after wrap invalidation count",render.uRangeCalls,1);
    Check("changed word after wrap starts at zero",render.uFirstAddress,0);
    Check("unchanged prefix not invalidated",render.nLastWords,1);
    Check("changed word written",ppu.GetVramPtr(0)[0],0x6699);
    ppu.Write8(0x2116,0); ppu.Write8(0x2117,0);
    render.ClearStats();
    ppu.WriteVMDATALH(0x99,0x66);
    Check("unchanged pair avoids invalidation",render.uSingleCalls,0);
    ppu.Write8(0x2116,0); ppu.Write8(0x2117,0);
    ppu.WriteVMDATALH(0x99,0xAB);
    Check("high-only change invalidates once",render.uSingleCalls,1);
    Check("high-only change written",ppu.GetVramPtr(0)[0],0xAB99);
    ppu.Write8(0x2116,0); ppu.Write8(0x2117,0);
    render.ClearStats();
    ppu.WriteVMDATAL(0x99); ppu.WriteVMDATAH(0xAB);
    Check("unchanged individual ports",render.uSingleCalls,0);
    Check("unchanged individual port advances address",ppu.GetRegs()->vmaddr.w,1);
}

/* Exercise every first-changed word in a typical DMA, with alignment and
   physical wrap. Match both the memory and the invalidation boundaries. */
static void CheckVRAMWidePrefix()
{
    static SnesPPU ppu;
    TestRender render;
    ppu.SetPPURender(&render); render.SetPPU(&ppu);
    Uint8 storage[72] _ALIGN(16);
    const Uint16 starts[] = {0x0040, 0x0041, 0x7FF8, 0x7FFF};
    unsigned cases = 0;
    for (unsigned off=0; off<4; ++off)
    for (unsigned st=0; st<sizeof(starts)/sizeof(starts[0]); ++st)
    for (unsigned changed=0; changed<=32; ++changed)
    {
        Uint8 *data=storage+off;
        for (unsigned i=0;i<64;++i) data[i]=(Uint8)(i*79u+13u);
        ppu.Reset(); ppu.Write8(0x2100,0x80); ppu.Write8(0x2115,0x80);
        ppu.Write8(0x2116,(Uint8)starts[st]); ppu.Write8(0x2117,starts[st]>>8);
        ppu.WriteVMDATABlock(data,64);
        if (changed<32) data[changed*2+1]^=0x80;
        ppu.Write8(0x2116,(Uint8)starts[st]); ppu.Write8(0x2117,starts[st]>>8);
        render.ClearStats(); ppu.WriteVMDATABlock(data,64);
        Check("wide prefix range calls",render.uRangeCalls,changed<32?1:0);
        if(changed<32) {
            Check("wide prefix first changed",render.uFirstAddress,(starts[st]+changed)&0x7FFF);
            Check("wide prefix suffix length",render.nLastWords,32-changed);
        }
        Check("wide prefix vmaddr",ppu.GetRegs()->vmaddr.w,(Uint16)(starts[st]+32));
        for(unsigned i=0;i<32;++i)
            Check("wide prefix word",*ppu.GetVramPtr(starts[st]+i),(Uint16)(data[2*i]|(data[2*i+1]<<8)));
        ++cases;
    }
    std::printf("VRAM wide prefix: %u cases\n",cases);
}

static void CheckScrollAndMode7Latches()
{
	SnesPPU ppu;
	TestRender render;

	ppu.SetPPURender(&render);
	render.SetPPU(&ppu);

	// Horizontal scroll keeps a separate 3-bit latch and is 10-bit wide.
	ppu.Reset();
	ppu.Write8(0x210F, 0x34);
	ppu.Write8(0x210F, 0xFF);
	Check("BG H scroll latch/mask", ppu.GetRegs()->bg2hofs.w, 0x334);

	// Vertical scroll consumes the shared H/V latch, not the H-only latch.
	ppu.Reset();
	ppu.Write8(0x210F, 0x5A);
	ppu.Write8(0x2110, 0x02);
	Check("BG V shared latch", ppu.GetRegs()->bg2vofs.w, 0x25A);

	// A vertical write changes bits 3-7 used by the next H write, while the
	// low three bits still come from the previous horizontal write.
	ppu.Reset();
	ppu.Write8(0x210F, 0xA5);
	ppu.Write8(0x2110, 0x3C);
	ppu.Write8(0x2111, 0x02);
	Check("BG interleaved H/V latches", ppu.GetRegs()->bg3hofs.w, 0x23D);

	// $210D/$210E update both ordinary BG1 scroll and the independent
	// 13-bit Mode 7 scroll registers.
	ppu.Reset();
	ppu.Write8(0x210D, 0x34);
	ppu.Write8(0x210D, 0x12);
	Check("BG1 H scroll from $210D", ppu.GetRegs()->bg1hofs.w, 0x234);
	Check("Mode 7 H scroll from $210D", ppu.GetRegs()->m7hofs.w, 0x1234);

	// All Mode 7 ports share one byte latch, including BG1 scroll and the
	// matrix/centre registers.
	ppu.Reset();
	ppu.Write8(0x210D, 0x34);
	ppu.Write8(0x211B, 0x12);
	Check("Mode 7 shared latch matrix", ppu.GetRegs()->m7a.w, 0x1234);
	ppu.Write8(0x210E, 0x05);
	Check("Mode 7 shared latch scroll", ppu.GetRegs()->m7vofs.w, 0x0512);
	Check("BG1 V has independent latch", ppu.GetRegs()->bg1vofs.w, 0x0134);
}

static void CheckActiveDisplayMemoryPorts()
{
	SnesPPU ppu;
	TestRender render;
	Uint8 *pOAM;

	ppu.SetPPURender(&render);
	render.SetPPU(&ppu);
	ppu.Reset();
	ppu.BeginFrame();
	pOAM = (Uint8 *)ppu.GetOAM();

	/* VRAM writes are blocked during visible display, but the selected data
	   port still performs its documented VMADDR increment. */
	ppu.Write8(0x2115, 0x80);
	ppu.Write8(0x2116, 0x10);
	ppu.Write8(0x2117, 0x00);
	ppu.WriteTimed(0x2119, 0xAB, 1, 500);
	Check("active VRAM write blocked", ppu.GetVramPtr(0x10)[0], 0x0000);
	Check("active VRAM write increments", ppu.GetRegs()->vmaddr.w, 0x11);

	/* VMADDR writes during rendering cannot prefetch real VRAM and therefore
	   seed the read buffer with zero. */
	ppu.GetVramPtr(0x20)[0] = 0xBEEF;
	ppu.WriteTimed(0x2116, 0x20, 1, 500);
	ppu.WriteTimed(0x2117, 0x00, 1, 500);
	Check("active VRAM prefetch blocked", ppu.GetRegs()->vmreadlatch.w, 0x0000);

	/* Forced blank restores ordinary VRAM access immediately. */
	ppu.Write8(0x2100, 0x80);
	ppu.WriteTimed(0x2118, 0x34, 1, 500);
	Check("forced blank VRAM write", ppu.GetVramPtr(0x20)[0] & 0xFF, 0x34);
	ppu.Write8(0x2100, 0x00);

	/* During the inaccessible CGRAM window, the palette bus address comes
	   from the renderer rather than CGADD. The CPU phase/address still moves. */
	render.uInternalCGRAMAddress = 5;
	ppu.Write8(0x2121, 0x02);
	ppu.WriteTimed(0x2122, 0x78, 1, 500);
	ppu.WriteTimed(0x2122, 0x12, 1, 500);
	Check("active CGRAM redirected value", ppu.GetCG(5), 0x1278);
	Check("active CGRAM requested address untouched", ppu.GetCG(2), 0x0000);
	Check("active CGRAM address advances", ppu.GetRegs()->cgadd.w, 6);

	// Missing palette-bus data is distinct from a known backdrop index.
	render.uInternalCGRAMAddress = 0xffff;
	ppu.Write8(0x2121, 0x04);
	ppu.WriteTimed(0x2122, 0xab, 1, 500);
	ppu.WriteTimed(0x2122, 0x23, 1, 500);
	Check("unknown active CGRAM uses requested address", ppu.GetCG(4), 0x23ab);
	Check("unknown active CGRAM preserves backdrop", ppu.GetCG(0), 0);
	ppu.Write8(0x2121, 0x04);
	Check("unknown active CGRAM read low", ppu.ReadTimed(0x213B, 0, FALSE, 1, 500), 0xab);
	render.uInternalCGRAMAddress = 0;
	ppu.Write8(0x2121, 0x06);
	ppu.WriteTimed(0x2122, 0x01, 1, 500);
	ppu.WriteTimed(0x2122, 0x02, 1, 500);
	Check("known zero CGRAM index still redirects", ppu.GetCG(0), 0x0201);

	/* H<88 is an allowed CGRAM access window and therefore uses CGADD. */
	ppu.Write8(0x2121, 0x03);
	ppu.WriteTimed(0x2122, 0x56, 1, 40);
	ppu.WriteTimed(0x2122, 0x34, 1, 40);
	Check("early CGRAM window uses CGADD", ppu.GetCG(3), 0x3456);

	/* In active display OAMDATA uses the sprite engine's OAM address. An even
	   low-table address latches the byte and mirrors it into high OAM. */
	render.uInternalOAMAddress = 0x10;
	ppu.Write8(0x2102, 0x00);
	ppu.Write8(0x2103, 0x00);
	ppu.WriteTimed(0x2104, 0xA5, 1, 1100);
	Check("active OAM high-table redirect", pOAM[0x201], 0xA5);
	Check("active OAM internal address increments", ppu.GetRegs()->oamaddr.w, 1);

	pOAM[0x10] = 0x5C;
	ppu.Write8(0x2102, 0x00);
	Check("active OAM read redirected",
	      ppu.ReadTimed(0x2138, 0, TRUE, 1, 1100), 0x5C);
	Check("active OAM read internal increment", ppu.GetRegs()->oamaddr.w, 1);
}

static void CheckMode4VRAMAddressDataDMA()
{
	SnesPPU ppu;
	TestRender render;
	/* DMA mode 4 at BBAD=$16 repeats VMADDL, VMADDH, VMDATAL,
	   VMDATAH.  First Samurai uses this command stream for scattered
	   tilemap updates. */
	static const Uint8 commands[] =
	{
		0x34, 0x12, 0xAA, 0xBB,
		0x78, 0x56, 0xCC, 0xDD
	};
	static const Uint8 ports[] = {0x16, 0x17, 0x18, 0x19};
	int i;

	ppu.SetPPURender(&render);
	render.SetPPU(&ppu);
	ppu.Reset();
	ppu.Write8(0x2115, 0x80); // increment by one after $2119
	ppu.Write8(0x2116, 0x55);
	ppu.Write8(0x2117, 0x55);

	for (i = 0; i < (int)sizeof(commands); i++)
		SnesDMAWritePPUPort(&ppu, ports[i & 3], commands[i]);

	Check("mode4 first addressed word", ppu.GetVramPtr(0x1234)[0], 0xBBAA);
	Check("mode4 second addressed word", ppu.GetVramPtr(0x5678)[0], 0xDDCC);
	Check("mode4 stale address untouched", ppu.GetVramPtr(0x5555)[0], 0x0000);
	Check("mode4 final address", ppu.GetRegs()->vmaddr.w, 0x5679);
}

static void CheckReadRegisterSemantics()
{
	SnesPPU ppu;
	TestRender render;

	ppu.SetPPURender(&render);
	render.SetPPU(&ppu);
	ppu.Reset();

	/* The common 5C78 revision reports version 3. */
	Check("STAT78 version", ppu.Read8(0x213F, 0x00, TRUE) & 0x0F, 0x03);

	/* 16 * ($0100 >> 8) = 16. A PPU1 result is retained by the
	   documented write-only aliases and by STAT77 bit 4. */
	ppu.Write8(0x211B, 0x10);
	ppu.Write8(0x211B, 0x00);
	ppu.Write8(0x211C, 0x00);
	ppu.Write8(0x211C, 0x01);
	Check("Mode7 product low", ppu.Read8(0x2134), 0x10);
	Check("PPU1 write-only alias", ppu.Read8(0x2104, 0xA5), 0x10);
	Check("CPU bus on other write-only port", ppu.Read8(0x2100, 0xA5), 0xA5);
	Check("STAT77 PPU1 bit", ppu.Read8(0x213E), 0x11);
	ppu.SetOBJStatus(TRUE, FALSE);
	Check("STAT77 range-over", ppu.Read8(0x213E) & 0xC0, 0x40);
	ppu.SetOBJStatus(FALSE, TRUE);
	Check("STAT77 sticky time-over", ppu.Read8(0x213E) & 0xC0, 0xC0);
	ppu.BeginFrame();
	Check("STAT77 flags clear at frame", ppu.Read8(0x213E) & 0xC0, 0x00);

	/* Latching keeps the current high/low phase. High counter reads expose
	   only bit 0 and retain bits 1-7 from PPU2. */
	ppu.LatchCounters(0x0100, 0x0180);
	Check("latched H low", ppu.Read8(0x213C), 0x00);
	Check("latched H high PPU2", ppu.Read8(0x213C), 0x01);
	Check("latched V low", ppu.Read8(0x213D), 0x80);
	Check("latched V high PPU2", ppu.Read8(0x213D), 0x81);
	Check("STAT78 latch flag", ppu.Read8(0x213F, 0x00, FALSE) & 0x40, 0x40);
	Check("STAT78 enabled read sees latch", ppu.Read8(0x213F, 0x00, TRUE) & 0x40, 0x40);
	Check("STAT78 enabled read clears latch", ppu.Read8(0x213F, 0x00, FALSE) & 0x40, 0x00);

	/* The low CGRAM byte becomes PPU2 open bus; bit 7 is consequently
	   preserved in the following 15-bit high-byte read. */
	ppu.Write8(0x2121, 0x00);
	ppu.WriteCGDATA(0x80);
	ppu.WriteCGDATA(0x12);
	ppu.Write8(0x2121, 0x00);
	Check("CGRAM read low", ppu.Read8(0x213B), 0x80);
	Check("CGRAM read high PPU2 bit", ppu.Read8(0x213B), 0x92);
}

static void CheckBlockedVRAMAndWindows()
{
    SnesPPU ppu; TestRender render;
    ppu.SetPPURender(&render); render.SetPPU(&ppu);
    const Uint8 bytes[] = {0x11, 0x22, 0x33, 0x44, 0x55};
    for (unsigned mode=0; mode<2; ++mode)
    {
        ppu.Reset(); ppu.BeginFrame(); ppu.Sync(1);
        ppu.Write8(0x2115, mode ? 0x80 : 0x00);
        ppu.GetVramPtr(0x10)[0]=0xCAFE;
        ppu.GetVramPtr(0x11)[0]=0xBEEF;
        ppu.GetVramPtr(0x12)[0]=0xAABB;
        ppu.WriteTimed(0x2116,0x10,2,500); ppu.WriteTimed(0x2117,0,2,500);
        render.ClearStats();
        ppu.WriteTimed(0x2118,0x01,2,500);
        ppu.WriteTimed(0x2119,0x02,2,500);
        Check("blocked timed pair increments once",ppu.GetRegs()->vmaddr.w,0x11);
        ppu.WriteVMDATALH(0x03,0x04);
        Check("blocked bulk pair increments once",ppu.GetRegs()->vmaddr.w,0x12);
        ppu.WriteVMDATABlock(bytes,sizeof(bytes));
        Check("blocked odd block increments",ppu.GetRegs()->vmaddr.w,mode?0x14:0x15);
        Check("blocked writes no invalidation",render.uSingleCalls+render.uRangeCalls,0);
        ppu.EndFrame(); ppu.BeginFrame();
        Check("blocked writes not replayed 0",ppu.GetVramPtr(0x10)[0],0xCAFE);
        Check("blocked writes not replayed 1",ppu.GetVramPtr(0x11)[0],0xBEEF);
        Check("blocked writes not replayed 2",ppu.GetVramPtr(0x12)[0],0xAABB);
        Check("blocked odd tail not stored",ppu.GetVramPtr(0x14)[0],0);
        Check("no deferred invalidation",render.uSingleCalls+render.uRangeCalls,0);
    }
    ppu.Reset(); ppu.BeginFrame(); ppu.Sync(1);
    ppu.Write8(0x2124,0x12); ppu.Write8(0x2125,0x34);
    ppu.Write8(0x212A,0x56); ppu.Write8(0x212B,0x78);
    ppu.WriteTimed(0x2123,0xAB,2,1100);
    Check("active W12SEL",ppu.GetRegs()->w12sel,0xAB);
    Check("active W34SEL",ppu.GetRegs()->w34sel,0x12);
    Check("active WOBJSEL",ppu.GetRegs()->wobjsel,0x34);
    Check("active WBGLOG",ppu.GetRegs()->wbglog,0x56);
    Check("active WOBJLOG",ppu.GetRegs()->wobjlog,0x78);
    ppu.EndFrame(); ppu.BeginFrame();
    ppu.Write8(0x2123,0xCD);
    ppu.Sync(1); ppu.Write8(0x212B,0x03);
    ppu.EndFrame(); ppu.BeginFrame();
    Check("partial window write preserves unrelated register",ppu.GetRegs()->w12sel,0xCD);
    Check("partial window write preserves W34SEL",ppu.GetRegs()->w34sel,0x12);
    Check("WOBJLOG persists",ppu.GetRegs()->wobjlog,0x03);
    ppu.EndFrame(); ppu.Reset();
    Check("PPU reset clears vblank flag",ppu.InVBlank(),FALSE);
}

/* Exercise both direct OAM chunks and every kind of byte-loop fallback.
   Compare final memory/address/priority and expose the write latch by a
   subsequent active-display odd-byte write on the renderer's OAM bus. */
static void CheckOAMBulkEquivalence()
{
    SnesPPU ppu, ref;
    TestRender render, refRender;
    ppu.SetPPURender(&render); render.SetPPU(&ppu);
    ref.SetPPURender(&refRender); refRender.SetPPU(&ref);
    Uint32 random = 0x713ae19u;
    Uint8 data[1088];
    unsigned cases = 0;
    for (unsigned start = 0; start < 1024; ++start)
    for (unsigned variant = 0; variant < 4; ++variant)
    {
        ppu.Reset(); ref.Reset();
        const unsigned rotate = variant & 1u ? 0x80u : 0u;
        const unsigned count = variant == 0 ? 256u : variant == 1 ? 32u :
            variant == 2 ? 544u : 1u + (start * 37u) % 1088u;
        for (unsigned i = 0; i < sizeof(data); ++i)
        {
            random ^= random << 13; random ^= random >> 17; random ^= random << 5;
            data[i] = (Uint8)random;
        }
        // Include already-equal data as well as changed data.
        if (variant == 1) memset(data, 0, sizeof(data));
        ppu.Write8(0x2102, (Uint8)(start >> 1));
        ref.Write8(0x2102, (Uint8)(start >> 1));
        ppu.Write8(0x2103, (Uint8)(rotate | (start >> 9)));
        ref.Write8(0x2103, (Uint8)(rotate | (start >> 9)));
        if (start & 1u) { ppu.ReadOAMDATA(); ref.ReadOAMDATA(); }
        for (unsigned i = 0; i < count; ++i) ref.WriteOAMDATA(data[i]);
        // Test the real MDMA segmentation as well as a single call.
        if (variant == 2)
        {
            ppu.WriteOAMBlock(data, 256);
            ppu.WriteOAMBlock(data + 256, 256);
            ppu.WriteOAMBlock(data + 512, 32);
        }
        else ppu.WriteOAMBlock(data, (Int32)count);
        Check("bulk OAM memory", memcmp(ppu.GetOAM(), ref.GetOAM(), sizeof(SnesOAMT)), 0);
        Check("bulk OAM address", ppu.GetRegs()->oamaddr.w, ref.GetRegs()->oamaddr.w);
        Check("bulk OAM priority", ppu.GetRegs()->oampri.w, ref.GetRegs()->oampri.w);
        ppu.Write8(0x2100, 0x0F); ref.Write8(0x2100, 0x0F);
        render.uInternalOAMAddress = refRender.uInternalOAMAddress = 1;
        ppu.WriteTimed(0x2104, 0x5A, 1, 1024);
        ref.WriteTimed(0x2104, 0x5A, 1, 1024);
        Check("bulk OAM latch", memcmp(ppu.GetOAM(), ref.GetOAM(), sizeof(SnesOAMT)), 0);
        ++cases;
    }
    std::printf("OAM bulk equivalence: %u cases %s\n", cases, g_Failures ? "FAIL" : "PASS");
}

/* Bulk palette writes must match every byte-side effect, including an
   odd preexisting latch, odd tail, wrapped palette and renderer updates. */
static void CheckCGRAMBulkEquivalence()
{
    Uint8 data[1025];
    for (unsigned i=0;i<sizeof(data);++i)
        data[i]=(Uint8)(i*37u+(i>>3)*19u);
    unsigned cases=0;
    for (unsigned start=0;start<256;++start)
    for (bool odd : {false,true})
    for (unsigned count : {0u,1u,2u,3u,32u,257u,1025u})
    {
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        for (SnesPPU *p : {&ppu,&ref}) {
            p->Write8(0x2121,(Uint8)start);
            if (odd) p->WriteCGDATA(0x97);
        }
        ppu.WriteCGRAMBlock(data,count);
        for (unsigned i=0;i<count;++i) ref.WriteCGDATA(data[i]);
        Check("CGRAM block palette",memcmp(ppu.GetCGData(),ref.GetCGData(),512),0);
        Check("CGRAM block registers",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("CGRAM block renderer calls",r.uCGRAMCalls,rr.uCGRAMCalls);
        Check("CGRAM block renderer address",r.uLastCGRAMAddress,rr.uLastCGRAMAddress);
        Check("CGRAM block renderer data",r.uLastCGRAMData,rr.uLastCGRAMData);
        ppu.WriteCGDATA(0x7b); ref.WriteCGDATA(0x7b);
        Check("CGRAM block following latch",memcmp(ppu.GetCGData(),ref.GetCGData(),512),0);
        ++cases;
    }
    std::printf("CGRAM bulk equivalence: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckFixedPortDMA()
{
    Uint8 data[544];
    for (unsigned i=0; i<sizeof(data); ++i) data[i]=(Uint8)(i*31u+7u);
    for (unsigned mode : {0u, 2u, 6u})
    for (unsigned port : {4u, 0x22u})
    for (unsigned line : {1u, 225u})
    for (unsigned start : {0u, 0x180u, 0x3feu})
    {
        SnesPPU ppu, ref; TestRender r, rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        for (SnesPPU *p : {&ppu, &ref}) {
            p->Write8(0x2100, 0x0f);
            p->Write8(0x2102, (Uint8)(start >> 1));
            p->Write8(0x2103, (Uint8)(start >> 9));
            p->Write8(0x2121, (Uint8)(start >> 1));
        }
        SNCpuT cpu = {}; cpu.Cycles=10000; cpu.Counter[SNCPU_COUNTER_LINE]=11000;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu); dma.SetVideoLine(line);
        SnesDMAChT ch = {}; ch.dmapx=mode; ch.bbadx=port;
        dma.TransferData(&ch, data, sizeof(data));
        for (unsigned i=0; i<sizeof(data); ++i)
            ref.WriteTimed(0x2100+port, data[i], line, 1000+i*SNCPU_CYCLE_SLOW);
        Check("fixed port OAM", memcmp(ppu.GetOAM(),ref.GetOAM(),sizeof(SnesOAMT)),0);
        Check("fixed port CGRAM", memcmp(ppu.GetCGData(),ref.GetCGData(),512),0);
        Check("fixed port regs",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("fixed port cycles",cpu.Cycles,10000-sizeof(data)*SNCPU_CYCLE_SLOW);
        Check("fixed port bus",cpu.uOpenBus,data[sizeof(data)-1]);
    }
}

static void CheckFixedCGRAMHDMA()
{
    static Uint8 mem[65536];
    for (unsigned i=0;i<sizeof(mem);++i) mem[i]=(Uint8)(i*13+9);
    unsigned cases=0;
    for (unsigned mode : {0u,2u,6u})
    for (bool canonical : {false,true})
    for (bool preSync : {false,true})
    for (unsigned indirect : {0u,0x40u})
    for (unsigned line : {1u,225u})
    for (unsigned clock : {80u,84u,88u,1088u,1092u,1096u,1104u,1352u,1360u})
    for (unsigned start : {0u,0x20ffu,0x2100u,0x7fffu,0x8000u,0x9ffeu,0xffffu})
    for (unsigned cgaddr : {0u,255u})
    {
        const unsigned bytes = mode == 0 ? 1 : 2;
        SnesPPU ppu, ref; TestRender r, rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        for (SnesPPU *p : {&ppu,&ref}) {
            p->Write8(0x2100,0x0f);
            p->EnqueueWrite(line,0x2121,(Uint8)cgaddr);
            if (preSync) p->Sync(line);
        }
        r.uInternalCGRAMAddress=rr.uInternalCGRAMAddress=0x61;
        SNCpuT cpu={}; cpu.Cycles=10000; cpu.Counter[SNCPU_COUNTER_LINE]=10000+clock;
        cpu.uOpenBus=0xe3;
        for (unsigned i=0;i<8;++i) cpu.Bank[i].pMem=mem;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        if (canonical) dma.SetCanonicalPPUWrite(SNCPUWrite8);
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.dmapx=(Uint8)(mode|indirect); ch.bbadx=0x22;
        ch.a2ax=indirect?0xaaaa:start; ch.dasx=indirect?start:0x5555;
        cpu.Bank[0x2122 >> SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        g_HDMATestPPU=&ppu; g_HDMATestLine=line; g_HDMATestWrites=0;
        dma.ProcessHDMACh(0,line);
        g_HDMATestPPU=NULL;
        Uint8 bus=0xe3;
        unsigned expectedTraps=0;
        for(unsigned i=0;i<bytes;++i) {
            Uint16 address=(Uint16)(start+i);
            if(!SnesDMAC::IsABusForbidden(address)) bus=mem[address];
            if (!canonical || clock+i*SNCPU_CYCLE_SLOW < 1096 || ref.NeedsSync(line))
                ++expectedTraps;
            ref.Sync(line);
            ref.WriteTimed(0x2122,bus,line,clock+i*SNCPU_CYCLE_SLOW);
        }
        Check("HDMA CGRAM trap calls",g_HDMATestWrites,expectedTraps);
        Check("HDMA CGRAM renderer updates",r.uCGRAMCalls,rr.uCGRAMCalls);
        Check("HDMA CGRAM content",memcmp(ppu.GetCGData(),ref.GetCGData(),512),0);
        Check("HDMA CGRAM regs",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("HDMA CGRAM bus",cpu.uOpenBus,bus);
        Check("HDMA CGRAM clocks",cpu.Cycles,10000-bytes*SNCPU_CYCLE_SLOW);
        Check("HDMA direct offset",ch.a2ax,indirect?0xaaaa:(Uint16)(start+bytes));
        Check("HDMA indirect offset",ch.dasx,indirect?(Uint16)(start+bytes):0x5555);
        ++cases;
    }
    std::printf("HDMA CGRAM equivalence: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckMode7Mosaic()
{
    struct MosaicRender : TestRender {
        SnesPPU *ppu;
        Int32 sampled[240];
        void RenderLine(Int32 line) { sampled[line]=ppu->GetMode7MosaicLine(line); }
    };
    SnesPPU ppu; MosaicRender r; r.ppu=&ppu; r.SetPPU(&ppu); ppu.SetPPURender(&r);
    for(unsigned size=1;size<=16;++size) for(unsigned mask : {1u,2u,3u}) {
        ppu.Reset(); ppu.BeginFrame(); ppu.Write8(0x2106,(Uint8)(((size-1)<<4)|mask));
        ppu.Sync(224);
        for(unsigned line=1;line<=224;++line) Check("mode7 mosaic vertical",r.sampled[line],(mask&1)?1+(line-1)/size*size:line);
    }
    // Queued HBlank write after line 7 must start a block at line 8.
    ppu.Reset(); ppu.BeginFrame(); ppu.Sync(7);
    ppu.EnqueueWrite(7,0x2106,0x31); ppu.Sync(19);
    for(unsigned line=8;line<=19;++line) Check("mosaic midframe enable",r.sampled[line],8+(line-8)/4*4);
    // Across every size change and position in the first block, horizontal
    // size changes immediately but the old vertical block must finish.
    unsigned cases=0;
    for(unsigned oldSize=1;oldSize<=16;++oldSize)
    for(unsigned newSize=1;newSize<=16;++newSize)
    for(unsigned before=1;before<=oldSize;++before) {
        ppu.Reset(); ppu.BeginFrame();
        ppu.Write8(0x2106,(Uint8)(((oldSize-1)<<4)|1));
        ppu.Sync(before);
        ppu.EnqueueWrite(before,0x2106,(Uint8)(((newSize-1)<<4)|1));
        ppu.Sync(oldSize+2*newSize);
        for(unsigned line=before+1;line<=oldSize+2*newSize;++line) {
            unsigned want=line<=oldSize?1:oldSize+1+(line-oldSize-1)/newSize*newSize;
            Check("mode7 mosaic active block survives size change",r.sampled[line],want);
        }
        ++cases;
    }
    ppu.Reset(); ppu.BeginFrame(); ppu.Write8(0x2106,0xf1); ppu.Sync(3);
    ppu.EnqueueWrite(3,0x2106,0xf0); ppu.Sync(5);
    ppu.EnqueueWrite(5,0x2106,0x21); ppu.Sync(12);
    for(unsigned line=4;line<=12;++line)
        Check("mosaic disable and restart",r.sampled[line],line<6?line:6+(line-6)/3*3);
    std::printf("Mode7 mosaic: 10752 static samples + %u size changes + disable/restart %s\n",cases,g_Failures?"FAIL":"PASS");
}
static void CheckFixedScrollHDMA()
{
    static Uint8 mem[65536]; for(unsigned i=0;i<65536;++i) mem[i]=(Uint8)(i*13+9);
    unsigned cases=0;
    for(unsigned mode : {2u,6u}) for(unsigned indirect : {0u,0x40u})
    for(unsigned port : {0x0du,0x0eu,0x10u,0x14u,0x1bu,0x1cu,0x1du,0x1eu,0x1fu,0x20u})
    for(unsigned start : {0u,0x20ffu,0x2100u,0x7fffu,0xffffu}) {
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        SNCpuT cpu={}; cpu.Cycles=10000; cpu.uOpenBus=0xe3;
        for(unsigned i=0;i<8;++i) cpu.Bank[i].pMem=mem;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        SnesDMAChT &ch=dma.m_Channels[0]; ch.dmapx=(Uint8)(mode|indirect); ch.bbadx=port;
        ch.a2ax=indirect?0xaaaa:start; ch.dasx=indirect?start:0x5555;
        dma.ProcessHDMACh(0,1); ppu.Sync(2);
        Uint8 bus=0xe3;
        for(unsigned i=0;i<2;++i) {Uint16 addr=(Uint16)(start+i); if(!SnesDMAC::IsABusForbidden(addr)) bus=mem[addr]; ref.Write8(0x2100|port,bus);}
        Check("scroll HDMA registers",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("scroll HDMA open bus",cpu.uOpenBus,bus);
        Check("scroll HDMA timing",cpu.Cycles,10000-2*SNCPU_CYCLE_SLOW);
        Check("scroll HDMA direct offset",ch.a2ax,indirect?0xaaaa:(Uint16)(start+2));
        Check("scroll HDMA indirect offset",ch.dasx,indirect?(Uint16)(start+2):0x5555);
        ++cases;
    }
    std::printf("Fixed scroll/matrix HDMA: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

// Compare all eight modes to an independent byte-level transfer pattern.
static void CheckHDMAAllModes()
{
    static const unsigned offsets[8][4] = {
        {0,0,0,0}, {0,1,0,1}, {0,0,0,0}, {0,0,1,1},
        {0,1,2,3}, {0,1,0,1}, {0,0,0,0}, {0,0,1,1}
    };
    static const unsigned lengths[8] = {1,2,2,4,4,4,2,4};
    static Uint8 mem[65536], expected[65536];
    unsigned cases=0;
    for (unsigned mode=0; mode<8; ++mode)
    for (unsigned indirect : {0u,0x40u})
    for (unsigned direction : {0u,0x80u})
    for (unsigned port : {0x23u,0x7fu,0x80u,0xffu})
    for (unsigned start : {0u,0x1fffu,0x20ffu,0x2100u,0x7fffu,0xfffeu,0xffffu})
    {
        // A->B: test ordinary queued window writes. Non-PPU ports need
        // their complete I/O handler fixture; B->A below exercises them.
        if (!direction && port != 0x23 &&
            !(port==0x80 && (mode==0 || mode==2 || mode==6) &&
              start+lengths[mode]<=0x2000)) continue;
        for (unsigned i=0;i<sizeof(mem);++i) mem[i]=(Uint8)(i*13+9);
        memcpy(expected,mem,sizeof(mem));
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        SNCpuT cpu={}; cpu.Cycles=10000; cpu.uOpenBus=0xe3;
        for (unsigned i=0;i<8;++i) {
            cpu.Bank[i].pMem=mem;
            cpu.Bank[i].bRAM=direction ? TRUE : FALSE;
        }
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.dmapx=(Uint8)(mode|indirect|direction); ch.bbadx=(Uint8)port;
        ch.a2ax=indirect?0xaaaa:start; ch.dasx=indirect?start:0x5555;
        Uint8 bus=0xe3;
        for(unsigned i=0;i<lengths[mode];++i) {
            const Uint16 addr=(Uint16)(start+i);
            const Uint8 b=(Uint8)(port+offsets[mode][i]);
            if (direction) {
                bus=(b==0x80 && addr<0x2000)?0xff:expected[0x2100u|b];
                if(!SnesDMAC::IsABusForbidden(addr)) expected[addr]=bus;
            } else if (!(b==0x80 && addr<0x2000)) {
                if(!SnesDMAC::IsABusForbidden(addr)) bus=expected[addr];
                ref.Write8(0x2100u|b,bus);
            }
        }
        dma.ProcessHDMACh(0,1); ppu.Sync(2);
        Check("HDMA mode register state",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("HDMA mode A-bus memory",memcmp(mem,expected,sizeof(mem)),0);
        Check("HDMA mode bus",cpu.uOpenBus,bus);
        Check("HDMA mode clocks",cpu.Cycles,10000-lengths[mode]*SNCPU_CYCLE_SLOW);
        Check("HDMA mode direct",ch.a2ax,indirect?0xaaaa:(Uint16)(start+lengths[mode]));
        Check("HDMA mode indirect",ch.dasx,indirect?(Uint16)(start+lengths[mode]):0x5555);
        ++cases;
    }
    std::printf("HDMA mode/direction/address equivalence: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckHDMAWriteFallback()
{
    static Uint8 mem[65536];
    mem[0x8000]=0x12; mem[0x8001]=0x34;
    SnesPPU ppu,ref; TestRender r,rr;
    ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
    ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
    SNCpuT cpu={}; cpu.Cycles=10000;
    for (unsigned i=0;i<8;++i) cpu.Bank[i].pMem=mem;
    cpu.Bank[0x2100 >> SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
    SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
    SnesDMAChT &ch=dma.m_Channels[0];
    ch.dmapx=2; ch.bbadx=0x0d; ch.a2ax=0x8000;
    for (unsigned i=0;i<SNPPU_QUEUE_SIZE;++i)
        Check("HDMA queue full setup",ppu.EnqueueWrite(1,0x2121,(Uint8)i),TRUE);
    ref.Write8(0x2121,(Uint8)(SNPPU_QUEUE_SIZE-1));
    ref.Write8(0x210d,0x12); ref.Write8(0x210d,0x34);
    g_HDMATestPPU=&ppu; g_HDMATestLine=1; g_HDMATestWrites=0;
    dma.ProcessHDMACh(0,1); ppu.Sync(2);
    g_HDMATestPPU=NULL;
    Check("HDMA queue fallback trap count",g_HDMATestWrites,1);
    Check("HDMA queue fallback registers",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
    Check("HDMA queue fallback clock",cpu.Cycles,9984);
    Check("HDMA queue fallback open bus",cpu.uOpenBus,0x34);
    // A synthetic mapped B-bus page follows SNCPUWrite8 semantics too.
    cpu.Bank[0x2100 >> SNCPU_BANK_SHIFT].bRAM=TRUE;
    ch.dmapx=0; ch.bbadx=0x80; ch.a2ax=0x8000;
    dma.ProcessHDMACh(0,2);
    Check("HDMA mapped B-bus write",mem[0x2180],0x12);
    Check("HDMA mapped B-bus open bus",cpu.uOpenBus,0x12);
    Check("HDMA mapped B-bus clock",cpu.Cycles,9976);
    std::printf("HDMA queue-full and mapped B-bus fallback: %s\n",g_Failures?"FAIL":"PASS");
}

static unsigned g_HDMATestReads;
static Int32 g_HDMATestReadCycles[2];
static Uint8 g_HDMATestReadBus[2];
static Uint8 TestHDMAReadTrap(SNCpuT *cpu, Uint32 addr)
{
    unsigned n=g_HDMATestReads++;
    if(n<2) {
        g_HDMATestReadCycles[n]=cpu->Cycles;
        g_HDMATestReadBus[n]=cpu->uOpenBus;
    }
    return (addr&1)?0x34:0x12;
}
// Multiple CGADD/CGDATA groups on the same scanline; compare with the
// byte path at the next observable PPU barrier, including pending writes.
static void CheckCGADDImmediateGuard()
{
    static Uint8 mem[65536];
    mem[0x8000]=0xfe;
    unsigned cases=0;
    for(bool canonical : {false,true})
    for(bool preSync : {false,true})
    for(bool pending : {false,true})
    for(unsigned clock : {1092u,1096u,1104u})
    {
        SnesPPU ppu; TestRender r;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ppu.Write8(0x2121,0x11);
        ppu.Write8(0x2122,0x12);
        if (preSync) ppu.Sync(1);
        if (pending) ppu.EnqueueWrite(1,0x210d,0x77);
        SNCpuT cpu={};cpu.Cycles=10000;
        cpu.Counter[SNCPU_COUNTER_LINE]=10000+clock;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pMem=mem;
        cpu.Bank[0x2100>>SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        SnesDMAC dma; dma.SetCPU(&cpu);dma.SetPPU(&ppu);
        if(canonical) dma.SetCanonicalPPUWrite(SNCPUWrite8);
        SnesDMAChT &ch=dma.m_Channels[0];ch.dmapx=0;ch.bbadx=0x21;ch.a2ax=0x8000;
        dma.ProcessHDMACh(0,1);
        const bool fast=canonical && preSync && !pending && clock>=1096;
        Check("CGADD guard queue state",ppu.NeedsSync(1),!fast);
        Check("CGADD guard immediate address",ppu.GetRegs()->cgadd.w,fast?0x1fc:0x23);
        ppu.Sync(1);
        Check("CGADD after barrier",ppu.GetRegs()->cgadd.w,0x1fc);
        Check("CGADD clocks",cpu.Cycles,9992);
        ++cases;
    }
    std::printf("HDMA CGADD immediate guard: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckHDMACGADD()
{
    static Uint8 mem[65536];
    unsigned cases=0;
    for (bool canonical : {false,true})
    for (bool preSync : {false,true})
    for (bool pending : {false,true})
    for (unsigned clock : {80u,1088u,1096u,1104u,1336u,1340u,1360u})
    for (unsigned mode : {3u,7u})
    for (unsigned addr : {0u,255u})
    {
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        for (SnesPPU *p : {&ppu,&ref}) {
            p->Write8(0x2100,0xf);
            p->Write8(0x2121,0x42);
            p->Write8(0x2122,0x99); // deliberately odd phase
            if (preSync) p->Sync(1);
            if (pending) p->EnqueueWrite(1,0x210d,0x77);
        }
        r.uInternalCGRAMAddress=rr.uInternalCGRAMAddress=0x61;
        SNCpuT cpu={}; cpu.Cycles=10000;
        cpu.Counter[SNCPU_COUNTER_LINE]=10000+clock;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pMem=mem;
        cpu.Bank[0x2100>>SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        if (canonical) dma.SetCanonicalPPUWrite(SNCPUWrite8);
        g_HDMATestPPU=&ppu; g_HDMATestLine=1; g_HDMATestWrites=0;
        for (unsigned j=0;j<3;++j) {
            const unsigned base=0x8000+j*4;
            mem[base]=(Uint8)(addr+1); mem[base+1]=(Uint8)addr;
            mem[base+2]=(Uint8)(j*33+8); mem[base+3]=(Uint8)(j*17+0x80);
            SnesDMAChT &ch=dma.m_Channels[j];
            ch.dmapx=(Uint8)mode; ch.bbadx=0x21; ch.a2ax=base;
            dma.ProcessHDMACh(j,1);
            ref.EnqueueWrite(1,0x2121,mem[base]);
            ref.EnqueueWrite(1,0x2121,mem[base+1]);
            for(unsigned k=2;k<4;++k) {
                ref.Sync(1);
                unsigned c=clock+(j*4+k)*8;
                ref.WriteTimed(0x2122,mem[base+k],1,c>1363?1363:c);
            }
            Check("CGADD state after data barrier",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
            Check("CGADD palette after data barrier",memcmp(ppu.GetCGData(),ref.GetCGData(),512),0);
            Check("CGADD source pointer",ch.a2ax,base+4);
            Check("CGADD final bus",cpu.uOpenBus,mem[base+3]);
            Check("CGADD per-channel clocks",cpu.Cycles,10000-(j+1)*32);
        }
        ppu.Sync(1); ref.Sync(1); g_HDMATestPPU=NULL;
        Check("CGADD renderer calls",r.uCGRAMCalls,rr.uCGRAMCalls);
        ++cases;
    }
    std::printf("HDMA multi-palette CGADD: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckHDMAScrollDirect()
{
    static Uint8 mem[65536];
    const Uint8 offsets[8][4] = {
        {0,0,0,0},{0,1,0,1},{0,0,0,0},{0,0,1,1},
        {0,1,2,3},{0,1,0,1},{0,0,0,0},{0,0,1,1}};
    unsigned cases=0;
    for(unsigned mode=1;mode<8;++mode)
    for(unsigned port : {0x0du,0x0fu,0x11u,0x1bu,0x1du,0x23u,0x26u,0x2fu})
    for(bool canonical : {false,true})
    for(bool presync : {false,true})
    for(bool pending : {false,true})
    for(unsigned clock : {1092u,1096u,1336u,1360u})
    {
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        if (presync) ppu.Sync(1);
        if (pending) {
            ppu.EnqueueWrite(1,0x210d,0x77);
            ref.Write8(0x210d,0x77);
        }
        SNCpuT cpu={}; cpu.Cycles=10000;
        cpu.Counter[SNCPU_COUNTER_LINE]=10000+clock;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pMem=mem;
        cpu.Bank[0x2100>>SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        if(canonical) dma.SetCanonicalPPUWrite(SNCPUWrite8);
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.dmapx=mode; ch.bbadx=port; ch.a2ax=0x8000;
        unsigned n=(mode==1||mode==2||mode==6)?2:4;
        for(unsigned i=0;i<n;++i) {
            mem[0x8000+i]=(Uint8)(0x19+i*71);
            ref.Write8(0x2100|(port+offsets[mode][i]),mem[0x8000+i]);
        }
        dma.ProcessHDMACh(0,1);
        const bool fast=canonical && presync && !pending &&
            clock>=1096 && clock<=1360-(n-1)*8;
        Check("scroll direct guard",ppu.NeedsSync(1),!fast);
        ppu.Sync(1);
        Check("scroll direct regs/latches",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("scroll direct bus",cpu.uOpenBus,mem[0x8000+n-1]);
        Check("scroll direct pointer",ch.a2ax,0x8000+n);
        Check("scroll direct clocks",cpu.Cycles,10000-n*8);
        ++cases;
    }
    std::printf("HDMA direct register guards/latches: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckHDMAMappedGroup()
{
    static Uint8 mem[65536];
    unsigned cases=0;
    for(unsigned mode : {1u,3u,4u,5u,7u})
    for(unsigned port : {0x0du,0x1bu,0x23u})
    for(unsigned freeSlots : {0u,1u,2u,3u,4u,5u})
    for(unsigned start : {0x8000u,0x9ffeu,0xffffu})
    {
        static const unsigned offsets[8][4] = {
            {0,0,0,0},{0,1,0,1},{0,0,0,0},{0,0,1,1},
            {0,1,2,3},{0,1,0,1},{0,0,0,0},{0,0,1,1}};
        unsigned n=mode==1?2:4;
        SnesPPU ppu,ref; TestRender r,rr;
        ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        ref.SetPPURender(&rr); rr.SetPPU(&ref); ref.Reset();
        SNCpuT cpu={}; cpu.Cycles=10000;
        for(unsigned i=0;i<8;++i) cpu.Bank[i].pMem=mem;
        cpu.Bank[0x2100>>SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        SnesDMAChT &ch=dma.m_Channels[0]; ch.dmapx=mode; ch.bbadx=port; ch.a2ax=start;
        for(unsigned i=0;i<SNPPU_QUEUE_SIZE-freeSlots;++i) {
            ppu.EnqueueWrite(1,0x2121,(Uint8)i);
            ref.Write8(0x2121,(Uint8)i);
        }
        for(unsigned i=0;i<n;++i) {
            mem[(Uint16)(start+i)]=(Uint8)(0x12+0x31*i);
            ref.Write8(0x2100| (port+offsets[mode][i]),mem[(Uint16)(start+i)]);
        }
        g_HDMATestPPU=&ppu; g_HDMATestLine=1; g_HDMATestWrites=0;
        dma.ProcessHDMACh(0,1); ppu.Sync(2); g_HDMATestPPU=NULL;
        Check("mapped group regs",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("mapped group clocks",cpu.Cycles,10000-n*8);
        Check("mapped group pointer",ch.a2ax,(Uint16)(start+n));
        Check("mapped group bus",cpu.uOpenBus,mem[(Uint16)(start+n-1)]);
        ++cases;
    }
    std::printf("HDMA mapped group/full/wrap: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckHDMAPairFallback()
{
    static Uint8 mem[65536];mem[0x8000]=0x12;mem[0x8001]=0x34;
    unsigned cases=0;
    for(bool trapped:{false,true})
    for(unsigned freeSlots:{0u,1u,2u,3u})
    {
        SnesPPU ppu,ref;TestRender r,rr;ppu.SetPPURender(&r);r.SetPPU(&ppu);ppu.Reset();
        ref.SetPPURender(&rr);rr.SetPPU(&ref);ref.Reset();
        SNCpuT cpu={};cpu.Cycles=10000;cpu.uOpenBus=0x77;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pMem=trapped?NULL:mem;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pReadTrapFunc=TestHDMAReadTrap;
        cpu.Bank[0x2100>>SNCPU_BANK_SHIFT].pWriteTrapFunc=SNCPUWrite8;
        SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.dmapx=2;ch.bbadx=0x0d;ch.a2ax=0x8000;
        unsigned prefill=SNPPU_QUEUE_SIZE-freeSlots;
        for(unsigned j=0;j<prefill;++j)
            Check("HDMA pair queue setup",ppu.EnqueueWrite(1,0x2121,(Uint8)j),TRUE);
        ref.Write8(0x2121,(Uint8)(prefill-1));
        ref.Write8(0x210d,0x12);ref.Write8(0x210d,0x34);
        g_HDMATestPPU=&ppu;g_HDMATestLine=1;g_HDMATestWrites=g_HDMATestReads=0;
        dma.ProcessHDMACh(0,1);ppu.Sync(2);g_HDMATestPPU=NULL;
        Check("HDMA pair register ordering",memcmp(ppu.GetRegs(),ref.GetRegs(),sizeof(SnesPPURegsT)),0);
        Check("HDMA pair clocks",cpu.Cycles,9984);
        Check("HDMA pair final bus",cpu.uOpenBus,0x34);
        Check("HDMA pair offset",ch.a2ax,0x8002);
        Check("HDMA pair source traps",g_HDMATestReads,trapped?2:0);
        Check("HDMA pair queue fallback writes",g_HDMATestWrites,freeSlots<2?1:0);
        if(trapped) {
            Check("first read clock",g_HDMATestReadCycles[0],10000);
            Check("second read clock",g_HDMATestReadCycles[1],9992);
            Check("first read bus",g_HDMATestReadBus[0],0x77);
            Check("second read bus",g_HDMATestReadBus[1],0x12);
        }
        ++cases;
    }
    std::printf("HDMA pair near-full/trapped fallback: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckDMASyncAlignment()
{
    unsigned cases=0;
    for (unsigned speed : {0u,6u,8u,12u,255u})
    for (Uint32 clocks : {0u,1u,2u,6u,8u,12u,18u,65535u,0xffffffffu})
    {
        unsigned actual = (speed==6 || speed==12) ? speed : 8;
        Check("DMA end alignment", SnesDMAC::CalcEndSync(clocks,speed),
              actual - (clocks % actual));
        Check("DMA start alignment",SnesDMAC::CalcStartSync(clocks),
              8u-(clocks % 8u));
        ++cases;
    }
    std::printf("DMA alignment: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

// Independent table oracle: $01-$80 transfer once then wait, $81-$ff
// transfer on each line; $00 terminates. See SNESdev DMA register docs.
static void CheckHDMATableCounters()
{
    static Uint8 mem[65536];
    unsigned cases=0, scanlines=0;
    for (unsigned indirect : {0u,0x40u})
    for (unsigned counter=1;counter<=255;++counter)
    {
        memset(mem,0,sizeof mem);
        const unsigned lines=counter==0x80?128:(counter&0x7f);
        const bool repeat=counter>0x80;
        const unsigned xfers=repeat?lines:1;
        const unsigned table=0x1000, data=0x1800;
        mem[table]=(Uint8)counter;
        if (indirect) {
            mem[table+1]=(Uint8)data;mem[table+2]=(Uint8)(data>>8);
            mem[table+3]=0;mem[table+4]=0x5a;
            for(unsigned j=0;j<xfers;++j) mem[data+j]=(Uint8)(j+1);
        } else {
            for(unsigned j=0;j<xfers;++j) mem[table+1+j]=(Uint8)(j+1);
            mem[table+1+xfers]=0;
        }
        SnesPPU ppu;TestRender r;ppu.SetPPURender(&r);r.SetPPU(&ppu);ppu.Reset();
        SNCpuT cpu={};
        for(unsigned j=0;j<8;++j){cpu.Bank[j].pMem=mem;cpu.Bank[j].uBankCycle=8;}
        SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);dma.SetHDMAEnable(1);
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.dmapx=(Uint8)indirect;ch.bbadx=0x0d;ch.a1tx=table;
        cpu.Cycles=10000;cpu.Counter[SNCPU_COUNTER_TOTAL]=10000;
        dma.BeginHDMA();
        Check("HDMA initial table pointer",ch.a2ax,table+(indirect?3:1));
        Check("HDMA initial counter",ch.ntlrx,counter);
        Check("HDMA init clocks",cpu.Cycles,10000-(indirect?48:32));
        if (indirect) Check("HDMA initial indirect pointer",ch.dasx,data);
        unsigned done=0;
        for(unsigned line=0;line<lines;++line)
        {
            const bool transfer=repeat || line==0;
            const bool last=line+1==lines;
            done+=transfer;
            cpu.Cycles=10000;cpu.Counter[SNCPU_COUNTER_TOTAL]=10000;
            dma.ProcessHDMA(line);
            const unsigned clocks=8+8+8+(transfer?8:0)+(last&&indirect?8:0)+8;
            Check("HDMA per-line clocks",cpu.Cycles,10000-clocks);
            Check("HDMA table pointer",ch.a2ax,table+(indirect?3:1+done)+(last?(indirect?2:1):0));
            Check("HDMA line counter",ch.ntlrx,last?0:(Uint8)(counter-line-1));
            Check("HDMA completion bit",dma.m_HDMAEnded&1,last?1:0);
            if(indirect) Check("HDMA indirect pointer",ch.dasx,last?0x5a00:data+done);
            ++scanlines;
        }
        // Rewriting the enable bit cannot revive a completed channel.
        dma.SetHDMAEnable(0);dma.SetHDMAEnable(1);
        cpu.Cycles=10000;
        dma.ProcessHDMA(lines);
        Check("HDMA ended channel stays idle",cpu.Cycles,10000);
        ++cases;
    }
    std::printf("HDMA repeat/stop/table oracle: %u cases, %u scanlines %s\n",
                cases,scanlines,g_Failures?"FAIL":"PASS");
}

static void CheckHDMACompaction()
{
    static Uint8 mem[65536];
    memset(mem,0,sizeof(mem));
    SnesPPU ppu; TestRender r;ppu.SetPPURender(&r);r.SetPPU(&ppu);ppu.Reset();
    SNCpuT cpu={};cpu.Cycles=10000;
    for(unsigned j=0;j<8;++j){cpu.Bank[j].pMem=mem;cpu.Bank[j].uBankCycle=8;}
    SnesDMAC dma;dma.SetCPU(&cpu);dma.SetPPU(&ppu);dma.SetHDMAEnable(0xff);
    for(unsigned ch=0;ch<8;++ch) {
        const unsigned table=0x1000+ch*32;
        mem[table]=(Uint8)(ch ? 0x80|ch : 0);
        for(unsigned j=0;j<ch;++j)mem[table+1+j]=(Uint8)(ch*13+j);
        dma.m_Channels[ch].a1tx=table;
        dma.m_Channels[ch].bbadx=0x0d;
    }
    for(unsigned frame=0;frame<2;++frame) {
        dma.BeginHDMA();
        Check("HDMA compact init",dma.m_HDMAEnded,1);
#if SNESDMAC_HDMA_ACTIVE_LIST
        Check("HDMA compact init list",dma.m_HDMAActiveCount,7);
#endif
        for(unsigned line=1;line<=7;++line) {
            cpu.Cycles=10000;cpu.Counter[SNCPU_COUNTER_TOTAL]=10000;
            dma.ProcessHDMA(line);ppu.Sync(line);
            const unsigned ended=(1u<<(line+1))-1u;
            Check("HDMA compact ended",dma.m_HDMAEnded,ended);
#if SNESDMAC_HDMA_ACTIVE_LIST
            Check("HDMA compact count",dma.m_HDMAActiveCount,7-line);
            for(unsigned k=0;k<7-line;++k)
                Check("HDMA compact order",dma.m_HDMAActiveList[k],line+1+k);
#endif
            // Rewriting enable must not re-admit channels that ended.
            dma.SetHDMAEnable(0);dma.SetHDMAEnable(0xff);
#if SNESDMAC_HDMA_ACTIVE_LIST
            Check("HDMA compact enable rewrite",dma.m_HDMAActiveCount,7-line);
#endif
        }
    }
    std::printf("HDMA staggered channel retirement/restart: %s\n",g_Failures?"FAIL":"PASS");
}

static void CheckHDMAArbitration()
{
    static Uint8 mem[65536];
    unsigned cases=0;
    for (bool init : {false,true})
    for (bool transfer : {false,true})
    for (bool ended : {false,true})
    for (unsigned mdma : {1u,3u,2u})
    {
        if (init && ended) continue; // frame init clears ended state
        memset(mem,0,sizeof(mem)); mem[0x100]=0x82; mem[0x101]=0x55;
        SnesPPU ppu; TestRender r; ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
        SNCpuT cpu={}; cpu.Cycles=10000; cpu.uSignal=SNCPU_SIGNAL_DMA|SNCPU_SIGNAL_NMIEDGE;
        for (unsigned i=0;i<8;++i) {cpu.Bank[i].pMem=mem; cpu.Bank[i].uBankCycle=8;}
        SnesDMAC dma; dma.SetCPU(&cpu); dma.SetPPU(&ppu);
        dma.SetHDMAEnable(1);
        dma.SetMDMAEnable((Uint8)mdma);
        dma.m_MDMAStartedMask=(Uint8)mdma;
        dma.m_bDMATimingActive=TRUE;
        dma.m_uDMAClockCounter=16;
        SnesDMAChT &ch=dma.m_Channels[0];
        ch.bbadx=0x0d; ch.a1tx=0x100; ch.a2ax=0x101;
        ch.ntlrx=0x82; ch.dasx=0xa5a5;
        dma.m_HDMADoTransfer=transfer?1:0;
        dma.m_HDMAEnded=ended?1:0;
        if (init) dma.BeginHDMA(); else dma.ProcessHDMA(1);
        const unsigned remain=ended?mdma:(mdma&~1u);
        const bool cancelledAll=remain==0;
        Check("HDMA arbitration remaining MDMA",dma.GetMDMAEnable(),remain);
        Check("HDMA arbitration started mask",dma.m_MDMAStartedMask,remain);
        Check("HDMA arbitration CPU signal",cpu.uSignal,
              SNCPU_SIGNAL_NMIEDGE|(cancelledAll?0:SNCPU_SIGNAL_DMA));
        Check("HDMA arbitration timing owner",dma.m_bDMATimingActive,!cancelledAll);
        const unsigned clocks=ended?0:(16+(!init&&transfer?8:0));
        Check("HDMA arbitration clocks",cpu.Cycles,10000-clocks-(cancelledAll?8:0));
        Check("HDMA arbitration DMA clock counter",dma.m_uDMAClockCounter,
              cancelledAll?0:16+clocks);
        Check("HDMA arbitration address",ch.a1tx,0x100);
        Check("HDMA arbitration count",ch.dasx,0xa5a5);
        ++cases;
    }
    std::printf("MDMA/HDMA channel arbitration: %u cases %s\n",cases,g_Failures?"FAIL":"PASS");
}

static void CheckSyncGuard()
{
    SnesPPU ppu; TestRender r; ppu.SetPPURender(&r); r.SetPPU(&ppu); ppu.Reset();
    Check("initial line pending",ppu.NeedsSync(0),TRUE);
    ppu.Sync(0);
    Check("already synchronized",ppu.NeedsSync(0),FALSE);
    ppu.EnqueueWrite(0,0x2100,0x8f);
    Check("same-line queue pending",ppu.NeedsSync(0),TRUE);
    ppu.Sync(0);
    Check("same-line queue flushed",ppu.GetRegs()->inidisp,0x8f);
    Check("next line pending",ppu.NeedsSync(1),TRUE);
    ppu.EndFrame();
    Check("vblank empty",ppu.NeedsSync(225),FALSE);
    ppu.EnqueueWrite(225,0x2100,0x0f);
    Check("vblank queue pending",ppu.NeedsSync(225),TRUE);
    ppu.Sync(225);
    Check("vblank write flushed",ppu.GetRegs()->inidisp,0x0f);
}

int main(int argc, char **argv)
{
	CheckFixedPortDMA();
    CheckFixedCGRAMHDMA();
    CheckFixedScrollHDMA();
    CheckHDMAAllModes();
    CheckHDMAWriteFallback();
    CheckHDMAPairFallback();
    CheckCGADDImmediateGuard();
    CheckHDMACGADD();
    CheckHDMAMappedGroup();
    CheckHDMAScrollDirect();
    CheckCGRAMBulkEquivalence();
    CheckHDMAArbitration();
    CheckDMASyncAlignment();
    CheckHDMATableCounters();
    CheckHDMACompaction();
    CheckMode7Mosaic();
    CheckSyncGuard();
    if (argc == 2 && !std::strcmp(argv[1], "--vram-hotpath"))
	{
        CheckOAMBulkEquivalence();
		CheckVRAMBlockEquivalence();
		CheckUnchangedVRAMWrites();
		CheckVRAMWidePrefix();
		std::puts(g_Failures ? "FAIL VRAM hotpath" : "VRAM hotpath PASS");
		return g_Failures ? 1 : 0;
	}
	SnesPPU ppu;
	TestRender render;
	Uint8 *pOAM;

	CheckOAMBulkEquivalence();
	CheckVRAMBlockEquivalence();
	CheckUnchangedVRAMWrites();
	CheckVRAMWidePrefix();
	CheckScrollAndMode7Latches();
	CheckActiveDisplayMemoryPorts();
	CheckMode4VRAMAddressDataDMA();
	CheckReadRegisterSemantics();
	CheckBlockedVRAMAndWindows();

	ppu.SetPPURender(&render);
	render.SetPPU(&ppu);
	ppu.Reset();
	pOAM = (Uint8 *)ppu.GetOAM();

	// CGRAM commits only after the high byte and stores 15-bit colors.
	render.ClearStats();
	ppu.Write8(0x2121, 0x00);
	ppu.WriteCGDATA(0x34);
	Check("CGRAM low byte remains latched", ppu.GetCG(0), 0x0000);
	Check("CGRAM low byte has no host update", render.uCGRAMCalls, 0);
	ppu.WriteCGDATA(0x92);
	Check("CGRAM pair commits 15-bit color", ppu.GetCG(0), 0x1234);
	Check("CGRAM pair host update", render.uCGRAMCalls, 1);
	Check("CGRAM update address", render.uLastCGRAMAddress, 0);
	Check("CGRAM update data", render.uLastCGRAMData, 0x1234);
	ppu.Write8(0x2121, 0x00);
	ppu.WriteCGDATA(0x34);
	ppu.WriteCGDATA(0x12);
	Check("CGRAM unchanged write elided", render.uCGRAMCalls, 1);

	// OAMADDL must not discard the high-table bit selected by OAMADDH.
	ppu.Write8(0x2103, 0x01);
	ppu.Write8(0x2102, 0x12);
	Check("OAMADDL preserves bit 9", ppu.GetRegs()->oamaddr.w, 0x224);
	Check("OAM base preserves bit 9", ppu.GetRegs()->oamaddrlatch.w, 0x224);

	// The base written through $2102/$2103 is not the current address that
	// $2104 advances. Writing either address register reloads the current
	// address from the two last register halves.
	ppu.Write8(0x2103, 0x00);
	ppu.Write8(0x2102, 0x20);
	ppu.WriteOAMDATA(0x11);
	ppu.WriteOAMDATA(0x22);
	Check("OAM current advances away from base", ppu.GetRegs()->oamaddr.w, 0x42);
	Check("OAM base does not advance", ppu.GetRegs()->oamaddrlatch.w, 0x40);
	ppu.Write8(0x2103, 0x80);
	Check("OAMADDH reloads base low bits", ppu.GetRegs()->oamaddr.w, 0x8040);
	Check("OAMADDH updates base", ppu.GetRegs()->oamaddrlatch.w, 0x8040);
	Check("OAMADDH reloads first object", ppu.GetRegs()->oampri.w, 0x10);
	ppu.WriteOAMDATA(0x33);
	ppu.WriteOAMDATA(0x44);
	ppu.EndFrame();
	Check("VBlank reloads OAM base", ppu.GetRegs()->oamaddr.w, 0x8040);
	Check("VBlank reloads first object", ppu.GetRegs()->oampri.w, 0x10);

	// Low OAM commits an even/odd pair only when the odd byte arrives.
	ppu.Write8(0x2103, 0x00);
	ppu.Write8(0x2102, 0x00);
	ppu.WriteOAMDATA(0x12);
	Check("low OAM even byte stays latched", pOAM[0], 0x00);
	Check("low OAM increments after even", ppu.GetRegs()->oamaddr.w, 0x01);
	ppu.WriteOAMDATA(0x34);
	Check("low OAM commits latched byte", pOAM[0], 0x12);
	Check("low OAM commits odd byte", pOAM[1], 0x34);

	ppu.Write8(0x2102, 0x00);
	ppu.WriteOAMDATA(0xAA);
	ppu.Write8(0x2102, 0x01);
	Check("address reset discards unpaired byte", pOAM[0], 0x12);

	// High OAM writes immediately and mirrors every 32 logical bytes.
	ppu.Write8(0x2102, 0x00);
	ppu.Write8(0x2103, 0x01);
	ppu.WriteOAMDATA(0xA5);
	Check("high OAM direct write", ppu.GetOAM()->ObjEx[0], 0xA5);
	ppu.Write8(0x2102, 0x10);
	ppu.WriteOAMDATA(0x5A);
	Check("high OAM mirror", ppu.GetOAM()->ObjEx[0], 0x5A);
	ppu.Write8(0x2102, 0x10);
	Check("high OAM mirrored read", ppu.ReadOAMDATA(), 0x5A);

	// Priority rotation follows the current byte address as the port advances.
	ppu.Write8(0x2102, 0x00);
	ppu.Write8(0x2103, 0x80);
	ppu.WriteOAMDATA(0x01);
	ppu.WriteOAMDATA(0x02);
	ppu.WriteOAMDATA(0x03);
	ppu.WriteOAMDATA(0x04);
	Check("priority address advances", ppu.GetRegs()->oamaddr.w, 0x8004);
	Check("priority first object advances", ppu.GetRegs()->oampri.w, 1);
	ppu.Write8(0x2103, 0x00);
	Check("priority rotation disabled", ppu.GetRegs()->oampri.w, 0);

	// The optimized full-frame OAM DMA must match byte-port semantics.
	{
		SnesPPU reference;
		TestRender referenceRender;
		Uint8 data[sizeof(SnesOAMT)];
		int i;

		reference.SetPPURender(&referenceRender);
		referenceRender.SetPPU(&reference);
		reference.Reset();
		ppu.Reset();
		for (i = 0; i < (int)sizeof(data); i++)
			data[i] = (Uint8)(i * 37 + 11);

		for (i = 0; i < (int)sizeof(data); i++)
			reference.WriteOAMDATA(data[i]);
		ppu.WriteOAMBlock(data, sizeof(data));

		Check("OAM DMA data",
		      std::memcmp(ppu.GetOAM(), reference.GetOAM(), sizeof(SnesOAMT)), 0);
		Check("OAM DMA address", ppu.GetRegs()->oamaddr.w,
		      reference.GetRegs()->oamaddr.w);
		Check("OAM DMA priority", ppu.GetRegs()->oampri.w,
		      reference.GetRegs()->oampri.w);
	}

	// Common mode-1 VRAM DMA writes consecutive low/high byte pairs.
	{
		const Uint8 data[] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
		ppu.Reset();
		ppu.Write8(0x2100, 0x80); // VRAM DMA requires forced blank or VBlank.
		render.ClearStats();
		ppu.Write8(0x2115, 0x80); // increment by one after $2119
		ppu.Write8(0x2116, 0x34);
		ppu.Write8(0x2117, 0x12);
		ppu.WriteVMDATABlock(data, sizeof(data));
		Check("VRAM block word 0", ppu.GetVramPtr(0x1234)[0], 0x2211);
		Check("VRAM block word 1", ppu.GetVramPtr(0x1235)[0], 0x4433);
		Check("VRAM block word 2", ppu.GetVramPtr(0x1236)[0], 0x6655);
		Check("VRAM block address", ppu.GetRegs()->vmaddr.w, 0x1237);
		Check("VRAM writes preserve read buffer", ppu.GetRegs()->vmreadlatch.w, 0x0000);
		Check("VRAM block range calls", render.uRangeCalls, 1);
		Check("VRAM block invalidate address", render.uFirstAddress, 0x1234);
		Check("VRAM block invalidate words", render.nLastWords, 3);
	}

	// Physical VRAM wraps every $8000 words while VMADDR remains 16-bit.
	{
		const Uint8 data[] = {0xAA, 0xBB, 0xCC, 0xDD};
		ppu.Reset();
		ppu.Write8(0x2100, 0x80); // VRAM DMA requires forced blank or VBlank.
		ppu.Write8(0x2115, 0x80);
		ppu.Write8(0x2116, 0xFF);
		ppu.Write8(0x2117, 0x7F);
		ppu.WriteVMDATABlock(data, sizeof(data));
		Check("VRAM block last word", ppu.GetVramPtr(0x7FFF)[0], 0xBBAA);
		Check("VRAM block wrapped word", ppu.GetVramPtr(0x0000)[0], 0xDDCC);
		Check("VRAM wrapped address", ppu.GetRegs()->vmaddr.w, 0x8001);
	}

	// An odd byte count ends on the low port without a high-port increment.
	{
		const Uint8 data[] = {0xAA, 0xBB, 0xCC};
		ppu.Reset();
		ppu.Write8(0x2100, 0x80); // VRAM DMA requires forced blank or VBlank.
		ppu.Write8(0x2115, 0x80);
		ppu.Write8(0x2116, 0x20);
		ppu.Write8(0x2117, 0x00);
		ppu.WriteVMDATABlock(data, sizeof(data));
		Check("VRAM odd pair", ppu.GetVramPtr(0x20)[0], 0xBBAA);
		Check("VRAM odd low byte", ppu.GetVramPtr(0x21)[0], 0x00CC);
		Check("VRAM odd address", ppu.GetRegs()->vmaddr.w, 0x21);
	}

	// Non-linear increment modes retain the exact per-port fallback path.
	{
		const Uint8 data[] = {0x12, 0x34};
		ppu.Reset();
		ppu.Write8(0x2100, 0x80); // VRAM DMA requires forced blank or VBlank.
		render.ClearStats();
		ppu.Write8(0x2115, 0x00); // increment after $2118
		ppu.Write8(0x2116, 0x30);
		ppu.Write8(0x2117, 0x00);
		ppu.WriteVMDATABlock(data, sizeof(data));
		Check("VRAM low-increment low", ppu.GetVramPtr(0x30)[0], 0x0012);
		Check("VRAM low-increment high", ppu.GetVramPtr(0x31)[0], 0x3400);
		Check("VRAM low-increment address", ppu.GetRegs()->vmaddr.w, 0x31);
		Check("VRAM low-increment preserves read buffer", ppu.GetRegs()->vmreadlatch.w, 0x0000);
		Check("VRAM low-increment invalidates both", render.uSingleCalls, 2);
		Check("VRAM low-increment first invalidation", render.uFirstAddress, 0x30);
		Check("VRAM low-increment last invalidation", render.uLastAddress, 0x31);
	}

	// $2139/$213A expose the word prefetch buffer, not VMADDR directly.
	// The incrementing port reloads the current word before incrementing,
	// which is why sequential software performs one dummy access first.
	{
		ppu.Reset();
		ppu.GetVramPtr(0x10)[0] = 0x2211;
		ppu.GetVramPtr(0x11)[0] = 0x4433;
		ppu.Write8(0x2115, 0x80); // increment on high read
		ppu.Write8(0x2116, 0x10);
		ppu.Write8(0x2117, 0x00);
		Check("VRAM prefetched low", ppu.Read8(0x2139), 0x11);
		Check("VRAM prefetched high", ppu.Read8(0x213A), 0x22);
		Check("VRAM read address increments", ppu.GetRegs()->vmaddr.w, 0x11);
		Check("VRAM dummy low repeats", ppu.Read8(0x2139), 0x11);
		Check("VRAM dummy high repeats", ppu.Read8(0x213A), 0x22);
		Check("VRAM next word low", ppu.Read8(0x2139), 0x33);
		Check("VRAM next word high", ppu.Read8(0x213A), 0x44);

		ppu.Write8(0x2115, 0x00); // increment on low read
		ppu.Write8(0x2116, 0x10);
		ppu.Write8(0x2117, 0x00);
		Check("VRAM low-increment first low", ppu.Read8(0x2139), 0x11);
		Check("VRAM low-increment first high", ppu.Read8(0x213A), 0x22);
		Check("VRAM low-increment dummy low", ppu.Read8(0x2139), 0x11);
		Check("VRAM low-increment next high", ppu.Read8(0x213A), 0x44);
	}

	std::printf(g_Failures ? "FAIL (%d)\n" : "PASS\n", g_Failures);
	return g_Failures ? 1 : 0;
}
