/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements sndma behavior for the SNES emulation core.
 */

#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "types.h"
#include "console.h"
#include "prof.h"
extern "C" {
#include "sncpu.h"
};
#include "sndma.h"
#include "snppu.h"
#include "snsdd1.h"
#include "snsa1.h"
#include "sndbglog.h"

#define SNESDMA_DEBUG 0

static const Uint8	_SNDma_MDMATransfer[8][4]=
{
	// 000 1-address
	{0,0,0,0},
	// 001 2-address (l,h)
	{0,1,0,1},
	// 010 1-address
	{0,0,0,0},
	// 011 2-address (l,l,h,h)
	{0,0,1,1},
	// 100 4-address (l,h,l,h)
	{0,1,2,3},
	// 101 4-address (l,h,l,h)
	{0,1,0,1},
	// 110 4-address (l,h,l,h)
	{0,0,0,0},
	// 111 4-address (l,h,l,h)
	{0,0,1,1},
};

static const Uint8 _SNDma_HDMABytes[8] =
{
	1, 2, 2, 4, 4, 4, 2, 4
};

static const Int8 _SNDma_MDMAInc[4] =
{
	1, 0, -1, 0
};

static _INLINE Uint8 SnesHDMARead8(SNCpuT *pCPU, Uint32 uAddr);

SnesDMAC::SnesDMAC()
{
	memset(m_Channels, 0, sizeof(m_Channels));
	m_MDMAEnable = 0;
	m_HDMAEnable = 0;
	m_HDMAEnded = 0;
	m_HDMADoTransfer = 0;
#if SNESDMAC_HDMA_ACTIVE_LIST
	m_HDMAActiveCount = 0;
	memset(m_HDMAActiveList, 0, sizeof(m_HDMAActiveList));
#endif
	m_MDMAStartedMask = 0;
	m_bDMATimingActive = FALSE;
	m_uDMAClockCounter = 0;
	m_uVideoLine = 0;
	m_pCPU = NULL;
	m_pPPU = NULL;
    m_pCanonicalPPUWrite = NULL;
    m_pWorkRAM = NULL;
    m_pWorkRAMAddress = NULL;
    m_pCartVRAMSource = NULL;
	m_pSDD1 = NULL;
	m_pSA1 = NULL;
}

inline void SnesDMAC::ConsumeMasterClocks(Int32 nClocks)
{
	if (nClocks <= 0)
		return;
	m_pCPU->Cycles -= nClocks;
	if (m_bDMATimingActive)
		m_uDMAClockCounter += (Uint32)nClocks;
}

Uint32 SnesDMAC::GetPausedCpuSpeed() const
{
	if (!m_pCPU)
		return SNCPU_CYCLE_SLOW;
	Uint32 uPC = m_pCPU->Regs.rPC & 0xFFFFFFu;
	Uint32 uSpeed = m_pCPU->Bank[uPC >> SNCPU_BANK_SHIFT].uBankCycle;
	if (uSpeed != 6u && uSpeed != 8u && uSpeed != 12u)
		uSpeed = SNCPU_CYCLE_SLOW;
	return uSpeed;
}

void SnesDMAC::BeginDMATiming()
{
	if (m_bDMATimingActive || !m_pCPU)
		return;
	m_bDMATimingActive = TRUE;
	m_uDMAClockCounter = 0;
	/* After the CPU pause, DMA waits until the next 8-master-clock boundary.
	   Since S-CPU clocks are even this is the documented 2/4/6/8 clocks. */
	ConsumeMasterClocks((Int32)CalcStartSync(
		(Uint32)SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_TOTAL)));
}

void SnesDMAC::EndDMATiming()
{
	if (!m_bDMATimingActive)
		return;
	/* Resume on the next boundary of the CPU clock that was paused. */
	ConsumeMasterClocks((Int32)CalcEndSync(
		m_uDMAClockCounter, GetPausedCpuSpeed()));
	m_bDMATimingActive = FALSE;
	m_uDMAClockCounter = 0;
}

Bool SnesDMAC::IsABusForbidden(Uint32 uAddr)
{
	// System banks are precisely those with bank bit 6 clear.
	if (uAddr & 0x400000u)
		return FALSE;
	Uint32 uLow = uAddr & 0xFFFF;
	if (uLow >= 0x2100 && uLow <= 0x21FF)
		return TRUE;
	if ((uLow >= 0x4000 && uLow <= 0x41FF) ||
	    (uLow >= 0x4200 && uLow <= 0x421F) ||
	    (uLow >= 0x4300 && uLow <= 0x437F))
		return TRUE;
	return FALSE;
}

/* Only mapped, side-effect-free A-bus spans can be staged ahead of the
   B-bus writes. A DMA burst is at most 256 bytes, so a boundary needs at
   most two mapping checks. System I/O restrictions apply to the whole
   span, including the decrement and 16-bit bank-wrap cases. */
static _INLINE Bool DMAAllowedSpan(Uint32 addr, Uint32 count)
{
    if (addr & 0x400000u) return TRUE;
    const Uint32 lo = addr & 0xffffu;
    const Uint32 hi = lo + count - 1u;
    if (lo >= 0x4380u || hi < 0x2100u) return TRUE;
    return !(lo <= 0x21ffu && hi >= 0x2100u) &&
           !(lo <= 0x41ffu && hi >= 0x4000u) &&
           !(lo <= 0x421fu && hi >= 0x4200u) &&
           !(lo <= 0x437fu && hi >= 0x4300u);
}

/* Return the first byte of a mapped span in transfer order. dir is -1,
   0 or 1; the caller may borrow an increasing span or stage it. */
static _INLINE const Uint8 *DMAMappedSpan(SNCpuT *cpu, Uint32 addr,
                                          Uint32 count, Int32 dir)
{
    const Uint32 page = addr & SNCPU_BANK_MASK;
    const Uint32 extent = dir ? count : 1u;
    if ((dir < 0 && extent > page + 1u) ||
        (dir > 0 && extent > SNCPU_BANK_SIZE - page))
        return NULL; // also excludes 16-bit bank wrap
    const Uint32 first = dir < 0 ? addr - (extent - 1u) : addr;
    const Uint8 *mem = cpu->Bank[addr >> SNCPU_BANK_SHIFT].pMem;
    if (!mem || !DMAAllowedSpan(first, extent)) return NULL;
    return mem + addr;
}

static _INLINE Bool DMACanStageBoundary(SNCpuT *cpu, Uint32 addr,
                                        Uint32 count, Int32 dir)
{
    if (!dir) return FALSE;
    const Uint32 page = addr & SNCPU_BANK_MASK;
    const Uint32 first = dir < 0 ? page + 1u : SNCPU_BANK_SIZE - page;
    if (count <= first || !DMAMappedSpan(cpu, addr, first, dir)) return FALSE;
    const Uint32 next = (addr & 0xff0000u) | (Uint16)(addr + dir * (Int32)first);
    return DMAMappedSpan(cpu, next, count - first, dir) != NULL;
}

Bool SnesDMAC::IsWorkRAMAddress(Uint32 uAddr) const
{
	Uint32 uBank = (uAddr >> 16) & 0xFF;
	Uint32 uLow = uAddr & 0xFFFF;
	if (uBank == 0x7E || uBank == 0x7F)
		return TRUE;
	return (!(uAddr & 0x400000u) && uLow < 0x2000) ? TRUE : FALSE;
}

inline __attribute__((always_inline)) Uint8 SnesDMAC::ReadABus(Uint32 uAddr)
{
	if (IsABusForbidden(uAddr))
		return m_pCPU->uOpenBus;
	return SnesHDMARead8(m_pCPU, uAddr);
}

inline __attribute__((always_inline)) Uint16 SnesDMAC::ReadHDMAIndirect(
    SnesDMAChT *pChan, Bool bHighOnly)
{
    const Uint32 bank = (Uint32)pChan->a1bx << 16;
    const Uint32 addr = bank | pChan->a2ax;
    if (!bHighOnly)
    {
        const Uint8 *mem = DMAMappedSpan(m_pCPU, addr, 2, 1);
        if (mem)
        {
            /* No traps or event callbacks between mapped reads:
               publish the final byte and debit the same 16 clocks. */
            const Uint8 lo = mem[0], hi = mem[1];
            m_pCPU->uOpenBus = hi;
            pChan->a2ax += 2;
            ConsumeMasterClocks(2 * SNCPU_CYCLE_SLOW);
            return (Uint16)(lo | ((Uint16)hi << 8));
        }
    }
    Uint8 low = ReadABus(addr);
    ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
    pChan->a2ax++;
    if (bHighOnly) return (Uint16)low << 8;
    Uint8 high = ReadABus(((Uint32)pChan->a1bx << 16) | pChan->a2ax);
    ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
    pChan->a2ax++;
    return (Uint16)(low | ((Uint16)high << 8));
}

inline __attribute__((always_inline)) void SnesDMAC::WriteABus(Uint32 uAddr, Uint8 uData)
{
	/* DMA writes always drive the data bus, even when a CPU/DMA-controller
	   register rejects the A-bus access. */
	if (IsABusForbidden(uAddr))
	{
		m_pCPU->uOpenBus = uData;
		return;
	}
	SNCPUWrite8(m_pCPU, uAddr, uData);
}

void SnesDMAC::CopyDMABusByte(Uint32 uAddrA, Uint32 uAddrB,
	Bool bBToA, Uint32 uHClock)
{
	/* $2180 and WRAM share the same physical WRAM bus. Hardware cannot use
	   both ends of that bus in one DMA byte. */
	if ((uAddrB & 0xFFFF) == 0x2180 && IsWorkRAMAddress(uAddrA))
	{
		if (bBToA)
			WriteABus(uAddrA, 0xFF);
		/* A->B performs no read and no write; open bus remains unchanged. */
		ConsumeMasterClocks(8);
		return;
	}

	if (bBToA)
	{
		Uint8 uData;
		if ((uAddrB & 0xFFC0u) == 0x2100u)
			uData = m_pPPU->ReadTimed(uAddrB, m_pCPU->uOpenBus, TRUE,
			                         m_uVideoLine, uHClock + 4u);
		else
			uData = SNCPURead8(m_pCPU, uAddrB);
		WriteABus(uAddrA, uData);
	}
	else
	{
		Uint8 uData = ReadABus(uAddrA);
		if ((uAddrB & 0xFFC0u) == 0x2100u)
			m_pPPU->WriteTimed(uAddrB, uData, m_uVideoLine, uHClock + 8u);
		else
			SNCPUWrite8(m_pCPU, uAddrB, uData);
	}
	ConsumeMasterClocks(8);
}

void SnesDMAWritePPUPort(SnesPPU *pPPU, Uint32 uPort, Uint8 uData)
{
	assert(pPPU != NULL);
	assert((uPort & 0xFF) < 0x40);

	/* The caller has already synchronized the scanline write queue at MDMA
	   start.  Do not re-enter SNCPUWrite8 here: it would enqueue address and
	   control registers while the optimized data ports below take effect
	   immediately, reversing the byte order observed by the PPU. */
	pPPU->Write8(0x2100 + (uPort & 0xFF), uData);
}

/* HDMA A->B para $2100-$213F termina exatamente na mesma fila usada por
   SnesSystem::Write2000(). Enfileirar a mesma tupla aqui evita o despacho
   generico de banco/trap para cada byte, sem alterar ordem, scanline ou os
   ciclos emulados. Fila cheia retorna FALSE e preserva o caminho original,
   que sincroniza o PPU e tenta novamente. */
static _INLINE Bool SnesHDMATryQueuePPUWrite(
	SnesPPU *pPPU, Uint32 uLine, Uint8 uPortB, Uint8 uData)
{
	/* Memory ports require the original H/V position. Let the fallback route
	   those through SnesSystem::Write2000 instead of losing timing in the
	   scanline-only queue. */
	if (uPortB == 0x04 || uPortB == 0x16 || uPortB == 0x17 ||
	    uPortB == 0x18 || uPortB == 0x19 || uPortB == 0x22)
		return FALSE;
	if (uPortB < 0x40)
		return pPPU->EnqueueWrite(
			uLine, 0x2100u | uPortB, uData, FALSE);
	return FALSE;
}

/* SNCPURead8 lives in a separate C translation unit, so GCC cannot inline its
   very small direct-memory fast path into the per-scanline HDMA loops.  Keep
   trap semantics identical while avoiding thousands of calls per second for
   ordinary ROM/WRAM table reads. */
static _INLINE Uint8 SnesHDMARead8(SNCpuT *pCPU, Uint32 uAddr)
{
	SNCpuBankT *pBank = &pCPU->Bank[uAddr >> SNCPU_BANK_SHIFT];
	Uint8 *pMem = pBank->pMem;
	Uint8 uData = pMem ? pMem[uAddr] : pBank->pReadTrapFunc(pCPU, uAddr);
	/* HDMA bypasses SNCPURead8 for speed, but it still drives the same A-bus
	   byte seen by subsequent open-bus reads. */
	pCPU->uOpenBus = uData;
	return uData;
}

/* Every B-bus address lies in the same 8 KiB CPU mapping. Inline the
   SNCPUWrite8 equivalent here to avoid an external call and address/page
   normalization for each timed HDMA byte. Keep mapped RAM support and the
   live write trap (including SyncPPU, timed CGRAM and debug wrappers). */
static _INLINE void SnesHDMAWriteB8(SNCpuT *pCPU, Uint8 port, Uint8 data)
{
    const Uint32 addr = 0x2100u | port;
    SNCpuBankT *pBank = &pCPU->Bank[0x2100u >> SNCPU_BANK_SHIFT];
    pCPU->uOpenBus = data;
    if (pBank->bRAM)
        pBank->pMem[addr] = data;
    else
        pBank->pWriteTrapFunc(pCPU, addr, data);
}

#if SNDBG_DEEP
struct SNDmaOAMCaptureT
{
	Bool Active;
	Uint32 Frame;
	Uint32 SourceHash;
	Uint32 Bytes;
	Uint16 StartAddress;
	Uint8 Channel;
};

static SNDmaOAMCaptureT _SNDmaOAMCapture;
static Uint32 _SNDmaTraceFrame = (Uint32)-1;
static Uint32 _SNDmaTraceCount = 0;
static Uint32 _SNDmaSDD1TraceFrame = (Uint32)-1;
static Uint32 _SNDmaSDD1TraceCount = 0;

static Bool _SNDmaTraceGeneral(void)
{
	if (!g_DbgCaptureActive)
		return FALSE;
	if (_SNDmaTraceFrame != g_DbgCaptureFrameNo)
	{
		_SNDmaTraceFrame = g_DbgCaptureFrameNo;
		_SNDmaTraceCount = 0;
	}
	return (_SNDmaTraceCount++ < 16u) ? TRUE : FALSE;
}

static Bool _SNDmaTraceSDD1(void)
{
	if (!g_DbgCaptureActive)
		return FALSE;
	if (_SNDmaSDD1TraceFrame != g_DbgCaptureFrameNo)
	{
		_SNDmaSDD1TraceFrame = g_DbgCaptureFrameNo;
		_SNDmaSDD1TraceCount = 0;
	}
	return (_SNDmaSDD1TraceCount++ < 8u) ? TRUE : FALSE;
}

static Uint32 _SNDmaHashBytes(const Uint8 *pData, Uint32 nBytes)
{
	Uint32 h = 2166136261u;
	while (nBytes-- > 0)
	{
		h ^= *pData++;
		h *= 16777619u;
	}
	return h;
}
#endif

Uint8 SnesDMAC::Read8(Uint32 uChan, Uint32 uAddr, Uint8 uOpenBus)
{
	SnesDMAChT *pChan;
	pChan = &m_Channels[uChan];

	switch(uAddr & 0xF)
	{
	case 0x0:
		return pChan->dmapx;

	case 0x1:
		return pChan->bbadx;

	case 0x2:
		return pChan->a1tx & 0xFF;

	case 0x3:
		return pChan->a1tx >> 8;

	case 0x4:
		return pChan->a1bx;

	case 0x5:
		return	pChan->dasx & 0xFF;

	case 0x6:
		return	pChan->dasx >> 8;

	case 0x7:
		return pChan->dasbx;

	case 0x8:
		return pChan->a2ax & 0xFF;

	case 0x9:
		return pChan->a2ax >> 8;

	case 0xA:
		return pChan->ntlrx;

	case 0xB:
	case 0xF:
		return pChan->unknown;

	default:
		/* $43xC-$43xE are not backed by DMA state.  They leave the CPU data
		   bus visible instead of manufacturing zero. */
		return uOpenBus;
	}
}

void SnesDMAC::Write8(Uint32 uChan, Uint32 uAddr, Uint8 uData)
{
	SnesDMAChT *pChan;

	pChan = &m_Channels[uChan];

	switch(uAddr & 0xF)
	{
	case 0x0:
		pChan->dmapx = uData;
		break;

	case 0x1:
		pChan->bbadx = uData;
		break;

	case 0x2:
		pChan->a1tx &= 0xFF00;
		pChan->a1tx |= uData << 0;
		break;

	case 0x3:
		pChan->a1tx &= 0x00FF;
		pChan->a1tx |= uData << 8;
		break;

	case 0x4:
		pChan->a1bx = uData;
		break;

	case 0x5:
		pChan->dasx &= 0xFF00;
		pChan->dasx |= uData << 0;
		break;

	case 0x6:
		pChan->dasx &= 0x00FF;
		pChan->dasx |= uData << 8;
		break;

	case 0x7:
		pChan->dasbx = uData;
		break;

	case 0x8:
		pChan->a2ax &= 0xFF00;
		pChan->a2ax |= uData << 0;
		break;

	case 0x9:
		pChan->a2ax &= 0x00FF;
		pChan->a2ax |= uData << 8;
		break;

	case 0xA:
		pChan->ntlrx = uData;
		break;

	case 0xB:
	case 0xF:
		pChan->unknown = uData;
		break;

	default:
		break;
	}
}

void SnesDMAC::SetMDMAEnable(Uint8 uData)
{
#if SNDBG_LOG
	Uint32 uChan;

	for (uChan = 0; uChan < SNESDMAC_CHANNEL_NUM; uChan++)
	{
		SnesDMAChT *pChan;
		Uint32 uBytes;
		Uint32 uMode;
		Int32 iDelta;

		if (!(uData & (1 << uChan)))
			continue;

		pChan = &m_Channels[uChan];
		uBytes = pChan->dasx ? (Uint32)pChan->dasx : 0x10000u;
		uMode = pChan->dmapx & 7;
		iDelta = _SNDma_MDMAInc[(pChan->dmapx >> 3) & 3];

		g_DbgDMAStarts++;
		g_DbgDMAModes[uMode]++;
		/* The normal racing palette upload is at most 512 bytes. Capture
		   oversized requests without printing every transfer or changing it.
		   Report only the first four requests per diagnostic window. */
		if (pChan->bbadx == 0x22 && uBytes > 512u &&
		    (++g_DbgDMALargeCGRAMStarts <= 4u))
			DLog("[snes-dma-large] pc=%06X line=%u ch=%u dmap=%02X src=%02X:%04X count=%u raw-das=%04X cgadd=%04X hdmamask=%02X",
				(unsigned)m_pCPU->Regs.rPC, (unsigned)m_uVideoLine,
				(unsigned)uChan, (unsigned)pChan->dmapx,
				(unsigned)pChan->a1bx, (unsigned)pChan->a1tx,
				(unsigned)uBytes, (unsigned)pChan->dasx,
				(unsigned)m_pPPU->GetRegs()->cgadd.w, (unsigned)m_HDMAEnable);
		if (uBytes > g_DbgDMAMaxBytes)
			g_DbgDMAMaxBytes = uBytes;

		#if SNDBG_DEEP
		if (_SNDmaTraceGeneral())
		{
			const SnesPPURegsT *pRegs = m_pPPU->GetRegs();
			DLog("[snes-dma-start] f=%u ch=%u dmap=%02X mode=%u dir=%s src=%02X:%04X len=%u bbad=%02X oam/vm/cg=%04X/%04X/%04X vmain=%02X",
				(unsigned)g_DbgCaptureFrameNo, (unsigned)uChan,
				(unsigned)pChan->dmapx, (unsigned)uMode,
				(pChan->dmapx & 0x80) ? "B>A" : "A>B",
				(unsigned)pChan->a1bx, (unsigned)pChan->a1tx,
				(unsigned)uBytes, (unsigned)pChan->bbadx,
				(unsigned)pRegs->oamaddr.w, (unsigned)pRegs->vmaddr.w,
				(unsigned)pRegs->cgadd.w, (unsigned)(Uint8)pRegs->vmain);

			/* Snapshot the complete WRAM OAM mirror before its DMA. At channel
			   completion we hash physical OAM too, proving whether corruption
			   happened before or inside the $2104 transfer path. */
			if (!(pChan->dmapx & 0x80) && uMode == 0 &&
			    pChan->bbadx == 0x04 && iDelta == 1 &&
			    uBytes == sizeof(SnesOAMT))
			{
				Uint32 uAddr = ((Uint32)pChan->a1bx << 16) | pChan->a1tx;
				Uint32 uHash = 2166136261u;
				Uint32 i;
				for (i = 0; i < uBytes; i++)
				{
					uHash ^= SNCPUPeek8(m_pCPU,
						((Uint32)pChan->a1bx << 16) |
						((pChan->a1tx + i) & 0xFFFF));
					uHash *= 16777619u;
				}
				_SNDmaOAMCapture.Active = TRUE;
				_SNDmaOAMCapture.Frame = g_DbgCaptureFrameNo;
				_SNDmaOAMCapture.SourceHash = uHash;
				_SNDmaOAMCapture.Bytes = uBytes;
				_SNDmaOAMCapture.StartAddress = pRegs->oamaddr.w;
				_SNDmaOAMCapture.Channel = (Uint8)uChan;
				DLog("[snes-oam-dma] f=%u ch=%u src=%06X bytes=%u start=%04X source-hash=%08X",
					(unsigned)g_DbgCaptureFrameNo, (unsigned)uChan,
					(unsigned)uAddr, (unsigned)uBytes,
					(unsigned)pRegs->oamaddr.w, (unsigned)uHash);
			}
		}
		#endif

		if ((iDelta > 0 && uBytes > 0x10000u - pChan->a1tx) ||
		    (iDelta < 0 && uBytes > (Uint32)pChan->a1tx + 1u))
		{
			g_DbgDMAWraps++;
			SnesDbgRequestCapture(SNDBG_CAPTURE_DMA_WRAP);
		}

		if (pChan->dmapx & 0x80)
		{
			g_DbgDMAReadBytes += uBytes;
		}
		else
		{
			/* Count the exact B-bus ports selected by the four-byte mode
			   pattern, rather than assuming that BBAD alone names the port. */
			Uint32 uPhase;
			for (uPhase = 0; uPhase < 4 && uPhase < uBytes; uPhase++)
			{
				Uint32 uCount = 1u + (uBytes - 1u - uPhase) / 4u;
				Uint32 uPort = (pChan->bbadx +
					_SNDma_MDMATransfer[uMode][uPhase]) & 0xFF;
				if (uPort == 0x04)
					g_DbgDMAOAMBytes += uCount;
				else if (uPort == 0x18 || uPort == 0x19)
					g_DbgDMAVRAMBytes += uCount;
				else if (uPort == 0x22)
					g_DbgDMACGRAMBytes += uCount;
				else
					g_DbgDMAOtherBytes += uCount;
			}
		}
	}
#endif
	/* A new $420B command begins a fresh DMA session. CPU execution cannot
	   program another command while the previous DMA owns the bus. */
	if (uData)
		m_MDMAStartedMask = 0;
	m_MDMAEnable = uData;
}

#if SNESDMAC_HDMA_ACTIVE_LIST
void SnesDMAC::RebuildHDMAActiveList()
{
	Uint8 n = 0;
    const Uint8 active = m_HDMAEnable & ~m_HDMAEnded;
	for (Uint32 uChan = 0; uChan < SNESDMAC_CHANNEL_NUM; uChan++)
	{
		if (active & (1u << uChan))
			m_HDMAActiveList[n++] = (Uint8)uChan;
	}
	m_HDMAActiveCount = n;
}
#endif

void SnesDMAC::SetHDMAEnable(Uint8 uData)
{
	// confirm:
	// ghouls and ghosts enabled hdma mid-frame
	/* $420C keeps the programmed enable bits.  A channel that already read
	   its zero terminator stays stopped until the next frame, even if $420C
	   is written again (Mesen/Snes9x keep a separate ended-channel mask). */
	if (m_HDMAEnable == uData) return;
	m_HDMAEnable = uData;
#if SNESDMAC_HDMA_ACTIVE_LIST
	RebuildHDMAActiveList();
#endif
}

void SnesDMAC::ProcessMDMAChRead(Uint32 uChan)
{
	SnesDMAChT *pChan;
	assert(uChan < SNESDMAC_CHANNEL_NUM);
	pChan = &m_Channels[uChan];

	if (m_pCPU->Cycles <= 0)
		return;

	Int32 uSrcDelta = _SNDma_MDMAInc[(pChan->dmapx >> 3) & 3];
	const Uint8 *pTransfer = _SNDma_MDMATransfer[pChan->dmapx & 7];
	Int32 iTransfer = 0;

	do
	{
		Uint32 uAddrA =
			(Uint32)pChan->a1tx | ((Uint32)pChan->a1bx << 16);
		Uint32 uAddrB =
			0x2100u | ((pChan->bbadx + pTransfer[iTransfer & 3]) & 0xFFu);
		Uint32 uHClock =
			(Uint32)SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_LINE);

		CopyDMABusByte(uAddrA, uAddrB, TRUE, uHClock);
		iTransfer++;
		pChan->a1tx = (Uint16)(pChan->a1tx + uSrcDelta);
		pChan->dasx--;
	}
	while (pChan->dasx != 0 &&
	       (m_pCPU->Cycles > 0 || (iTransfer & 3) != 0));

	if (pChan->dasx == 0)
		m_MDMAEnable &= ~(1 << uChan);
}

void SnesDMAC::TransferData(SnesDMAChT *pChan, const Uint8 *pData, Int32 nBytes)
{
	Int32 nOriginalBytes = nBytes;
	Uint8 uLastBus = nBytes > 0 ? pData[nBytes - 1] : m_pCPU->uOpenBus;
	Uint32 uStartH = (Uint32)SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_LINE);
	Int32 iBusByte = 0;
	Bool bVRAMAllowed = m_pPPU->CanAccessVRAM(m_uVideoLine);
	Bool bActive = m_pPPU->IsActiveDisplay(m_uVideoLine);

	ConsumeMasterClocks(SNCPU_CYCLE_SLOW * nBytes);

	/* Keep the bulk paths for the overwhelmingly common VBlank/forced-blank
	   uploads. Active-display transfers must visit each bus byte because OAM
	   is redirected and CGRAM has H-clock access windows. */
	const Uint32 uMode = pChan->dmapx & 7;
	/* Modes 0, 2 and 6 all target the same B-bus register. The same
       memory-port bulk guards and timed fallbacks apply to all three. */
	if (uMode == 0 || uMode == 2 || uMode == 6)
	{
		switch (pChan->bbadx)
		{
		case 0x04:
			if (!bActive)
				m_pPPU->WriteOAMBlock(pData, nBytes);
			else
				while (nBytes-- > 0)
				{
					m_pPPU->WriteTimed(0x2104, *pData++, m_uVideoLine,
						uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW));
				}
			break;

		case 0x18:
			if (bVRAMAllowed)
				m_pPPU->WriteVMDATALaneBlock(pData, nBytes, FALSE);
			else
				while (nBytes-- > 0)
				{
					m_pPPU->WriteTimed(0x2118, *pData++, m_uVideoLine,
						uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW));
				}
			break;

		case 0x19:
			if (bVRAMAllowed)
				m_pPPU->WriteVMDATALaneBlock(pData, nBytes, TRUE);
			else
				while (nBytes-- > 0)
				{
					m_pPPU->WriteTimed(0x2119, *pData++, m_uVideoLine,
						uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW));
				}
			break;

		case 0x22:
			if (!bActive)
				m_pPPU->WriteCGRAMBlock(pData, nBytes);
			else
				while (nBytes-- > 0)
				{
					m_pPPU->WriteTimed(0x2122, *pData++, m_uVideoLine,
						uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW));
				}
			break;

		default:
			while (nBytes-- > 0)
			{
				Uint32 uPort = pChan->bbadx & 0xFF;
				if (uPort < 0x40)
					m_pPPU->WriteTimed(0x2100 + uPort, *pData++,
						m_uVideoLine,
						uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW));
				else
					SNCPUWrite8(m_pCPU, 0x2100 + uPort, *pData++);
			}
			break;
		}
	}
	else if ((uMode == 1 || uMode == 5) && pChan->bbadx == 0x18 &&
	         bVRAMAllowed)
	{
		m_pPPU->WriteVMDATABlock(pData, nBytes);
	}
	else
	{
		const Uint8 *pTransfer = _SNDma_MDMATransfer[pChan->dmapx & 7];
		Int32 iTransfer = 0;
		while (nBytes-- > 0)
		{
			Uint8 uData = pData[iTransfer];
			Uint32 uAddr =
				(pChan->bbadx + pTransfer[iTransfer & 3]) & 0xFF;
			Uint32 uHClock =
				uStartH + (Uint32)(iBusByte++ * SNCPU_CYCLE_SLOW);
			iTransfer++;

			if (uAddr < 0x40)
				m_pPPU->WriteTimed(0x2100 + uAddr, uData,
				                   m_uVideoLine, uHClock);
			else
				SNCPUWrite8(m_pCPU, 0x2100 + uAddr, uData);
		}
	}

	if (nOriginalBytes > 0)
		m_pCPU->uOpenBus = uLastBus;
}

void SnesDMAC::ProcessMDMAChFast(Uint32 uChan)
{
	SnesDMAChT *pChan;

	assert(uChan < SNESDMAC_CHANNEL_NUM);

    pChan = &m_Channels[uChan];

#if SNESDMA_DEBUG
	ConDebug("dma%d: %02X %02X%04X -> %02X %04X vram=%04X nCycles=%d\n", uChan,
		pChan->dmapx,
		pChan->a1bx,
		pChan->a1tx,
		pChan->bbadx,
		pChan->dasx,
		m_pPPU->m_Regs.vmaddr.w,
        m_pCPU->Cycles
		);
#endif

    // any cycles available?
    if (m_pCPU->Cycles <= 0) {
        return;
    }
	if (pChan->dmapx & 0x80)
	{
		// ppu -> mem
		return ProcessMDMAChRead(uChan);
	}

	Bool bSA1CC1 = (m_pSA1 && m_pSA1->IsCC1Active() &&
	               (pChan->a1bx & 0xF0) == 0x40) ? TRUE : FALSE;

	// S-DD1: descomprime quando o DMA tem endereco-A fixo (dmapx bit 0x08) e
	// $4801 != 0 (mesma condicao do snes9x). Antes eu so' checava o bit do
	// canal em $4801, o que podia disparar num DMA normal por engano.
	if (m_pSDD1 && (pChan->dmapx & 0x08) && m_pSDD1->DmaActive())
	{
		static Uint8 s_DecodeBuf[0x10000];
		Int32  count   = pChan->dasx ? pChan->dasx : 0x10000;
		Uint32 srcAddr = ((Uint32)pChan->a1bx << 16) | pChan->a1tx;
		Uint8 *pIn     = m_pCPU->Bank[srcAddr >> SNCPU_BANK_SHIFT].pMem;

		if (pIn)
		{
			// pMem ja' inclui (-base do banco), entao soma-se o endereco
			// completo (mesma convencao de SNCPUPeek8: pMem[Addr]).
			pIn += srcAddr;
			m_pSDD1->Decompress(s_DecodeBuf, pIn, count);
			TransferData(pChan, s_DecodeBuf, count);
#if SNDBG_LOG
			g_DbgSDD1DmaTransfers++;
			g_DbgSDD1DecompressedBytes += (Uint32)count;
#endif
#if SNDBG_DEEP
			if (_SNDmaTraceSDD1())
			{
				DLog("[snes-sdd1-trace] f=%u ch=%u src=%06X bytes=%u bbad=%02X mode=%u hdr=%02X out=%02X%02X%02X%02X",
					(unsigned)g_DbgCaptureFrameNo, (unsigned)uChan,
					(unsigned)srcAddr, (unsigned)count,
					(unsigned)pChan->bbadx, (unsigned)(pChan->dmapx & 7),
					(unsigned)pIn[0], (unsigned)s_DecodeBuf[0],
					(unsigned)s_DecodeBuf[1], (unsigned)s_DecodeBuf[2],
					(unsigned)s_DecodeBuf[3]);
			}
#endif
		}
#if SNDBG_LOG
		else
		{
			g_DbgSDD1SourceFailures++;
			SnesDbgRequestCapture(SNDBG_CAPTURE_CHIP);
			#if SNDBG_DEEP
			if (_SNDmaTraceSDD1())
				DLog("[snes-sdd1-error] f=%u ch=%u src=%06X reason=unmapped-source",
					(unsigned)g_DbgCaptureFrameNo, (unsigned)uChan,
					(unsigned)srcAddr);
			#endif
		}
#endif

		m_pSDD1->ClearDmaEnable();
		pChan->dasx = 0;
		m_MDMAEnable &= ~(1 << uChan);
		return;
	}

    const Uint32 uStepMode = (pChan->dmapx >> 3) & 3u;
    const Int32 iDelta = _SNDma_MDMAInc[uStepMode];
    const Uint32 uMode = pChan->dmapx & 7u;
    const Uint32 uBank = (Uint32)pChan->a1bx << 16;
    const Uint8 *pattern = _SNDma_MDMATransfer[uMode];
    const Uint8 port = pChan->bbadx;
    /* Ports outside the PPU have clock-sensitive effects (APU, WRAM,
       expansion registers). A staged burst would deliver them all at the
       same time and may change the source of a subsequent byte. */
    const Bool bPeripheral = (Uint32)port + pattern[3] >= 0x40u;
    const Bool bFixed = uMode == 0 || uMode == 2 || uMode == 6;
    const Bool bVRAMPair = (uMode == 1 || uMode == 5) && port == 0x18;
    const Bool bVRAMSingle = bFixed && (port == 0x18 || port == 0x19);
    const Bool bOtherMemory = bFixed && (port == 0x04 || port == 0x22);
    const auto &wramPort = m_pCPU->Bank[0x2180u >> SNCPU_BANK_SHIFT];
    const Bool bWorkRAM = !bSA1CC1 && bFixed && port == 0x80 &&
        m_pWorkRAM && m_pCanonicalPPUWrite && !wramPort.pMem &&
        wramPort.pWriteTrapFunc == m_pCanonicalPPUWrite;

    do
	{
		Uint8 DmaBuffer[256];
		Int32 nBytes;

		// calculate number of bytes remaining to transfer
		nBytes = pChan->dasx ? pChan->dasx : 0x10000;

        // clamp number of bytes to the size of our temporary buffer
		if (nBytes > (Int32)sizeof(DmaBuffer))
            nBytes = sizeof(DmaBuffer);

        // clamp number of bytes to cycle time remaining
        Int32 nMaxBytes = ((m_pCPU->Cycles+7) >> 3);
        // we must transfer a multiple of 4-bytes at a time though....
        nMaxBytes = (nMaxBytes + 3) & ~3;
        if (nBytes > nMaxBytes)
            nBytes = nMaxBytes;

        // any bytes to transfer?
        if (nBytes > 0)
        {
            const Uint32 addr = uBank | pChan->a1tx;
            const Uint8 *mapped = bSA1CC1 ? NULL :
                DMAMappedSpan(m_pCPU, addr, (Uint32)nBytes, iDelta);

            // WMDATA can receive an entire scheduler burst from mapped
            // non-WRAM, either by copying ROM bytes or repeating one byte.
            // WRAM mirrors and trapped sources retain the byte path.
            if (bWorkRAM && mapped && iDelta >= 0 && !IsWorkRAMAddress(addr) &&
                !m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].bRAM)
            {
                const unsigned capacity = 0x20000u;
                const unsigned start = *m_pWorkRAMAddress;
                const unsigned count = (unsigned)nBytes;
                const unsigned left = capacity - start;
                const unsigned first = count < left ? count : left;
                if (iDelta)
                {
                    memcpy(m_pWorkRAM + start, mapped, first);
                    if (first < count)
                        memcpy(m_pWorkRAM, mapped + first, count - first);
                    m_pCPU->uOpenBus = mapped[count - 1];
                    pChan->a1tx = (Uint16)(pChan->a1tx + count);
                }
                else
                {
                    const Uint8 value = *mapped;
                    memset(m_pWorkRAM + start, value, first);
                    if (first < count)
                        memset(m_pWorkRAM, value, count - first);
                    m_pCPU->uOpenBus = value;
                }
                *m_pWorkRAMAddress = (start + count) & (capacity - 1);
                ConsumeMasterClocks(SNCPU_CYCLE_SLOW * nBytes);
                pChan->dasx -= nBytes;
#if SNDBG_LOG
                g_DbgMDMAWorkRAMBytes += count;
#endif
                continue;
            }

            // The destination cannot mutate the mapped A-bus span. Keep
            // the existing scheduler chunk, even at a partial final burst.
            // Super FX shared RAM still requires its explicit owner callback
            // and is only borrowed for the original VRAM pair destination.
            const Bool vramAllowed = (bVRAMPair || bVRAMSingle) &&
                m_pPPU->CanAccessVRAM(m_uVideoLine);
            const Bool borrow = !bSA1CC1 && iDelta == 1 &&
                (vramAllowed || (bOtherMemory &&
                 !m_pPPU->IsActiveDisplay(m_uVideoLine)));
            if (borrow)
            {
                const Uint8 *src = mapped;
                if (!src && bVRAMPair && m_pCartVRAMSource &&
                    (Uint32)nBytes <= SNCPU_BANK_SIZE - (addr & SNCPU_BANK_MASK) &&
                    DMAAllowedSpan(addr, (Uint32)nBytes))
                    src = m_pCartVRAMSource(m_pCPU, addr, (Uint32)nBytes);
                if (src)
                {
                    m_pCPU->uOpenBus = src[nBytes - 1];
                    pChan->a1tx = (Uint16)(pChan->a1tx + nBytes);
                    TransferData(pChan, src, nBytes);
#if SNDBG_LOG
                    if (bOtherMemory) g_DbgMDMAOtherZeroCopyBytes += (Uint32)nBytes;
                    else g_DbgMDMAZeroCopyBytes += (Uint32)nBytes;
#endif
                    pChan->dasx -= nBytes;
                    continue;
                }
            }

            // Keep the special SA-1 conversion path; all ordinary trapped
            // reads and peripheral writes now retain their per-byte order.
            const Bool bExactBus = !bSA1CC1 && (bPeripheral ||
                (!mapped && !DMACanStageBoundary(m_pCPU, addr,
                                                (Uint32)nBytes, iDelta)));
            if (bExactBus)
            {
#if SNDBG_LOG
                if (!iDelta && !m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].pMem)
                    g_DbgDMAFixedTrapBytes += (Uint32)nBytes;
#endif
                for (Int32 iByte = 0; iByte < nBytes; ++iByte)
                {
                    const Uint32 uAddrA = uBank | pChan->a1tx;
                    const Uint32 uAddrB = 0x2100u |
                        ((port + pattern[iByte & 3]) & 0xffu);
                    const Uint32 clock = (Uint32)SNCPUGetCounter(
                        m_pCPU, SNCPU_COUNTER_LINE);
                    CopyDMABusByte(uAddrA, uAddrB, FALSE, clock);
                    pChan->a1tx = (Uint16)(pChan->a1tx + iDelta);
                    --pChan->dasx;
                }
                continue;
            }

		    PROF_ENTER("DMAREADMEM");
            if (mapped)
            {
                if (iDelta > 0) memcpy(DmaBuffer, mapped, nBytes);
                else if (!iDelta) memset(DmaBuffer, *mapped, nBytes);
                else for (Int32 i = 0; i < nBytes; ++i) DmaBuffer[i] = mapped[-i];
                pChan->a1tx = (Uint16)(pChan->a1tx + iDelta*nBytes);
            }
            else switch (uStepMode)
		    {
		    case 0: //+1 increment
                {
					if (bSA1CC1)
					{
						Int32 iByte;
						for (iByte = 0; iByte < nBytes; iByte++)
						{
							Uint32 uSrc = (Uint32)pChan->a1tx |
							              ((Uint32)pChan->a1bx << 16);
							DmaBuffer[iByte] = m_pSA1->ReadSCPUBWRAMDirect(uSrc);
							pChan->a1tx++;
						}
					}
					else
					{
						Int32 nFirst = nBytes;
						Int32 nToBankEnd = 0x10000 - (Int32)pChan->a1tx;
						if (nFirst > nToBankEnd)
							nFirst = nToBankEnd;
						SNCPUReadMem(m_pCPU,
						             pChan->a1tx | (pChan->a1bx << 16),
						             DmaBuffer, nFirst);
						if (nFirst < nBytes)
							SNCPUReadMem(m_pCPU, pChan->a1bx << 16,
							             DmaBuffer + nFirst, nBytes - nFirst);
						pChan->a1tx = (Uint16)(pChan->a1tx + nBytes);
					}
                }
			    break;
		    case 2: //-1 decrement
			    {
                    // read data into dma buffer (decrement)
				    Int32 iByte;
				    for (iByte=0; iByte < nBytes; iByte++)
				    {
					    Uint32 uSrc = (Uint32)pChan->a1tx | ((Uint32)pChan->a1bx << 16);
					    DmaBuffer[iByte] = bSA1CC1 ?
					        m_pSA1->ReadSCPUBWRAMDirect(uSrc) : SNCPURead8(m_pCPU, uSrc);
					    pChan->a1tx--;
				    }
			    }
			    break;
		    case 1:
		    case 3: // 0
			    // read data into dma buffer (no increment)
			    {
					Uint32 uSrc = (Uint32)pChan->a1tx | ((Uint32)pChan->a1bx << 16);
					Uint8 uData = bSA1CC1 ?
					    m_pSA1->ReadSCPUBWRAMDirect(uSrc) : SNCPURead8(m_pCPU, uSrc);
					memset(DmaBuffer, uData, nBytes);
			    }
			    break;
		    }
		    PROF_LEAVE("DMAREADMEM");

            // The last staged A-bus byte is the visible CPU bus value.
            if (!bSA1CC1) m_pCPU->uOpenBus = DmaBuffer[nBytes-1];
            // transfer cached data to B-bus
		    TransferData(pChan, DmaBuffer, nBytes);

            // decrement byte count
            pChan->dasx -= nBytes;
        }

	}	while ( (pChan->dasx!=0) && (m_pCPU->Cycles > 0) );

    // are we done?
    if (pChan->dasx == 0)
    {
#if SNDBG_DEEP
		if (_SNDmaOAMCapture.Active &&
		    _SNDmaOAMCapture.Frame == g_DbgCaptureFrameNo &&
		    _SNDmaOAMCapture.Channel == uChan)
		{
			Uint32 uDestHash = _SNDmaHashBytes(
				(const Uint8 *)m_pPPU->GetOAM(), sizeof(SnesOAMT));
			Bool bComparable =
				(_SNDmaOAMCapture.StartAddress & 0x3FF) == 0 &&
				_SNDmaOAMCapture.Bytes == sizeof(SnesOAMT);
			DLog("[snes-oam-dma] f=%u ch=%u dest-hash=%08X comparable=%u match=%u end=%04X",
				(unsigned)g_DbgCaptureFrameNo, (unsigned)uChan,
				(unsigned)uDestHash, (unsigned)bComparable,
				(unsigned)(bComparable &&
					uDestHash == _SNDmaOAMCapture.SourceHash),
				(unsigned)m_pPPU->GetRegs()->oamaddr.w);
			_SNDmaOAMCapture.Active = FALSE;
		}
#endif
        // clear channel enable bit
        m_MDMAEnable &= ~(1 << uChan);
    }
}

void SnesDMAC::CancelMDMAForHDMA(Uint8 uHDMAChannels)
{
    // HDMA owns the shared channel registers, even on a table-only line.
    // A conflicting MDMA cannot resume with the overwritten DAS/A2A state.
    const Uint8 cancelled = m_MDMAEnable & uHDMAChannels;
    if (!cancelled) return;
    m_MDMAEnable &= (Uint8)~cancelled;
    m_MDMAStartedMask &= (Uint8)~cancelled;
#if SNDBG_DEEP
    if (_SNDmaOAMCapture.Active &&
        (cancelled & (1u << _SNDmaOAMCapture.Channel)))
        _SNDmaOAMCapture.Active = FALSE;
#endif
    if (!m_MDMAEnable)
    {
        m_MDMAStartedMask = 0;
        m_pCPU->uSignal &= (Uint8)~SNCPU_SIGNAL_DMA;
    }
}

void SnesDMAC::BeginHDMA()
{
	Uint8 uEnabled = m_HDMAEnable;
#if SNESDMAC_HDMA_ACTIVE_LIST
    const Bool hadEnded = m_HDMAEnded != 0;
#endif
	m_HDMAEnded = 0;
#if SNESDMAC_HDMA_ACTIVE_LIST
    // Channels retired in the preceding frame must be admitted again.
    if (hadEnded) RebuildHDMAActiveList();
#endif
	m_HDMADoTransfer = uEnabled ? 0xFF : 0;

	if (!uEnabled)
		return;

	Bool bOwnTiming = m_bDMATimingActive ? FALSE : TRUE;
	if (bOwnTiming)
		BeginDMATiming();

	CancelMDMAForHDMA(uEnabled);

	/* HDMA initialization has one 8-clock global overhead, then initializes
	   every enabled channel before the first scanline transfer. */
	ConsumeMasterClocks(8);

#if SNESDMAC_HDMA_ACTIVE_LIST
	for (Uint32 uActiveIndex = 0; uActiveIndex < m_HDMAActiveCount; uActiveIndex++)
	{
		Uint32 uChan = m_HDMAActiveList[uActiveIndex];
		Uint8 uMask = (Uint8)(1 << uChan);
		SnesDMAChT *pChan;
		Bool bStopped;
#else
	for (Uint32 uChan = 0; uChan < SNESDMAC_CHANNEL_NUM; uChan++)
	{
		Uint8 uMask = (Uint8)(1 << uChan);
		SnesDMAChT *pChan;
		Bool bStopped;

		if (!(uEnabled & uMask))
			continue;
#endif

		pChan = &m_Channels[uChan];
		pChan->a2ax = pChan->a1tx;
		pChan->ntlrx = ReadABus(
			(Uint16)pChan->a2ax | (pChan->a1bx << 16));
		ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
		pChan->a2ax++;

		bStopped = pChan->ntlrx == 0;
		if (bStopped)
			m_HDMAEnded |= uMask;

        if (pChan->dmapx & 0x40)
            pChan->dasx = ReadHDMAIndirect(pChan, bStopped);

	}

#if SNESDMAC_HDMA_ACTIVE_LIST
    if (m_HDMAEnded) RebuildHDMAActiveList();
#endif
	if (bOwnTiming || !m_MDMAEnable)
		EndDMATiming();
}

/* CGADD is queue-only in the normal path. If this scanline has already
   rendered and the queue is empty, it is safe to reset the address/byte
   phase immediately. This avoids a queue insertion and a queue-only sync
   on the next CGDATA write (common in multi-palette HDMA gradients). */
inline Bool SnesDMAC::TryHDMACGADD(Uint32 line, Uint8 data)
{
#if SNPPU_WRITEQUEUE
    const SNCpuBankT &bank = m_pCPU->Bank[0x2121u >> SNCPU_BANK_SHIFT];
    if (m_pCanonicalPPUWrite && !bank.bRAM &&
        bank.pWriteTrapFunc == m_pCanonicalPPUWrite && m_pPPU &&
        SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_LINE) >= 1096 &&
        m_pPPU->TryWriteCGADDAfterSync(line, data))
    {
#if SNDBG_LOG
        ++g_DbgHDMACGADDFastBytes;
#endif
        return TRUE;
    }
#endif
    return FALSE;
}

/* CGDATA is special: never defer a timed memory access into the raster
   queue. Only elide the canonical trap when its queue barrier is already
   satisfied AND this byte is certainly in HBlank. A-bus reads still happen
   before each byte; the second byte recomputes its own clock and guards. */
inline void SnesDMAC::WriteHDMACGRAMByte(Uint32 uLine, Uint8 data)
{
#if SNPPU_WRITEQUEUE
    const SNCpuBankT &bank = m_pCPU->Bank[0x2122u >> SNCPU_BANK_SHIFT];
    if (m_pCanonicalPPUWrite && !bank.bRAM &&
        bank.pWriteTrapFunc == m_pCanonicalPPUWrite && m_pPPU &&
        SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_LINE) >= 1096 &&
        !m_pPPU->NeedsSync(uLine))
    {
        m_pCPU->uOpenBus = data;
        m_pPPU->WriteCGDATAAlreadySynced(data);
#if SNDBG_LOG
        ++g_DbgHDMACGRAMFastBytes;
#endif
        return;
    }
#endif
    SnesHDMAWriteB8(m_pCPU, 0x22, data);
}

/* Synchronized HBlank scroll, matrix and window groups cannot affect a
   row already drawn. Keep shared latches and renderer flags by applying
   each register through the real PPU implementation in bus order. */
inline Bool SnesDMAC::TryHDMARegisterGroup(Uint32 line, Uint8 port,
    const Uint8 *offsets, const Uint8 *data, Uint32 count)
{
#if SNPPU_WRITEQUEUE
    const Uint32 last = port + offsets[count-1];
    const Bool scroll = port >= 0x0d && last <= 0x14;
    const Bool matrix = port >= 0x1b && last <= 0x20;
    const Bool window = port >= 0x23 && last <= 0x32;
    if (!(scroll || matrix || window) || !m_pCanonicalPPUWrite || !m_pPPU)
        return FALSE;
    const SNCpuBankT &b = m_pCPU->Bank[0x2100u >> SNCPU_BANK_SHIFT];
    const Int32 clock = SNCPUGetCounter(m_pCPU,SNCPU_COUNTER_LINE);
    if (b.bRAM || b.pWriteTrapFunc != m_pCanonicalPPUWrite ||
        clock < 1096 || clock > 1360 - (Int32)((count-1)*SNCPU_CYCLE_SLOW) ||
        m_pPPU->NeedsSync(line))
        return FALSE;
    for (Uint32 i=0;i<count;++i)
        m_pPPU->Write8(0x2100u | (port+offsets[i]),data[i]);
    m_pCPU->uOpenBus = data[count-1];
#if SNDBG_LOG
    if (scroll) {
        g_DbgHDMAScrollBytes += count;
        g_DbgHDMAScrollDirectBytes += count;
    } else {
        if (window) g_DbgHDMAWindowColorBytes += count;
        else g_DbgHDMAOtherBytes += count;
        g_DbgHDMAOtherDirectBytes += count;
    }
#endif
    return TRUE;
#else
    (void)line; (void)port; (void)offsets; (void)data; (void)count;
    return FALSE;
#endif
}

void SnesDMAC::ProcessHDMACh(Uint32 uChan, Uint32 uLine)
{
	SnesDMAChT *pChan;
	const Uint8 *pTransfer;
	Uint32 uMode;
	Uint32 nBytes;

	assert(uChan < SNESDMAC_CHANNEL_NUM);
	pChan = &m_Channels[uChan];
	uMode = pChan->dmapx & 7;
	nBytes = _SNDma_HDMABytes[uMode];
	pTransfer = _SNDma_MDMATransfer[uMode];

    /* Common raster gradients use a complete CGADD/CGDATA group (modes
       3/7), or two CGDATA bytes (2/6). Once the PPU barrier is satisfied,
       a canonical mapped transfer wholly in HBlank cannot enqueue any
       new work. Check the shared guards once, still applying each byte
       and its clock debit in bus order. Never bypass a required Sync. */
#if SNPPU_WRITEQUEUE
    const Bool cgPair = pChan->bbadx == 0x22 && (uMode == 2 || uMode == 6);
    const Bool cgGroup = pChan->bbadx == 0x21 && (uMode == 3 || uMode == 7);
    if (!(pChan->dmapx & 0x80) && (cgPair || cgGroup) &&
        m_pPPU && m_pCanonicalPPUWrite)
    {
        const SNCpuBankT &b = m_pCPU->Bank[0x2122u >> SNCPU_BANK_SHIFT];
        const Int32 clock = SNCPUGetCounter(m_pCPU, SNCPU_COUNTER_LINE);
        if (!b.bRAM && b.pWriteTrapFunc == m_pCanonicalPPUWrite &&
            clock >= 1096 && clock <= 1360 - (Int32)((nBytes-1)*SNCPU_CYCLE_SLOW) &&
            !m_pPPU->NeedsSync(uLine))
        {
            Uint16 *off = (pChan->dmapx & 0x40) ? &pChan->dasx : &pChan->a2ax;
            const Uint32 bank = (Uint32)((pChan->dmapx & 0x40) ?
                pChan->dasbx : pChan->a1bx) << 16;
            const Uint32 addr = bank | *off;
            if ((addr & SNCPU_BANK_MASK) <= SNCPU_BANK_MASK - (nBytes-1))
            {
                const Uint8 *mem = m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].pMem;
                Bool allowed = mem != NULL;
                for (Uint32 i=0;allowed && i<nBytes;++i)
                    allowed = !IsABusForbidden(addr+i);
                if (allowed)
                {
                    for (Uint32 i=0;i<nBytes;++i)
                    {
                        const Uint8 data = mem[addr+i];
                        m_pCPU->uOpenBus = data;
                        if (cgGroup && i<2) m_pPPU->WriteCGADDAlreadySynced(data);
                        else m_pPPU->WriteCGDATAAlreadySynced(data);
                        ++*off;
                        ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
                    }
#if SNDBG_LOG
                    g_DbgHDMACGRAMBytes += 2;
                    g_DbgHDMACGRAMFastBytes += 2;
                    if (cgGroup) {
                        g_DbgHDMACGADDFastBytes += 2;
                        g_DbgHDMAOtherBytes += 2;
                    }
#endif
                    return;
                }
            }
        }
    }
#endif

    /* Modes 2 and 6 write twice to the same B-bus port. In the CGRAM
       case the generic loop would reject the queue fast path twice anyway.
       Keep each read/write and its clock debit separate: the second byte
       can cross a CGRAM access boundary or wrap the 16-bit source address. */
    if (pChan->bbadx == 0x22 && !(pChan->dmapx & 0x80) &&
        (uMode == 2 || uMode == 6))
    {
        Uint16 *pOffset = (pChan->dmapx & 0x40) ? &pChan->dasx : &pChan->a2ax;
        const Uint32 bank = (Uint32)((pChan->dmapx & 0x40) ?
                                    pChan->dasbx : pChan->a1bx) << 16;
        const Uint32 addr = bank | *pOffset;
        const Uint8 *mem = m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].pMem;
        /* CGRAM cannot change the A-bus mapping. Fetch mapped source bytes
           without repeating bank resolution, but keep each bus value and
           eight-clock debit before the next byte's HBlank guard. */
        if (mem && m_pCanonicalPPUWrite &&
            !m_pCPU->Bank[0x2122u >> SNCPU_BANK_SHIFT].bRAM &&
            m_pCPU->Bank[0x2122u >> SNCPU_BANK_SHIFT].pWriteTrapFunc == m_pCanonicalPPUWrite &&
            (addr & SNCPU_BANK_MASK) != SNCPU_BANK_MASK &&
            !IsABusForbidden(addr) && !IsABusForbidden(addr+1))
        {
            for (Uint32 i = 0; i < 2; ++i) {
                const Uint8 data = mem[addr+i];
                m_pCPU->uOpenBus = data;
                WriteHDMACGRAMByte(uLine, data);
                ++*pOffset;
                ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
            }
#if SNDBG_LOG
            g_DbgHDMACGRAMBytes += 2;
#endif
            return;
        }
        for (Uint32 i = 0; i < 2; ++i)
        {
            Uint8 data = ReadABus(bank | *pOffset);
            WriteHDMACGRAMByte(uLine, data);
            ++*pOffset;
            ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
        }
#if SNDBG_LOG
        g_DbgHDMACGRAMBytes += 2;
#endif
        return;
    }

    // Common Mode 7/Mode 1 raster scroll and matrix updates: fixed port,
    // A->B, with no B-bus memory access. Preserve byte ordering and fallback.
    if (!(pChan->dmapx & 0x80) && (uMode == 2 || uMode == 6) &&
        ((pChan->bbadx >= 0x0d && pChan->bbadx <= 0x14) ||
         (pChan->bbadx >= 0x1b && pChan->bbadx <= 0x20)))
    {
        Uint16 *offset = (pChan->dmapx & 0x40) ? &pChan->dasx : &pChan->a2ax;
        const Uint32 bank = (Uint32)((pChan->dmapx & 0x40) ? pChan->dasbx : pChan->a1bx) << 16;
        const Uint32 port = 0x2100u | pChan->bbadx;
        /* Two mapped, side-effect-free source bytes to a queue-only port can
           be admitted atomically. No device observes the intermediate bus
           value or clock; the final bus, 16-bit pointer and both 8-clock
           debits match the byte path. Any trap, A-bus restriction, boundary,
           or insufficient queue space keeps the original ordered path. */
#if SNPPU_WRITEQUEUE
        const Uint32 addr = bank | *offset;
        if (m_pPPU && (addr & SNCPU_BANK_MASK) != SNCPU_BANK_MASK &&
            !IsABusForbidden(addr) && !IsABusForbidden(addr + 1))
        {
            const Uint8 *mem = m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].pMem;
            if (mem)
            {
                const Uint8 low = mem[addr], high = mem[addr + 1];
                if (TryHDMARegisterGroup(uLine,pChan->bbadx,pTransfer,mem+addr,2))
                {
                    *offset += 2;
                    ConsumeMasterClocks(2*SNCPU_CYCLE_SLOW);
                    return;
                }
                if (m_pPPU->EnqueueWritePair(uLine, port, low, high))
                {
                    m_pCPU->uOpenBus = high;
                    *offset += 2;
                    ConsumeMasterClocks(2 * SNCPU_CYCLE_SLOW);
#if SNDBG_LOG
                    if (pChan->bbadx <= 0x14) g_DbgHDMAScrollBytes += 2;
                    else g_DbgHDMAOtherBytes += 2;
                    g_DbgHDMAPairedWrites += 2;
#endif
                    return;
                }
            }
        }
#endif
        for (unsigned i = 0; i < 2; ++i) {
            Uint8 data = ReadABus(bank | *offset);
            if (!m_pPPU->EnqueueWrite(uLine, port, data, FALSE))
                SnesHDMAWriteB8(m_pCPU, pChan->bbadx, data);
            ++*offset;
            ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
        }
#if SNDBG_LOG
        if (pChan->bbadx <= 0x14) g_DbgHDMAScrollBytes += 2;
        else g_DbgHDMAOtherBytes += 2;
#endif
        return;
    }

    // The bank, address register and direction are constant for this
    // transfer pattern. Keep the offset in the channel so each byte still
    // wraps at 16 bits before the next A-bus access.
    Uint16 *offset = (pChan->dmapx & 0x40) ? &pChan->dasx : &pChan->a2ax;
    const Uint32 bank = (Uint32)((pChan->dmapx & 0x40) ?
                                pChan->dasbx : pChan->a1bx) << 16;

    if (pChan->dmapx & 0x80)
    {
        for (Uint32 i = 0; i < nBytes; ++i)
        {
            const Uint32 addrA = bank | *offset;
            const Uint8 portB = (Uint8)(pChan->bbadx + pTransfer[i]);
            // A WRAM-to-WRAM conflict on B->A writes FF to the A bus.
            const Uint8 data = (portB == 0x80 && IsWorkRAMAddress(addrA))
                ? 0xFF : SnesHDMARead8(m_pCPU, 0x2100u | portB);
            WriteABus(addrA, data);
            ++*offset;
            ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
        }
        return;
    }

    /* Multi-register scroll/matrix and window groups use the same scanline
       queue as the byte path. A mapped source and a whole-group reservation
       avoid intermediate calls/branches; no timed data port, CGADD or
       wrapped port can enter here. */
#if SNPPU_WRITEQUEUE
    if (nBytes > 1 && m_pPPU &&
        ((pChan->bbadx >= 0x0d && pChan->bbadx + pTransfer[nBytes-1] <= 0x14) ||
         (pChan->bbadx >= 0x1b && pChan->bbadx + pTransfer[nBytes-1] <= 0x20) ||
         (pChan->bbadx >= 0x23 && pChan->bbadx + pTransfer[nBytes-1] <= 0x32)))
    {
        const Uint32 addr = bank | *offset;
        if ((addr & SNCPU_BANK_MASK) <= SNCPU_BANK_MASK - (nBytes - 1))
        {
            const Uint8 *mem = m_pCPU->Bank[addr >> SNCPU_BANK_SHIFT].pMem;
            Bool allowed = mem != NULL;
            // This group is already proven to stay inside one CPU bank.
            // In WRAM/full cartridge banks (bank bit 6 set), none of its
            // bytes can address the system-only forbidden A-bus registers.
            if (!(addr & 0x400000u))
                for (Uint32 i = 0; allowed && i < nBytes; ++i)
                    allowed = !IsABusForbidden(addr + i);
            if (allowed && TryHDMARegisterGroup(uLine,pChan->bbadx,pTransfer,mem+addr,nBytes))
            {
                *offset += nBytes;
                ConsumeMasterClocks(nBytes*SNCPU_CYCLE_SLOW);
                return;
            }
            if (allowed && m_pPPU->EnqueueHDMAGroup(uLine,
                    0x2100u | pChan->bbadx, pTransfer, mem + addr, nBytes))
            {
                m_pCPU->uOpenBus = mem[addr + nBytes - 1];
                *offset += nBytes;
                ConsumeMasterClocks(nBytes * SNCPU_CYCLE_SLOW);
#if SNDBG_LOG
                if (pChan->bbadx <= 0x14) g_DbgHDMAScrollBytes += nBytes;
                else if (pChan->bbadx >= 0x23) g_DbgHDMAWindowColorBytes += nBytes;
                else g_DbgHDMAOtherBytes += nBytes;
                g_DbgHDMAGroupBytes += nBytes;
#endif
                return;
            }
        }
    }
#endif

    for (Uint32 i = 0; i < nBytes; ++i)
    {
        const Uint32 addrA = bank | *offset;
        const Uint8 portB = (Uint8)(pChan->bbadx + pTransfer[i]);
        // On A->B WRAM conflict neither bus is accessed.
        if (portB != 0x80 || !IsWorkRAMAddress(addrA))
        {
            const Uint8 data = ReadABus(addrA);
            if (portB == 0x22)
                WriteHDMACGRAMByte(uLine, data);
            else if (portB == 0x21 && TryHDMACGADD(uLine, data))
                ; // address latch applied without queueing
            else if (!SnesHDMATryQueuePPUWrite(m_pPPU, uLine, portB, data))
                SnesHDMAWriteB8(m_pCPU, portB, data);
#if SNDBG_LOG
            if (portB >= 0x0D && portB <= 0x14)
                g_DbgHDMAScrollBytes++;
            else if (portB == 0x22)
                g_DbgHDMACGRAMBytes++;
            else if (portB >= 0x23 && portB <= 0x32)
                g_DbgHDMAWindowColorBytes++;
            else
                g_DbgHDMAOtherBytes++;
#endif
        }
        ++*offset;
        ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
    }
}

void SnesDMAC::ProcessMDMA()
{
	if (!m_MDMAEnable)
		return;

	/* Manual DMA waits for an 8-clock boundary, pays one global 8-clock
	   startup, then 8 clocks once per active channel before its bytes. */
	if (!m_bDMATimingActive)
	{
		BeginDMATiming();
		ConsumeMasterClocks(8);
	}

	Uint32 uChan = 0;
	while (m_MDMAEnable && m_pCPU->Cycles > 0 && uChan < SNESDMAC_CHANNEL_NUM)
	{
		Uint8 uMask = (Uint8)(1 << uChan);
		if (m_MDMAEnable & uMask)
		{
			if (!(m_MDMAStartedMask & uMask))
			{
				m_MDMAStartedMask |= uMask;
				ConsumeMasterClocks(8);
				if (m_pCPU->Cycles <= 0)
					break;
			}
			ProcessMDMAChFast(uChan);
		}
		if (!(m_MDMAEnable & uMask))
			uChan++;
	}

	if (!m_MDMAEnable)
	{
		EndDMATiming();
		m_MDMAStartedMask = 0;
	}
}

void SnesDMAC::ProcessHDMA(Uint32 uLine)
{
	m_uVideoLine = uLine;
	Uint8 uActive = m_HDMAEnable & ~m_HDMAEnded;

#if SNESDMAC_HDMA_ACTIVE_LIST
    const Uint8 endedBefore = m_HDMAEnded;
#endif
	if (!uActive)
		return;

	/* When MDMA is already running, HDMA steals its clocks inside the same
	   synchronized DMA session. Otherwise this HBlank owns start/end sync. */
	Bool bOwnTiming = m_bDMATimingActive ? FALSE : TRUE;
	if (bOwnTiming)
		BeginDMATiming();

#if SNDBG_LOG
	Uint32 _tHDMAData = ProfCtrGetCycle();
	g_DbgHDMALines++;
#endif

	CancelMDMAForHDMA(uActive);

	/* Mesen performs every channel's data phase first, followed by every
	   channel's counter/table phase.  Interleaving those phases changes both
	   B-bus side effects and the point at which IRQ/NMI can be observed. */
	ConsumeMasterClocks(SNCPU_CYCLE_SLOW);
    const Uint8 uTransfer = uActive & m_HDMADoTransfer;
    if (uTransfer)
    {
#if SNESDMAC_HDMA_ACTIVE_LIST
	for (Uint32 uActiveIndex = 0; uActiveIndex < m_HDMAActiveCount; uActiveIndex++)
	{
		Uint32 uChan = m_HDMAActiveList[uActiveIndex];
		Uint8 uMask = (Uint8)(1 << uChan);
		if (uTransfer & uMask)
#else
	for (Uint32 uChan = 0; uChan < SNESDMAC_CHANNEL_NUM; uChan++)
	{
		Uint8 uMask = (Uint8)(1 << uChan);
		if (uTransfer & uMask)
#endif
		{
#if SNDBG_LOG
			g_DbgHDMATransferChannels++;
#endif
			ProcessHDMACh(uChan, uLine);
		}
	}
    }

#if SNDBG_LOG
	g_TmgCycHDMAData += ProfCtrGetCycle() - _tHDMAData;
	Uint32 _tHDMATable = ProfCtrGetCycle();
#endif

#if SNESDMAC_HDMA_ACTIVE_LIST
	for (Uint32 uActiveIndex = 0; uActiveIndex < m_HDMAActiveCount; uActiveIndex++)
	{
		Uint32 uChan = m_HDMAActiveList[uActiveIndex];
		Uint8 uMask = (Uint8)(1 << uChan);
		SnesDMAChT *pChan;
		Uint8 uNewCounter;

		if (!(uActive & uMask))
			continue;
#else
	for (Uint32 uChan = 0; uChan < SNESDMAC_CHANNEL_NUM; uChan++)
	{
		Uint8 uMask = (Uint8)(1 << uChan);
		SnesDMAChT *pChan;
		Uint8 uNewCounter;

		if (!(uActive & uMask))
			continue;
#endif

#if SNDBG_LOG
		g_DbgHDMAActiveChannels++;
#endif

		pChan = &m_Channels[uChan];
		pChan->ntlrx--;
		if (pChan->ntlrx & 0x80)
			m_HDMADoTransfer |= uMask;
		else
			m_HDMADoTransfer &= ~uMask;

		/* The S-CPU performs this table read on every active scanline.  Its
		   value is discarded until the seven-bit line counter reaches zero. */
		uNewCounter = ReadABus(
			(Uint16)pChan->a2ax | (pChan->a1bx << 16));
		ConsumeMasterClocks(SNCPU_CYCLE_SLOW);

		if ((pChan->ntlrx & 0x7F) == 0)
		{
			pChan->ntlrx = uNewCounter;
			pChan->a2ax++;

            if (pChan->dmapx & 0x40)
            {
                Uint8 higher = (Uint8)~((1u << (uChan + 1)) - 1u);
                Bool last = !((m_HDMAEnable & ~m_HDMAEnded) & higher);
                /* Last terminating indirect channel reads one high byte. */
                pChan->dasx = ReadHDMAIndirect(pChan, uNewCounter == 0 && last);
            }

			if (uNewCounter == 0)
				m_HDMAEnded |= uMask;
			m_HDMADoTransfer |= uMask;
		}
	}
#if SNDBG_LOG
	g_TmgCycHDMATable += ProfCtrGetCycle() - _tHDMATable;
#endif
#if SNESDMAC_HDMA_ACTIVE_LIST
    // Remove stopped channels from both hot loops until the next frame.
    if (endedBefore != m_HDMAEnded) RebuildHDMAActiveList();
#endif
	if (bOwnTiming || !m_MDMAEnable)
		EndDMATiming();
}

void SnesDMAC::Reset()
{
	memset(m_Channels, 0xFF, sizeof(m_Channels));
	m_MDMAEnable = 0;
	m_HDMAEnable = 0;
	m_HDMAEnded = 0;
	m_HDMADoTransfer = 0;
#if SNESDMAC_HDMA_ACTIVE_LIST
	m_HDMAActiveCount = 0;
	memset(m_HDMAActiveList, 0, sizeof(m_HDMAActiveList));
#endif
	m_MDMAStartedMask = 0;
	m_bDMATimingActive = FALSE;
	m_uDMAClockCounter = 0;
}
