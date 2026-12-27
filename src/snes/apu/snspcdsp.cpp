/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snspcdsp behavior for SNES audio processing.
 */

#include <string.h>
#include "types.h"
#include "prof.h"
#include "snspcdsp.h"
#include "snspcdefs.h"
#include "console.h"

#define SNSPCDSP_DETERMINISMSAFE (0)
#define SNSPCDSP_DEBUGPRINT (CODE_DEBUG && FALSE)

#if SNESTICLE_ROMLAB
Uint64 g_RomLabDspPendingReads = 0;
#endif


SNSpcDsp::SNSpcDsp() : m_pMem(0), m_pShadow(0), m_pRomEnable(0)
{
	memset(m_pMixer, 0, sizeof(m_pMixer));
}

void SNSpcDsp::Reset()
{
	memset(m_Regs, 0, sizeof(m_Regs));
	/* Model the internal reset flags; actual register readback is undefined. */
	m_Regs[SNSPCDSP_REG_FLG] = 0xE0;
	m_Queue.Reset();
}

// Shared register-only semantics for both the mixer register file
// and the CPU-facing projection. Voice callbacks remain mixer-only.
static void ApplyDspRegisterWrite(Uint8 *regs, Uint32 addr, Uint8 data)
{
    regs[addr] = data;
    if (addr == SNSPCDSP_REG_FLG && (data & 0x80))
    {
        regs[SNSPCDSP_REG_FLG] |= 0x60;
        regs[SNSPCDSP_REG_KOFF] = regs[SNSPCDSP_REG_KON] = regs[SNSPCDSP_REG_ENDX] = 0;
    }
    else if (addr == SNSPCDSP_REG_ENDX)
        regs[SNSPCDSP_REG_ENDX] = 0;
    else if (addr == SNSPCDSP_REG_KON)
        regs[SNSPCDSP_REG_ENDX] &= ~data;
}

void SNSpcDsp::Write8(Uint32 uAddr, Uint8 uData)
{
	Int32 iChannel;

	uAddr &= 0x7F;

#if SNSPCDSP_DEBUGPRINT
	if (m_Regs[uAddr] != uData)
		ConDebug("dsp[%02X] %02X\n", uAddr, uData);
#endif

	ApplyDspRegisterWrite(m_Regs, uAddr, uData);

	switch (uAddr)
	{
    case SNSPCDSP_REG_FLG:
        // Register-only soft reset effects were applied above.
        break;
    case SNSPCDSP_REG_KON:
		// if a channel has keyoff set, it can't be keyed on

		//uData &=  ~m_Regs[SNSPCDSP_REG_KOFF];
		if (uData != 0)
		{
#if SNSPCDSP_DEBUGPRINT
			ConDebug("kon: %02X\n", uData);
#endif

			for (iChannel=0; iChannel < SNSPCDSP_CHANNEL_NUM; iChannel++)
			{
				if ((uData>>iChannel)&1)
					KeyOn(iChannel);
			}
		}
		break;
    case SNSPCDSP_REG_ENDX:
        break;
	case SNSPCDSP_REG_KOFF:
		if (uData != 0)
		{
			for (iChannel=0; iChannel < SNSPCDSP_CHANNEL_NUM; iChannel++)
			{
				if ((uData>>iChannel)&1)
					KeyOff(iChannel);
			}
		}
		break;
	default:
		#if SNSPCDSP_DEBUGPRINT
		ConDebug("dsp[%02X] %02X\n", uAddr, uData);
		#endif
		break;
	}

}

Uint8 SNSpcDsp::Read8(Uint32 uAddr)
{
#if SNSPCDSP_DEBUGPRINT
	ConDebug("read_dsp[%02X]\n", uAddr);
#endif

	uAddr &= 0x7F;

#if SNSPCDSP_DETERMINISMSAFE
	// short-circuit registers that will violate determinism
	switch (uAddr)
	{
	case 0x00 + SNSPCDSP_REG_ENVX:
	case 0x10 + SNSPCDSP_REG_ENVX:
	case 0x20 + SNSPCDSP_REG_ENVX:
	case 0x30 + SNSPCDSP_REG_ENVX:
	case 0x40 + SNSPCDSP_REG_ENVX:
	case 0x50 + SNSPCDSP_REG_ENVX:
	case 0x60 + SNSPCDSP_REG_ENVX:
	case 0x70 + SNSPCDSP_REG_ENVX:
		return 0;

	case 0x00 + SNSPCDSP_REG_OUTX:
	case 0x10 + SNSPCDSP_REG_OUTX:
	case 0x20 + SNSPCDSP_REG_OUTX:
	case 0x30 + SNSPCDSP_REG_OUTX:
	case 0x40 + SNSPCDSP_REG_OUTX:
	case 0x50 + SNSPCDSP_REG_OUTX:
	case 0x60 + SNSPCDSP_REG_OUTX:
	case 0x70 + SNSPCDSP_REG_OUTX:
		return 0;

		// this violates determinism
    case SNSPCDSP_REG_KON:
	case SNSPCDSP_REG_KOFF:
		return 0;

		// this violates determinism
    case SNSPCDSP_REG_ENDX:
		return 0x0;
	}
#endif

	return m_Regs[uAddr];
}

/* The SPC can read its own pending writes without consuming the mixer
   queue. Enqueue maintains the readback projection in O(1), so tight
   sound-driver register polling does not scan the pending writes. ENVX
   and OUTX still reflect the last rendered mixer state. */
Uint8 SNSpcDsp::ReadQueued8(Uint32 uAddr)
{
    if (m_Queue.IsEmpty()) return Read8(uAddr);
#if SNESTICLE_ROMLAB
    ++g_RomLabDspPendingReads;
#endif
    return m_QueuedRegs[uAddr & 0x7f];
}

/* The DSP sees physical ARAM, not the SPC700 IPL read overlay. */
Uint8 SNSpcDsp::ReadSampleByte(Uint16 addr) const
{
    if (addr >= SNSPC_ROM_ADDR && m_pShadow && m_pRomEnable && *m_pRomEnable)
        return m_pShadow[addr - SNSPC_ROM_ADDR];
    return m_pMem[addr];
}

const Uint8 *SNSpcDsp::GetSampleBlock(Uint16 addr, Uint8 (&scratch)[9]) const
{
    /* Common case: the nine bytes are contiguous in real ARAM. */
    if (addr <= 0xFFF7u &&
        (addr <= SNSPC_ROM_ADDR - 9 || !m_pShadow || !m_pRomEnable || !*m_pRomEnable))
        return m_pMem + addr;
    for (unsigned i = 0; i < 9; ++i)
        scratch[i] = ReadSampleByte((Uint16)(addr + i));
    return scratch;
}

Uint16 SNSpcDsp::GetSampleDir(Uint8 uSrcN, Uint32 uOffset)
{
	Uint16 uSampleDir;
	Uint16 uData;

	// get sample dir address
	uSampleDir =  m_Regs[SNSPCDSP_REG_DIR] * 0x100 + uSrcN * 0x04;
	uSampleDir+= uOffset;

	// read word from sample directory
	uData = ReadSampleByte(uSampleDir);
	uData |= ReadSampleByte((Uint16)(uSampleDir + 1)) << 8;
	return uData;
}

void SNSpcDsp::KeyOn(Int32 iChannel)
{
	// clear endx
	m_Regs[SNSPCDSP_REG_ENDX] &=  ~(1 << iChannel);

	// tell mixer(s) to key on
	if (m_pMixer[0])
		m_pMixer[0]->KeyOn(iChannel);
	if (m_pMixer[1])
		m_pMixer[1]->KeyOn(iChannel);
}

void SNSpcDsp::KeyOff(Int32 iChannel)
{
	// tell mixer(s) to key off
	if (m_pMixer[0])
		m_pMixer[0]->KeyOff(iChannel);
	if (m_pMixer[1])
		m_pMixer[1]->KeyOff(iChannel);
}

Bool SNSpcDsp::EnqueueWrite(Uint32 uCycle, Uint32 uAddr, Uint8 uData)
{
    uAddr &= 0x7f;
    const Bool first = m_Queue.IsEmpty();
    if (!m_Queue.Enqueue(uCycle, uAddr, uData)) return FALSE;
    if (first) memcpy(m_QueuedRegs, m_Regs, sizeof(m_QueuedRegs));
    ApplyDspRegisterWrite(m_QueuedRegs, uAddr, uData);
    return TRUE;
}

void SNSpcDsp::Sync(Uint32 uCycle)
{
	SNQueueElementT *pElement;

	// dequeue all pending writes  up to cycle time
	while ( (pElement=m_Queue.Dequeue(uCycle)) != NULL)
	{
		// perform write
		Write8(pElement->uAddr, pElement->uData);
	}
}

void SNSpcDsp::Sync(void)
{
	SNQueueElementT *pElement;

	// dequeue all pending writes
	while ( (pElement=m_Queue.Dequeue()) != NULL)
	{
		// perform write
		Write8(pElement->uAddr, pElement->uData);
	}

	// empty queue
	m_Queue.Reset();
}

void SNSpcDsp::UpdateFlags(ISNSpcDspMix *pMixer)
{
	Int32 iChannel;

	for (iChannel=0; iChannel < SNSPCDSP_CHANNEL_NUM; iChannel++)
	{
		SNSpcVoiceRegsT *pRegs = (SNSpcVoiceRegsT *)GetVoiceRegs(iChannel);

		if (pMixer)
		{
			// query mixer to get state of channel
			// the mixer provides feedback to the DSP so it can be a source of determinism problems
			if (pMixer->GetChannelState(iChannel, &pRegs->envx, &pRegs->outx))
			{
				// channel just turned off
				m_Regs[SNSPCDSP_REG_ENDX] |=   1 << iChannel;
				// clear key on/off for channel
				m_Regs[SNSPCDSP_REG_KON]  &= ~(1 << iChannel);
				m_Regs[SNSPCDSP_REG_KOFF] &= ~(1 << iChannel);
			}

		} else
		{
			pRegs->envx = 0;
			pRegs->outx = 0;
		}
	}
}
