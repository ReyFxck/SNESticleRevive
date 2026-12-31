/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snppu behavior for SNES picture processing.
 */

#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "types.h"
#include "console.h"
#include "snppu.h"
#include "snppuvramlane.h"
#include "prof.h"
#include "sntiming.h"
#include "sndebug.h"
#include "sndbglog.h"
#include "sntargetprofile.h"

#define SNPPU_VERSION_5C77 (0x01)
#define SNPPU_VERSION_5C78 (0x03)

Bool SnesPPU::IsActiveDisplay(Uint32 uLine) const
{
	return !IsForceBlank() && uLine > 0 && uLine < (m_uFrameVisibleLines + 1u);
}

Bool SnesPPU::CanAccessVRAM(Uint32 uLine) const
{
	return IsForceBlank() || uLine >= (m_uFrameVisibleLines + 1u);
}

Bool SnesPPU::CanAccessCGRAM(Uint32 uLine, Uint32 uHClock) const
{
	return IsForceBlank() || uLine == 0 ||
	       uLine >= (m_uFrameVisibleLines + 1u) ||
	       uHClock < 88u || uHClock >= 1096u;
}

Uint16 SnesPPU::ResolveActiveOAMAddress(Uint32 uLine, Uint32 uHClock)
{
	if (!IsActiveDisplay(uLine))
		return (Uint16)(m_Regs.oamaddr.w & 0x3FF);

	/* H=0..255: sprite evaluation advances one object every two PPU clocks.
	   Afterwards the renderer's already-built per-line list gives the sprite
	   whose attributes/tiles own the OAM bus. */
	if (uHClock <= 255u * 4u)
	{
		Uint32 uStart = m_Regs.oampri.w & 0x7F;
		Uint32 uPpuClock = uHClock >> 2;
		Uint32 uAdvance = (uPpuClock + 1u) >> 1;
		return (Uint16)(((uStart + uAdvance) & 0x7F) << 2);
	}

	if (m_pRender)
	{
		Uint16 uAddress = m_pRender->GetInternalOAMAddress(uLine, uHClock);
		if (uAddress != 0xFFFF)
			return uAddress & 0x3FF;
	}

	return (Uint16)((m_Regs.oampri.w & 0x7F) << 2);
}

void SnesPPU::WriteCGDATATimed(Uint8 uData, Uint32 uAddress)
{
#if SNDBG_LOG
	g_DbgCGRAMWrites++;
#endif
#if SNDBG_DEEP
	g_DbgPPURegWrites[0x22]++;
#endif
	uAddress &= SNESPPU_CGRAM_NUM - 1;

	if (!(m_Regs.cgadd.w & 1))
	{
		m_CGRAMLatch = uData;
	}
	else
	{
		Uint16 uColor = (Uint16)m_CGRAMLatch |
		                ((Uint16)(uData & 0x7F) << 8);
		Bool bChanged = m_CGRAM[uAddress] != uColor;
		m_CGRAM[uAddress] = uColor;
#if SNDBG_LOG
		g_DbgCGRAMCommits++;
		if (!bChanged) g_DbgCGRAMUnchanged++;
#endif
		if (bChanged && m_pRender)
			m_pRender->UpdateCGRAM(uAddress, uColor);
	}
	m_Regs.cgadd.w++;
}

void SnesPPU::WriteCGDATA(Uint8 uData)
{
	WriteCGDATATimed(uData, (m_Regs.cgadd.w >> 1) &
	                         (SNESPPU_CGRAM_NUM - 1));
}

/* MDMA already established VBlank/forced blank. Write complete palette
   colors without a per-byte call or a redundant low/high phase check.
   Odd starts/tails and the 16-bit CGADD wrap still use the real latch. */
void SnesPPU::WriteCGRAMBlock(const Uint8 *data, Int32 count)
{
    if (count <= 0) return;
    if (m_Regs.cgadd.w & 1u) {
        WriteCGDATA(*data++);
        --count;
    }
    while (count >= 2) {
#if SNDBG_LOG
        ++g_DbgCGRAMWrites;
#endif
#if SNDBG_DEEP
        ++g_DbgPPURegWrites[0x22];
#endif
        m_CGRAMLatch = data[0];
        ++m_Regs.cgadd.w;
        WriteCGDATATimed(data[1], (m_Regs.cgadd.w >> 1) &
                                  (SNESPPU_CGRAM_NUM - 1));
        data += 2;
        count -= 2;
    }
    if (count) WriteCGDATAAlreadySynced(*data);
}

Uint8 SnesPPU::ReadCGDATATimed(Uint32 uAddress)
{
	Uint8 uData;
	uAddress &= SNESPPU_CGRAM_NUM - 1;
	if (!(m_Regs.cgadd.w & 1))
		uData = (Uint8)(m_CGRAM[uAddress] & 0xFF);
	else
		uData = (Uint8)(((m_CGRAM[uAddress] >> 8) & 0x7F) |
		                (m_PPU2OpenBus & 0x80));
	m_Regs.cgadd.w++;
	m_PPU2OpenBus = uData;
	return uData;
}

Uint8 SnesPPU::ReadCGDATA()
{
	return ReadCGDATATimed((m_Regs.cgadd.w >> 1) &
	                       (SNESPPU_CGRAM_NUM - 1));
}

static Uint32 _SwizzleVramAddr(Uint32 uVramAddr, Uint32 uFullGraphic)
{
	switch (uFullGraphic)
	{
	case 0:
	default:
		//	0: 0aaaaaaaaaaaaaaa -> 0aaaaaaaaaaaaaaa
		return uVramAddr & 0x7FFF;

	case 1:
		// 32:  0aaaaaaabbbccccc -> 0aaaaaaacccccbbb
		return (uVramAddr & 0x7F00) | ((uVramAddr &0x1F)<<3) | ((uVramAddr>>5) & 0x07);

	case 2:
		//	64:  0aaaaaabbbcccccc -> 0aaaaaaccccccbbb
		return (uVramAddr & 0x7E00) | ((uVramAddr &0x3F)<<3) | ((uVramAddr>>6) & 0x07);

	case 3:
		//	128: 0aaaaabbbccccccc -> 0aaaaacccccccbbb
		return (uVramAddr & 0x7C00) | ((uVramAddr &0x7F)<<3) | ((uVramAddr>>7) & 0x07);
	}
}

void SnesPPU::WriteVMDATALTimed(Uint8 uData, Bool bAllow)
{
#if SNDBG_LOG
	g_DbgVRAMWrites++;
#endif
#if SNDBG_DEEP
	g_DbgPPURegWrites[0x18]++;
#endif
	SnesReg16T *pVram = (SnesReg16T *)m_VRAM;
	Uint32 uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w,
	                                    (m_Regs.vmain >> 2) & 3);

	/* In active display VRAM rejects the write, but VMADD still advances. */
	if (bAllow)
	{
		if (pVram[uVramAddr].b.l != uData)
		{
			pVram[uVramAddr].b.l = uData;
			if (m_pRender) m_pRender->UpdateVRAM(uVramAddr);
		}
#if SNDBG_LOG
		else ++g_DbgVRAMIdenticalBytes;
#endif
	}
	m_Regs.vmaddr.w += m_Regs.vminc[0];
}

void SnesPPU::WriteVMDATAL(Uint8 uData)
{
	WriteVMDATALTimed(uData, TRUE);
}

void SnesPPU::WriteVMDATAHTimed(Uint8 uData, Bool bAllow)
{
#if SNDBG_LOG
	g_DbgVRAMWrites++;
#endif
#if SNDBG_DEEP
	g_DbgPPURegWrites[0x19]++;
#endif
	SnesReg16T *pVram = (SnesReg16T *)m_VRAM;
	Uint32 uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w,
	                                    (m_Regs.vmain >> 2) & 3);

	/* In active display VRAM rejects the write, but VMADD still advances. */
	if (bAllow)
	{
		if (pVram[uVramAddr].b.h != uData)
		{
			pVram[uVramAddr].b.h = uData;
			if (m_pRender) m_pRender->UpdateVRAM(uVramAddr);
		}
#if SNDBG_LOG
		else ++g_DbgVRAMIdenticalBytes;
#endif
	}
	m_Regs.vmaddr.w += m_Regs.vminc[1];
}

void SnesPPU::WriteVMDATAH(Uint8 uData)
{
	WriteVMDATAHTimed(uData, TRUE);
}

void SnesPPU::WriteVMDATALH(Uint8 uDataL, Uint8 uDataH)
{
#if SNDBG_LOG
	g_DbgVRAMWrites += 2;
#endif
#if SNDBG_DEEP
	g_DbgPPURegWrites[0x18]++;
	g_DbgPPURegWrites[0x19]++;
#endif

	if (!CanAccessVRAM(m_uLine))
	{
		/* Neither byte reaches VRAM; both address side effects remain. */
		m_Regs.vmaddr.w += m_Regs.vminc[0] + m_Regs.vminc[1];
	}
	else
	{
		SnesReg16T *pVram = (SnesReg16T *)m_VRAM;
		Uint32 uVramAddr, uFirstVramAddr;

		// calculate vram address
		uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w, (m_Regs.vmain >> 2) & 3);
		uFirstVramAddr = uVramAddr;
		// write to vram
		const Bool bLowChanged = pVram[uVramAddr].b.l != uDataL;
		if (bLowChanged) pVram[uVramAddr].b.l = uDataL;

		if (m_Regs.vminc[0])
		{
			// increment vram addr
			m_Regs.vmaddr.w += m_Regs.vminc[0];
			// re-calculate vram address
			uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w, (m_Regs.vmain >> 2) & 3);
		}

		// write to vram
		const Bool bHighChanged = pVram[uVramAddr].b.h != uDataH;
		if (bHighChanged) pVram[uVramAddr].b.h = uDataH;
#if SNDBG_LOG
		g_DbgVRAMIdenticalBytes += (!bLowChanged) + (!bHighChanged);
#endif

		// increment vram addr
		m_Regs.vmaddr.w += m_Regs.vminc[1];

		if (m_pRender)
		{
			if (bLowChanged) m_pRender->UpdateVRAM(uFirstVramAddr);
			if (bHighChanged && (!bLowChanged || uVramAddr != uFirstVramAddr))
				m_pRender->UpdateVRAM(uVramAddr);
		}
	}
}

/* DMA modes 0/2/6 may upload either VRAM byte lane independently (Mode 7
   separates its map and pixel bytes). The existing DMA chunk already
   establishes VBlank/forced blank; no guest access or rendering happens
   in its middle. Defer only renderer dirtiness, never the data or clocks. */
void SnesPPU::WriteVMDATALaneBlock(const Uint8 *pData, Int32 nBytes, Bool high)
{
    if (nBytes <= 0) return;
    const Uint32 port = high ? 1u : 0u;
    if (nBytes >= 2 && nBytes <= 0x8000 &&
        ((m_Regs.vmain >> 2) & 3) == 0 && m_Regs.vminc[port] == 1)
    {
        const Uint32 count = (Uint32)nBytes;
        const Uint32 first = m_Regs.vmaddr.w & 0x7fffu;
        const SnesPPUVramLaneResult changed = high
            ? SnesPPUCopyVRAMLane<8>(m_VRAM, first, pData, count)
            : SnesPPUCopyVRAMLane<0>(m_VRAM, first, pData, count);
        m_Regs.vmaddr.w = (Uint16)(m_Regs.vmaddr.w + count);
#if SNDBG_LOG
        g_DbgVRAMWrites += count;
        g_DbgVRAMIdenticalBytes += changed.identical;
        if (changed.first == count) ++g_DbgVRAMIdenticalBlocks;
#endif
#if SNDBG_DEEP
        g_DbgPPURegWrites[0x18 + port] += count;
#endif
        if (m_pRender && changed.first < changed.end)
            m_pRender->UpdateVRAMRange((first + changed.first) & 0x7fffu,
                                       changed.end - changed.first);
        return;
    }
    // All remapped, non-unit, and non-incrementing phases retain the
    // original port path, including 16-bit VMADD wrap and debug counts.
    if (high)
        while (nBytes-- > 0) WriteVMDATAH(*pData++);
    else
        while (nBytes-- > 0) WriteVMDATAL(*pData++);
}

void SnesPPU::WriteVMDATABlock(const Uint8 *pData, Int32 nBytes)
{
	/* DMA mode 1 to $2118/$2119 is by far the most common path for tile
	   uploads. With normal address mapping and increment-after-high, each
	   byte pair is one consecutive VRAM word. Copy those words here and
	   invalidate the renderer once for the whole burst instead of making
	   thousands of calls through WriteVMDATALH(). */

	if (nBytes <= 0) return;
	if (!CanAccessVRAM(m_uLine))
	{
		/* Blocked writes must not be replayed next frame, even the odd tail. */
		const Uint32 hi = (Uint32)nBytes >> 1;
		const Uint32 lo = hi + ((Uint32)nBytes & 1u);
		m_Regs.vmaddr.w = (Uint16)(m_Regs.vmaddr.w +
			lo * m_Regs.vminc[0] + hi * m_Regs.vminc[1]);
#if SNDBG_LOG
		g_DbgVRAMWrites += (Uint32)nBytes;
#endif
#if SNDBG_DEEP
		g_DbgPPURegWrites[0x18] += lo;
		g_DbgPPURegWrites[0x19] += hi;
#endif
		return;
	}

	if (nBytes >= 2 &&
	    ((m_Regs.vmain >> 2) & 3) == 0 &&
	    m_Regs.vminc[0] == 0 && m_Regs.vminc[1] == 1)
	{
        const Int32 nWords = nBytes >> 1;
        Int32 nWordsLeft = nWords;
#if SNDBG_LOG
        Int32 nIdentical = 0;
#endif
        while (nWordsLeft > 0)
        {
            const Uint32 uPhysical = m_Regs.vmaddr.w & 0x7FFFu;
            Int32 nChunk = 0x8000 - (Int32)uPhysical;
            if (nChunk > nWordsLeft) nChunk = nWordsLeft;
            Uint16 *dstWords = m_VRAM + uPhysical;

            Int32 first = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            // Most repeated tile DMA is aligned. Keep the wide prefix test
            // and start the exact scan only at the first differing block.
            typedef Uint32 AliasWord __attribute__((may_alias));
            if (nChunk >= 8 && (((uintptr_t)pData | (uintptr_t)dstWords) & 3u) == 0)
            {
                const AliasWord *src = (const AliasWord *)pData;
                const AliasWord *dst = (const AliasWord *)dstWords;
                while (first + 8 <= nChunk)
                {
                    const Uint32 diff = (src[0] ^ dst[0]) | (src[1] ^ dst[1]) |
                        (src[2] ^ dst[2]) | (src[3] ^ dst[3]);
                    if (diff) break;
                    src += 4;
                    dst += 4;
                    first += 8;
                }
            }
#endif
            for (; first < nChunk; ++first)
            {
                const Uint16 word = (Uint16)pData[first*2] | ((Uint16)pData[first*2+1] << 8);
                if (dstWords[first] != word) break;
            }

            // An animation can change the front of a long upload while
            // leaving the neighboring tiles intact. Do not invalidate
            // their decoded rows along with the actual changes.
            Int32 end = nChunk;
            if (first != nChunk)
            {
                while (end > first + 1)
                {
                    const Int32 i = end - 1;
                    const Uint16 word = (Uint16)pData[i*2] | ((Uint16)pData[i*2+1] << 8);
                    if (dstWords[i] != word) break;
                    --end;
                }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                memcpy(dstWords + first, pData + first*2, (Uint32)(end - first)*2u);
#else
                for (Int32 i = first; i < end; ++i)
                    dstWords[i] = (Uint16)pData[i*2] | ((Uint16)pData[i*2+1] << 8);
#endif
                if (m_pRender)
                    m_pRender->UpdateVRAMRange(uPhysical + (Uint32)first, (Uint32)(end - first));
            }

#if SNDBG_LOG
            nIdentical += first + nChunk - end;
#endif
            pData += nChunk * 2;
            m_Regs.vmaddr.w = (Uint16)(m_Regs.vmaddr.w + nChunk);
            nWordsLeft -= nChunk;
        }

#if SNDBG_LOG
        g_DbgVRAMWrites += nWords * 2;
        g_DbgVRAMIdenticalBytes += (Uint32)nIdentical * 2u;
        if (nIdentical == nWords) ++g_DbgVRAMIdenticalBlocks;
#endif
#if SNDBG_DEEP
        g_DbgPPURegWrites[0x18] += (Uint32)nWords;
        g_DbgPPURegWrites[0x19] += (Uint32)nWords;
#endif

		nBytes -= nWords * 2;
	}
	else
	{
		while (nBytes >= 2)
		{
			WriteVMDATALH(pData[0], pData[1]);
			pData += 2;
			nBytes -= 2;
		}
	}

	/* An odd DMA length ends on $2118, so preserve the low-port increment
	   and latch behaviour for its final byte. */
	if (nBytes > 0)
		WriteVMDATAL(*pData);
}

Uint8 SnesPPU::ReadVMDATALTimed(Bool bAllow)
{
	Uint8 uData = m_Regs.vmreadlatch.b.l;
	if (m_Regs.vminc[0])
	{
		Uint32 uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w,
		                                    (m_Regs.vmain >> 2) & 3);
		m_Regs.vmreadlatch.w = bAllow ? m_VRAM[uVramAddr] : 0;
		m_Regs.vmaddr.w += m_Regs.vminc[0];
	}
	m_PPU1OpenBus = uData;
	return uData;
}

Uint8 SnesPPU::ReadVMDATAL()
{
	return ReadVMDATALTimed(TRUE);
}

Uint8 SnesPPU::ReadVMDATAHTimed(Bool bAllow)
{
	Uint8 uData = m_Regs.vmreadlatch.b.h;
	if (m_Regs.vminc[1])
	{
		Uint32 uVramAddr = _SwizzleVramAddr(m_Regs.vmaddr.w,
		                                    (m_Regs.vmain >> 2) & 3);
		m_Regs.vmreadlatch.w = bAllow ? m_VRAM[uVramAddr] : 0;
		m_Regs.vmaddr.w += m_Regs.vminc[1];
	}
	m_PPU1OpenBus = uData;
	return uData;
}

Uint8 SnesPPU::ReadVMDATAH()
{
	return ReadVMDATAHTimed(TRUE);
}

static Uint32 _MapOAMAddress(Uint32 uAddress)
{
	uAddress &= 0x3FF;
	return (uAddress < 0x200) ? uAddress : 0x200 | (uAddress & 0x1F);
}

#if SNDBG_DEEP
static void _TracePPUControlWrite(Uint32 uPort, Uint8 uData, Uint32 uLine)
{
	static Uint32 s_uFrame = (Uint32)-1;
	static Uint32 s_uWrites = 0;

	if (!g_DbgCaptureActive)
		return;
	if (s_uFrame != g_DbgCaptureFrameNo)
	{
		s_uFrame = g_DbgCaptureFrameNo;
		s_uWrites = 0;
	}
	if (s_uWrites < 32)
	{
		DLog("[snes-ppu-write] f=%u line=%u port=%04X data=%02X",
			(unsigned)g_DbgCaptureFrameNo, (unsigned)uLine,
			(unsigned)uPort, (unsigned)uData);
	}
	s_uWrites++;
}

static void _TraceOAMAddressWrite(Uint32 uPort, Uint8 uData,
	Uint16 uOldAddress, Uint16 uOldBase, const SnesPPURegsT *pRegs)
{
	static Uint32 s_uFrame = (Uint32)-1;
	static Uint32 s_uWrites = 0;

	if (!g_DbgCaptureActive)
		return;

	if (s_uFrame != g_DbgCaptureFrameNo)
	{
		s_uFrame = g_DbgCaptureFrameNo;
		s_uWrites = 0;
	}

	/* Jogos normalmente escrevem o par uma vez por frame. O limite evita
	   transformar um caso patologico em milhares de linhas de diagnostico. */
	if (s_uWrites < 12)
	{
		DLog("[snes-oam-reg] f=%u port=%04X data=%02X addr=%04X>%04X base=%04X>%04X first=%u",
			(unsigned)g_DbgCaptureFrameNo, (unsigned)uPort,
			(unsigned)uData, (unsigned)uOldAddress,
			(unsigned)pRegs->oamaddr.w, (unsigned)uOldBase,
			(unsigned)pRegs->oamaddrlatch.w,
			(unsigned)pRegs->oampri.w);
	}
	s_uWrites++;
}
#endif

void SnesPPU::UpdateOAMPriority()
{
	Uint16 uOldPriority = m_Regs.oampri.w;

	m_Regs.oampri.w = (m_Regs.oamaddr.w & 0x8000)
		? ((m_Regs.oamaddr.w & 0x1FF) >> 2) : 0;

	if (m_Regs.oampri.w != uOldPriority && m_pRender)
		m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_OBJ);
}

void SnesPPU::WriteOAMDATATimed(Uint8 uData, Uint32 uAddress, Bool bActive)
{
#if SNDBG_LOG
	g_DbgOAMWrites++;
#endif
#if SNDBG_DEEP
	g_DbgPPURegWrites[0x04]++;
#endif
	Uint8 *pOamData = (Uint8 *)&m_OAM;
	uAddress &= 0x3FF;
	Bool bChanged = FALSE;

	if (!(uAddress & 1))
		m_OAMLatch = uData;

	if (uAddress & 0x200)
	{
		Uint32 uPhysical = _MapOAMAddress(uAddress);
		bChanged = pOamData[uPhysical] != uData;
		pOamData[uPhysical] = uData;
	}
	else if (uAddress & 1)
	{
		Uint32 uEven = uAddress & ~1u;
		bChanged = pOamData[uEven] != m_OAMLatch ||
		           pOamData[uAddress] != uData;
		pOamData[uEven] = m_OAMLatch;
		pOamData[uAddress] = uData;
	}

	if (bActive)
	{
		/* During rendering the same write also hits high OAM at the address
		   derived from the sprite-evaluation/fetch bus. */
		Uint32 uHigh = 0x200u | ((uAddress & 0x1F0u) >> 4);
		uHigh = _MapOAMAddress(uHigh);
		if (pOamData[uHigh] != uData) bChanged = TRUE;
		pOamData[uHigh] = uData;
	}

	/* Internal OAM address still advances independently of the address that
	   owned the rendering bus. */
	Uint32 uInternal = m_Regs.oamaddr.w & 0x3FF;
	m_Regs.oamaddr.w = (m_Regs.oamaddr.w & 0x8000) |
	                     ((uInternal + 1) & 0x3FF);
	UpdateOAMPriority();
	if (bChanged && m_pRender) m_pRender->UpdateOAM();
}

void SnesPPU::WriteOAMDATA(Uint8 uData)
{
	WriteOAMDATATimed(uData, m_Regs.oamaddr.w & 0x3FF, FALSE);
}

void SnesPPU::WriteOAMBlock(const Uint8 *pData, Int32 nBytes)
{
	Uint8 *pOamData = (Uint8 *)&m_OAM;
	Uint32 uAddress = m_Regs.oamaddr.w & 0x3FF;
	Bool bChanged = FALSE;

#if SNDBG_LOG
	g_DbgOAMWrites += nBytes;
#endif
#if SNDBG_DEEP
	if (nBytes > 0)
		g_DbgPPURegWrites[0x04] += (Uint32)nBytes;
#endif

	/* MDMA normally supplies aligned 256-byte chunks. For complete byte
	   pairs wholly inside physical OAM, the latch commits both bytes and
	   the first 32 high-table bytes map contiguously. Keep the byte loop
	   for odd starts/counts, mirrored high OAM, wrapping or overlapping
	   sources. The final even byte is still latched, including high OAM. */
	if (nBytes >= 8 && !(uAddress & 1u) && !(nBytes & 1) &&
	    uAddress < sizeof(m_OAM) && (Uint32)nBytes <= sizeof(m_OAM) - uAddress)
	{
		const uintptr_t src = (uintptr_t)pData;
		const uintptr_t dst = (uintptr_t)(pOamData + uAddress);
		const Uint32 size = (Uint32)nBytes;
		if ((src < dst ? dst - src : src - dst) >= size)
		{
			m_OAMLatch = pData[size - 2u];
#if SNDBG_LOG
            ++g_DbgOAMBlockFast;
            g_DbgOAMBlockBytes += size;
#endif
			if (memcmp(pOamData + uAddress, pData, size) != 0)
			{
				memcpy(pOamData + uAddress, pData, size);
				bChanged = TRUE;
			}
#if SNDBG_LOG
            else ++g_DbgOAMBlockIdentical;
#endif
			uAddress += size;
			nBytes = 0;
		}
	}

	/* OAM is normally refreshed by one 544-byte DMA every frame. Preserve
	   the low-table latch and high-table mirroring exactly, but publish the
	   final address/priority and renderer invalidation only once. */
	while (nBytes-- > 0)
	{
		Uint8 uData = *pData++;

		if (!(uAddress & 1))
			m_OAMLatch = uData;

		if (uAddress & 0x200)
		{
			Uint32 uPhysical = _MapOAMAddress(uAddress);
			if (pOamData[uPhysical] != uData)
				bChanged = TRUE;
			pOamData[uPhysical] = uData;
		}
		else if (uAddress & 1)
		{
			Uint32 uEven = uAddress & ~1;
			if (pOamData[uEven] != m_OAMLatch ||
			    pOamData[uAddress] != uData)
				bChanged = TRUE;
			pOamData[uEven] = m_OAMLatch;
			pOamData[uAddress] = uData;
		}

		uAddress = (uAddress + 1) & 0x3FF;
	}

	m_Regs.oamaddr.w = (m_Regs.oamaddr.w & 0x8000) | uAddress;
	UpdateOAMPriority();
	if (bChanged && m_pRender)
		m_pRender->UpdateOAM();
}

Uint8 SnesPPU::ReadOAMDATATimed(Uint32 uAddress)
{
	Uint8 *pOamData = (Uint8 *)&m_OAM;
	uAddress &= 0x3FF;
	Uint8 uData = pOamData[_MapOAMAddress(uAddress)];

	Uint32 uInternal = m_Regs.oamaddr.w & 0x3FF;
	m_Regs.oamaddr.w = (m_Regs.oamaddr.w & 0x8000) |
	                     ((uInternal + 1) & 0x3FF);
	UpdateOAMPriority();
	m_PPU1OpenBus = uData;
	return uData;
}

Uint8 SnesPPU::ReadOAMDATA()
{
	return ReadOAMDATATimed(m_Regs.oamaddr.w & 0x3FF);
}

void SnesPPU::UpdateMatMul()
{
	Int32 iMulA, iMulB;
	Int32 iProduct;

	iMulA = (Int16)m_Regs.m7a.w;
	iMulB = (Int16)m_Regs.m7b.w;

	iProduct = iMulA * (iMulB >> 8);

	m_Regs.mpyl = (Uint8)(iProduct  >> 0);
	m_Regs.mpym = (Uint8)(iProduct  >> 8);
	m_Regs.mpyh = (Uint8)(iProduct  >> 16);
}

void SnesPPU::WriteCGRAMTimed(Uint8 uData, Uint32 uLine, Uint32 uHClock)
{
    // A low byte only updates the latch; no palette-bus address is used.
    if (!(m_Regs.cgadd.w & 1u)) {
        WriteCGDATAAlreadySynced(uData);
        return;
    }
    const Uint32 requested = (m_Regs.cgadd.w >> 1) & (SNESPPU_CGRAM_NUM - 1);
    Uint32 address = requested;
    if (!CanAccessCGRAM(uLine, uHClock) && m_pRender) {
        const Uint16 internal = m_pRender->GetInternalCGRAMAddress(uLine, uHClock);
        // No current indexed scanline (e.g. brightness-zero shortcut). Do
        // not fabricate a write to backdrop entry zero from missing data.
        if (internal < SNESPPU_CGRAM_NUM) address = internal;
    }
#if SNDBG_LOG
    // Count only real changes to the backdrop, and distinguish explicit
    // CGADD=0 writes from active-display palette bus redirection.
    if (address == 0 && (m_Regs.cgadd.w & 1) &&
        m_CGRAM[0] != (Uint16)(m_CGRAMLatch | ((uData & 0x7fu) << 8)))
    {
        if (requested == 0) ++g_DbgCGRAMBackdropDirect;
        else ++g_DbgCGRAMBackdropRedirect;
        g_DbgCGRAMBackdropLastAddr = requested;
        g_DbgCGRAMBackdropLastHV = (uLine << 16) | (uHClock >> 2);
    }
#endif
    WriteCGDATATimed(uData, address);
}

void SnesPPU::WriteTimed(Uint32 uAddr, Uint8 uData,
	Uint32 uLine, Uint32 uHClock)
{
	uAddr &= 0xFFFF;

	switch (uAddr)
	{
	case 0x2104:
		WriteOAMDATATimed(uData, ResolveActiveOAMAddress(uLine, uHClock),
		                 IsActiveDisplay(uLine));
		return;

	case 0x2116:
		m_Regs.vmaddr.b.l = uData;
		m_Regs.vmreadlatch.w = CanAccessVRAM(uLine) ?
			m_VRAM[_SwizzleVramAddr(m_Regs.vmaddr.w,
			                       (m_Regs.vmain >> 2) & 3)] : 0;
		return;
	case 0x2117:
		m_Regs.vmaddr.b.h = uData & 0x7F;
		m_Regs.vmreadlatch.w = CanAccessVRAM(uLine) ?
			m_VRAM[_SwizzleVramAddr(m_Regs.vmaddr.w,
			                       (m_Regs.vmain >> 2) & 3)] : 0;
		return;

	case 0x2118:
		WriteVMDATALTimed(uData, CanAccessVRAM(uLine));
		return;
	case 0x2119:
		WriteVMDATAHTimed(uData, CanAccessVRAM(uLine));
		return;

	case 0x2122:
        WriteCGRAMTimed(uData, uLine, uHClock);
        return;
	default:
		Write8(uAddr, uData);
		return;
	}
}

Uint8 SnesPPU::ReadTimed(Uint32 uAddr, Uint8 uCpuOpenBus,
	Bool bCounterLatchEnabled, Uint32 uLine, Uint32 uHClock)
{
	uAddr &= 0xFFFF;
	switch (uAddr)
	{
	case 0x2138:
		return ReadOAMDATATimed(ResolveActiveOAMAddress(uLine, uHClock));
	case 0x2139:
		return ReadVMDATALTimed(CanAccessVRAM(uLine));
	case 0x213A:
		return ReadVMDATAHTimed(CanAccessVRAM(uLine));
	case 0x213B:
	{
		Uint32 uCGAddr = (m_Regs.cgadd.w >> 1) &
		                 (SNESPPU_CGRAM_NUM - 1);
		if (!CanAccessCGRAM(uLine, uHClock) && m_pRender) {
			const Uint16 internal = m_pRender->GetInternalCGRAMAddress(uLine, uHClock);
			if (internal < SNESPPU_CGRAM_NUM) uCGAddr = internal;
		}
		return ReadCGDATATimed(uCGAddr);
	}
	default:
		return Read8(uAddr, uCpuOpenBus, bCounterLatchEnabled);
	}
}

void SnesPPU::Write8(Uint32 uAddr, Uint8 uData)
{
	#if SNDBG_DEEP
	if (uAddr >= 0x2100 && uAddr < 0x2140)
	{
		Uint32 uPort = uAddr & 0x3F;
		/* Bulk data ports have aggregate counters; tracing every byte would
		   perturb the exact frame that the capture is meant to explain. */
		if (uPort != 0x04 && uPort != 0x18 && uPort != 0x19 &&
		    uPort != 0x22)
		{
			g_DbgPPURegWrites[uPort]++;
			_TracePPUControlWrite(uAddr, uData, m_uLine);
		}
	}
	#endif

	switch (uAddr)
	{
	case 0x2100:	// inidisp (screen display)
		m_Regs.inidisp = uData;
		break;

	case 0x2101:	// obsel (oam size)
		if (m_Regs.obsel != uData)
		{
			m_Regs.obsel = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_OBJ);
#if SNDBG_LOG
			// DLog("[snes-obj] OBSEL=%02X base=%d nameSel=%d baseSize=%d",
			// 	(int)uData, (int)(uData & 7), (int)((uData >> 3) & 3), (int)((uData >> 5) & 7));
#endif
		}
		break;

	case 0x2102:	// oamaddl (oam address low)
	{
	#if SNDBG_DEEP
		Uint16 uOldAddress = m_Regs.oamaddr.w;
		Uint16 uOldBase = m_Regs.oamaddrlatch.w;
#endif

		/* $2102/$2103 formam um endereco BASE separado do endereco interno
		   que $2104/$2138 incrementam. Escrever qualquer metade recarrega o
		   endereco interno a partir das duas ultimas metades gravadas. Usar
		   o endereco ja incrementado aqui desloca a OAM quando um jogo muda
		   apenas uma metade; esse e' o caso historico do Final Fight 2. */
		m_Regs.oamaddrlatch.w =
			(m_Regs.oamaddrlatch.w & 0x8200) | ((Uint16)uData << 1);
		m_Regs.oamaddr.w = m_Regs.oamaddrlatch.w;
		m_OAMLatch = 0;
		UpdateOAMPriority();
	#if SNDBG_DEEP
		_TraceOAMAddressWrite(uAddr, uData, uOldAddress, uOldBase, &m_Regs);
#endif
		break;
	}
	case 0x2103:	// oamaddh (oam address high)
	{
	#if SNDBG_DEEP
		Uint16 uOldAddress = m_Regs.oamaddr.w;
		Uint16 uOldBase = m_Regs.oamaddrlatch.w;
#endif

		m_Regs.oamaddrlatch.w =
			(m_Regs.oamaddrlatch.w & 0x01FE) |
			((uData & 0x01) << 9) | ((uData & 0x80) << 8);
		m_Regs.oamaddr.w = m_Regs.oamaddrlatch.w;
		m_OAMLatch = 0;
		UpdateOAMPriority();
	#if SNDBG_DEEP
		_TraceOAMAddressWrite(uAddr, uData, uOldAddress, uOldBase, &m_Regs);
#endif
		break;
	}

	case 0x2104:	// oamdata (oam data)
		WriteOAMDATA(uData);
		break;

	case 0x2105:	// bgmode (screen mode)
        if (m_Regs.bgmode!=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR | SNESPPURENDER_UPDATE_BGCHR);
		m_Regs.bgmode = uData;
		break;

	case 0x2106:	// mosaic (screen pixelation)
		/* Reload on the transition from all BG mosaic bits off to any on.
		   The next scanline tick consumes the extra count. */
		if (!(uData & 15u))
			m_uMosaicCounter = m_uMosaicBlockSize = 0;
		else if (!(m_Regs.mosaic & 15u))
		{
			m_uMosaicBlockSize = (uData >> 4) + 1;
			m_uMosaicCounter = m_uMosaicBlockSize + 1;
		}
		m_Regs.mosaic = uData;
		break;

	case 0x2107:	// bg1sc (BG1 vram location)
        if (m_Regs.bg1sc!=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR);
		m_Regs.bg1sc = uData;
		break;
	case 0x2108:	// bg2sc (BG2 vram location)
        if (m_Regs.bg2sc!=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR);
		m_Regs.bg2sc = uData;
		break;
	case 0x2109:	// bg3sc (BG3 vram location)
        if (m_Regs.bg3sc!=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR);
		m_Regs.bg3sc = uData;
		break;
	case 0x210A:	// bg4sc (BG4 vram location)
        if (m_Regs.bg4sc!=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR);
		m_Regs.bg4sc = uData;
		break;
	case 0x210B:	// bg12nba (BG1 & BG2 vram location)
        if (m_Regs.bg12nba !=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGCHR);
		m_Regs.bg12nba = uData;
		break;
	case 0x210C:	// bg34nba (BG3 & BG4 vram location)
        if (m_Regs.bg34nba !=uData)
		    m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_BGCHR);
		m_Regs.bg34nba = uData;
		break;

	case 0x210D:	// m7hofs + bg1hofs
		/* Mode 7 has its own 13-bit scroll and shares one byte latch with
		   every Mode 7 matrix/centre register. */
		m_Regs.m7hofs.w = ((uData << 8) | m_Regs.m7latch) & 0x1FFF;
		m_Regs.m7latch = uData;
		/* Horizontal BG scroll combines bits 3-7 from the common H/V latch
		   with bits 0-2 from the previous horizontal write. */
		m_Regs.bg1hofs.w = ((uData << 8) |
			(m_Regs.bgofslo & 0xF8) | (m_Regs.bghofslo & 0x07)) & 0x03FF;
		m_Regs.bgofslo = uData;
		m_Regs.bghofslo = uData;
		break;
	case 0x210E:	// m7vofs + bg1vofs
		m_Regs.m7vofs.w = ((uData << 8) | m_Regs.m7latch) & 0x1FFF;
		m_Regs.m7latch = uData;
		m_Regs.bg1vofs.w = ((uData << 8) | m_Regs.bgofslo) & 0x03FF;
		m_Regs.bgofslo = uData;
		break;
	case 0x210F:	// bg2hofs
		m_Regs.bg2hofs.w = ((uData << 8) |
			(m_Regs.bgofslo & 0xF8) | (m_Regs.bghofslo & 0x07)) & 0x03FF;
		m_Regs.bgofslo = uData;
		m_Regs.bghofslo = uData;
		break;
	case 0x2110:	// bg2vofs
		m_Regs.bg2vofs.w = ((uData << 8) | m_Regs.bgofslo) & 0x03FF;
		m_Regs.bgofslo = uData;
		break;
	case 0x2111:	// bg3hofs
		m_Regs.bg3hofs.w = ((uData << 8) |
			(m_Regs.bgofslo & 0xF8) | (m_Regs.bghofslo & 0x07)) & 0x03FF;
		m_Regs.bgofslo = uData;
		m_Regs.bghofslo = uData;
		break;
	case 0x2112:	// bg3vofs
		m_Regs.bg3vofs.w = ((uData << 8) | m_Regs.bgofslo) & 0x03FF;
		m_Regs.bgofslo = uData;
		break;
	case 0x2113:	// bg4hofs
		m_Regs.bg4hofs.w = ((uData << 8) |
			(m_Regs.bgofslo & 0xF8) | (m_Regs.bghofslo & 0x07)) & 0x03FF;
		m_Regs.bgofslo = uData;
		m_Regs.bghofslo = uData;
		break;
	case 0x2114:	// bg4vofs
		m_Regs.bg4vofs.w = ((uData << 8) | m_Regs.bgofslo) & 0x03FF;
		m_Regs.bgofslo = uData;
		break;

	case 0x2115:	// vmain (video port control)
		{
			static Uint8 _SNPPU_VramInc[4]={1,32,128,128};
			m_Regs.vmain = uData;
			if (uData & 0x80)
			{	// auto-inc on 2119
				m_Regs.vminc[0] = 0;
				m_Regs.vminc[1] = _SNPPU_VramInc[uData & 3];
			} else
			{
				m_Regs.vminc[0] = _SNPPU_VramInc[uData & 3];
				m_Regs.vminc[1] = 0;
			}
		}
		break;

	case 0x2116:	// vmaddl (video port address low)
		m_Regs.vmaddr.b.l = uData;
		m_Regs.vmreadlatch.w = m_VRAM[_SwizzleVramAddr(
			m_Regs.vmaddr.w, (m_Regs.vmain >> 2) & 3)];
		break;
	case 0x2117:	// vmaddh (video port address hi)
		m_Regs.vmaddr.b.h = uData & 0x7F;
		m_Regs.vmreadlatch.w = m_VRAM[_SwizzleVramAddr(
			m_Regs.vmaddr.w, (m_Regs.vmain >> 2) & 3)];
		break;

	case 0x2118:	// vmdatal (video port data low)
		WriteVMDATAL(uData);
		break;
	case 0x2119:	// vmdatah (video port data hi)
		WriteVMDATAH(uData);
		break;

	case 0x211A:	// m7sel (mode 7 setting)
		m_Regs.m7sel = uData;
		break;

	case 0x211B:	// m7a
		m_Regs.m7a.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		UpdateMatMul();
		break;
	case 0x211C:	// m7b
		m_Regs.m7b.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		UpdateMatMul();
		break;
	case 0x211D:	// m7c
		m_Regs.m7c.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		break;
	case 0x211E:	// m7d
		m_Regs.m7d.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		break;
	case 0x211F:	// m7x
		m_Regs.m7x.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		break;
	case 0x2120:	// m7y
		m_Regs.m7y.w = (uData << 8) | m_Regs.m7latch;
		m_Regs.m7latch = uData;
		break;

	case 0x2121:	// cgadd (color address)
		m_Regs.cgadd.w = uData << 1;
		break;
	case 0x2122:	// cgdata (color data)
		WriteCGDATA(uData);
		break;

	case 0x2123:	// window registers
		if (m_Regs.w12sel != uData)
		{
			m_Regs.w12sel = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2124:
		if (m_Regs.w34sel != uData)
		{
			m_Regs.w34sel = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2125:
		if (m_Regs.wobjsel != uData)
		{
			m_Regs.wobjsel = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2126:
		/* WH0 (Window 1 Left) - allow immediate update during active display
		   for per-scanline window effects (HUD clipping, speech bubbles, etc.). */
		if (m_Regs.wh0 != uData)
		{
			m_Regs.wh0 = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2127:
		/* WH1 (Window 1 Right) - allow immediate update during active display. */
		if (m_Regs.wh1 != uData)
		{
			m_Regs.wh1 = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2128:
		/* WH2 (Window 2 Left) - allow immediate update during active display. */
		if (m_Regs.wh2 != uData)
		{
			m_Regs.wh2 = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x2129:
		/* WH3 (Window 2 Right) - allow immediate update during active display. */
		if (m_Regs.wh3 != uData)
		{
			m_Regs.wh3 = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x212A:
		if (m_Regs.wbglog != uData)
		{
			m_Regs.wbglog = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;
	case 0x212B:
		if (m_Regs.wobjlog != uData)
		{
			m_Regs.wobjlog = uData;
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_WINDOW);
		}
		break;

	case 0x212C:	// TM (main screen designation)
		m_Regs.tm = uData;
		break;
	case 0x212D:	// TS (sub screen designation)
		m_Regs.ts = uData;
		break;
	case 0x212E:	// TMW (window mask main screen designation)
		m_Regs.tmw = uData;
		break;
	case 0x212F:	// TSW (window mask sub screen designation)
		m_Regs.tsw = uData;
		break;

	case 0x2130:	// CGWSEL
		m_Regs.cgwsel = uData;
		break;
	case 0x2131:	// CGADSUB
		m_Regs.cgadsub = uData;
		break;
	case 0x2132:	// COLDATA
		if (uData & 0x20)
		{
			// red
			m_Regs.coldata &= ~(0x1F << 0);
			m_Regs.coldata |= (uData & 0x1F) << 0;
		}

		if (uData & 0x40)
		{
			// green
			m_Regs.coldata &= ~(0x1F << 5);
			m_Regs.coldata |= (uData & 0x1F) << 5;
		}

		if (uData & 0x80)
		{
			// blue
			m_Regs.coldata &= ~(0x1F << 10);
			m_Regs.coldata |= (uData & 0x1F) << 10;
		}
		break;

	case 0x2133:	// SETINI (screen mode)
		/* Pseudo-hires/EXTBG are live renderer state. Overscan and screen
		   interlace are latched at BeginFrame(), matching the frame boundary.
		   OBJ interlace changes invalidate derived sprite data immediately. */
		if (((Uint8)m_Regs.setini ^ uData) & SNESPPU_SETINI_OBJ_INTERLACE)
			m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_OBJ);
		m_Regs.setini = uData;
		break;

	case 0x2134:
	    break;

	case 0x2135: //mpym
		break;

	case 0x2139:
		break;
	case 0x213A:
		break;

	default:
		#if SNES_DEBUG
        if (Snes_bDebugUnhandledIO)
            SnesDebugRead(uAddr);
		#endif
		break;

	}
}

void SnesPPU::LatchCounters(Uint16 uHCounter, Uint16 uVCounter)
{
	/* Latching does not reset the low/high read selectors.  Only a STAT78
	   read does that on hardware. */
	m_Regs.ophct.Reg.w = uHCounter & 0x01FF;
	m_Regs.opvct.Reg.w = uVCounter & 0x01FF;
	m_bCountersLatched = TRUE;
}

Uint8 SnesPPU::Read8(Uint32 uAddr, Uint8 uCpuOpenBus,
	Bool bCounterLatchEnabled)
{
	Uint8 uData;
	uAddr &= 0xFFFF;

	switch (uAddr)
	{
	case 0x2134: // MPYL
		uData = m_Regs.mpyl;
		m_PPU1OpenBus = uData;
		return uData;
	case 0x2135: // MPYM
		uData = m_Regs.mpym;
		m_PPU1OpenBus = uData;
		return uData;
	case 0x2136: // MPYH
		uData = m_Regs.mpyh;
		m_PPU1OpenBus = uData;
		return uData;
	case 0x2137: // SLHV returns the CPU data bus; the system owns latching.
		return uCpuOpenBus;
	case 0x2138: // OAMDATAREAD
		return ReadOAMDATA();
	case 0x2139: // VMDATALREAD
		return ReadVMDATAL();
	case 0x213A: // VMDATAHREAD
		return ReadVMDATAH();
	case 0x213B: // CGDATAREAD
		return ReadCGDATA();
	case 0x213C: // OPHCT
		if (!m_Regs.ophct.bFlip)
			uData = m_Regs.ophct.Reg.b.l;
		else
			uData = (Uint8)((m_Regs.ophct.Reg.b.h & 0x01) |
			                (m_PPU2OpenBus & 0xFE));
		m_Regs.ophct.bFlip = !m_Regs.ophct.bFlip;
		m_PPU2OpenBus = uData;
		return uData;
	case 0x213D: // OPVCT
		if (!m_Regs.opvct.bFlip)
			uData = m_Regs.opvct.Reg.b.l;
		else
			uData = (Uint8)((m_Regs.opvct.Reg.b.h & 0x01) |
			                (m_PPU2OpenBus & 0xFE));
		m_Regs.opvct.bFlip = !m_Regs.opvct.bFlip;
		m_PPU2OpenBus = uData;
		return uData;
	case 0x213E: // STAT77
		uData = (Uint8)((m_Regs.stat77 & 0xC1) |
		                (m_PPU1OpenBus & 0x10));
		m_PPU1OpenBus = uData;
		return uData;
	case 0x213F: // STAT78
		uData = (Uint8)((m_Regs.stat78 & 0x93) |
		                (m_bCountersLatched ? 0x40 : 0) |
		                (m_PPU2OpenBus & 0x20));
		if (bCounterLatchEnabled)
			m_bCountersLatched = FALSE;
		m_Regs.ophct.Reset();
		m_Regs.opvct.Reset();
		m_PPU2OpenBus = uData;
		return uData;
	default:
		break;
	}

	/* Write-only PPU registers whose low nibble aliases $2134-$2136 or
	   $2138-$213A expose PPU1's retained bus. All other ports expose the
	   CPU bus supplied by the memory manager. */
	{
		Uint16 uAlias = (Uint16)uAddr & 0x210F;
		if ((uAlias >= 0x2104 && uAlias <= 0x2106) ||
		    (uAlias >= 0x2108 && uAlias <= 0x210A))
			return m_PPU1OpenBus;
	}
	return uCpuOpenBus;
}

void SnesPPU::BeginFrame()
{
	m_uLine   = 0;
	m_uMosaicCounter = m_uMosaicBlockSize = 0;
    m_bVBlank = FALSE;
	/* OBJ range/time-over are sticky during a field and clear at vertical
	   counter wrap.  The renderer raises them as each scanline is evaluated. */
	m_Regs.stat77 &= (Uint8)~0xC0;

	/* $2133.2 selects 224/239 visible lines. $2133.0 selects interlace.
	   Latch both once per frame so mid-frame register writes cannot move
	   the current frame's VBlank boundary. */
	m_uFrameVisibleLines =
		(m_Regs.setini & SNESPPU_SETINI_OVERSCAN)
		? SNESPPU_VISIBLE_LINES_OVERSCAN
		: SNESPPU_VISIBLE_LINES_NORMAL;
	m_bFrameInterlace =
		(m_Regs.setini & SNESPPU_SETINI_INTERLACE) != 0;

}

void SnesPPU::EndFrame()
{
    /* This is the VBlank edge. STAT78.field changes later, when the
       physical V counter wraps at the end of the field. */
    m_bVBlank = TRUE;

    // forced blanking?
    if (!(m_Regs.inidisp & 0x80))
    {
        // reset oam addr to latched value
        // RTYPE-3 needs this
        m_Regs.oamaddr.w = m_Regs.oamaddrlatch.w;
		m_OAMLatch = 0;
		UpdateOAMPriority();
    }
}

void SnesPPU::AdvanceField()
{
	/* $213F.7 is the current field and toggles at vertical counter wrap,
	   not when VBlank begins. */
	m_Regs.stat78 ^= 0x80;
}

void SnesPPU::Sync(Uint32 uLine)
{
	if (!NeedsSync(uLine)) return;
	SNQueueElementT *pElement;
#if SNDBG_LOG
	Uint32 uAppliedWrites = 0;
#endif

    // are we rendering?
	if (!m_bVBlank)
	{
		while (m_uLine <= uLine)
		{
			// dequeue all pending writes before this line
			while ( (pElement=m_Queue.Dequeue(m_uLine)) != NULL)
			{
				// perform write
				Write8(pElement->uAddr, pElement->uData);
#if SNDBG_LOG
				uAppliedWrites++;
#endif
			}

            // are we within a frame?
            if (m_uLine > 0 && m_uLine <= m_uFrameVisibleLines)
            {
                // The queue supplies the register state of this rendered line.
                if (m_uLine == 1 && (m_Regs.mosaic & 15u))
                {
                    m_uMosaicBlockSize = (m_Regs.mosaic >> 4) + 1;
                    m_uMosaicCounter = m_uMosaicBlockSize + 1;
                }
                // A size write changes horizontal mosaic immediately, but
                // the active vertical block retains its original size.
                if (m_uMosaicCounter && !--m_uMosaicCounter)
                {
                    m_uMosaicBlockSize = (m_Regs.mosaic >> 4) + 1;
                    m_uMosaicCounter = m_uMosaicBlockSize;
                }
                // render a line
				PROF_ENTER("PPURender");
#if SNDBG_LOG
				Uint32 _tPPU = ProfCtrGetCycle();
				g_DbgPPURenderLines++;
#endif
				SNTARGET_BEGIN(_targetPPU);
				m_pRender->RenderLine(m_uLine);
				SNTARGET_END(PPU, _targetPPU);
#if SNDBG_LOG
				g_TmgCycPPU += ProfCtrGetCycle() - _tPPU;
#endif
				PROF_LEAVE("PPURender");
			}

			m_uLine  ++;
		}
	}

	// dequeue all pending writes
	while ( (pElement=m_Queue.Dequeue()) != NULL)
	{
		// perform write
		Write8(pElement->uAddr, pElement->uData);
#if SNDBG_LOG
		uAppliedWrites++;
#endif
	}
#if SNDBG_LOG
	g_DbgPPUAppliedWrites += uAppliedWrites;
#endif
}

void SnesPPU::SetVideoRegion(Bool bPAL)
{
	/* STAT78 ($213F) bit 4 is a hardware region flag:
	   0 = NTSC/60 Hz, 1 = PAL/50 Hz. Preserve the PPU2 version and field
	   bits while changing only the cartridge-visible region identity. */
	if (bPAL)
		m_Regs.stat78 |= 0x10;
	else
		m_Regs.stat78 &= (Uint8)~0x10;
}

void SnesPPU::Reset()
{
	m_pRender->SetUpdateFlags(SNESPPURENDER_UPDATE_ALL);
	m_Queue.Reset();
	m_uLine = 0;
	m_uMosaicCounter = m_uMosaicBlockSize = 0;
	m_bVBlank = FALSE;
	m_uFrameVisibleLines = SNESPPU_VISIBLE_LINES_NORMAL;
	m_bFrameInterlace = FALSE;

	memset(&m_Regs, 0, sizeof(m_Regs));
	memset(&m_CGRAM, 0, sizeof(m_CGRAM));
	m_pRender->InvalidateHiresPalette();
	memset(&m_VRAM, 0, sizeof(m_VRAM));
	memset(&m_OAM, 0, sizeof(m_OAM));
	m_pRender->UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
	m_OAMLatch = 0;
	m_CGRAMLatch = 0;
	m_PPU1OpenBus = 0;
	m_PPU2OpenBus = 0;
	m_bCountersLatched = FALSE;

	// confirmed:
	m_Regs.stat77 =  SNPPU_VERSION_5C77;
	m_Regs.stat78 =  SNPPU_VERSION_5C78;
}

SnesPPU::SnesPPU()
{
	m_pRender = NULL;
	m_OAMLatch = 0;
	m_CGRAMLatch = 0;
	m_PPU1OpenBus = 0;
	m_PPU2OpenBus = 0;
	m_bCountersLatched = FALSE;
	m_uLine = 0;
	m_uMosaicCounter = m_uMosaicBlockSize = 0;
	m_bVBlank = FALSE;
	m_uFrameVisibleLines = SNESPPU_VISIBLE_LINES_NORMAL;
	m_bFrameInterlace = FALSE;
}

#ifdef SNES_DEBUG

char *SnesPPU::GetRegName(Uint32 uAddr)
{
    switch (uAddr)
    {
	    case 0x2100: return (char *)"inidisp";
	    case 0x2101: return (char *)"obsel";
	    case 0x2102: return (char *)"oamaddl";
	    case 0x2103: return (char *)"oamaddh";
	    case 0x2104: return (char *)"oamdata";
	    case 0x2105: return (char *)"bgmode";
	    case 0x2106: return (char *)"mosaic";
	    case 0x2107: return (char *)"bg1sc";
	    case 0x2108: return (char *)"bg2sc";
	    case 0x2109: return (char *)"bg3sc";
	    case 0x210A: return (char *)"bg4sc";
	    case 0x210B: return (char *)"bg12nba";
	    case 0x210C: return (char *)"bg34nba";
	    case 0x210D: return (char *)"bg1hofs";
	    case 0x210E: return (char *)"bg1vofs";
	    case 0x210F: return (char *)"bg2hofs";
	    case 0x2110: return (char *)"bg2vofs";
	    case 0x2111: return (char *)"bg3hofs";
	    case 0x2112: return (char *)"bg3vofs";
	    case 0x2113: return (char *)"bg4hofs";
	    case 0x2114: return (char *)"bg4vofs";
	    case 0x2115: return (char *)"vmain";
	    case 0x2116: return (char *)"vmaddl";
	    case 0x2117: return (char *)"vmaddh";
	    case 0x2118: return (char *)"vmdatal";
	    case 0x2119: return (char *)"vmdatah";
	    case 0x211A: return (char *)"m7sel";
	    case 0x211B: return (char *)"m7a";
	    case 0x211C: return (char *)"m7b";
	    case 0x211D: return (char *)"m7c";
	    case 0x211E: return (char *)"m7d";
	    case 0x211F: return (char *)"m7x";
	    case 0x2120: return (char *)"m7y";
	    case 0x2121: return (char *)"cgadd";
	    case 0x2122: return (char *)"cgdata";
	    case 0x2123: return (char *)"w12sel";
	    case 0x2124: return (char *)"w34sel";
	    case 0x2125: return (char *)"wobjsel";
	    case 0x2126: return (char *)"wh0";
	    case 0x2127: return (char *)"wh1";
	    case 0x2128: return (char *)"wh2";
	    case 0x2129: return (char *)"wh3";
	    case 0x212A: return (char *)"wbglog";
	    case 0x212B: return (char *)"wobjlog";
	    case 0x212C: return (char *)"tm";
	    case 0x212D: return (char *)"ts";
	    case 0x212E: return (char *)"tmw";
	    case 0x212F: return (char *)"tsw";
	    case 0x2130: return (char *)"cgwsel";
	    case 0x2131: return (char *)"cgadsub";
	    case 0x2132: return (char *)"coldata";
	    case 0x2133: return (char *)"setini";
		default:
			return NULL;
    }
}
#endif
