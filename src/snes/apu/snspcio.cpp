/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snspcio behavior for SNES audio processing.
 */

#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "console.h"
#include "snspcio.h"
#include "sntiming.h"
extern "C" {
#include "snspc.h"
};
#include "snspcdsp.h"

#define SNES_DEBUGSPCIO (CODE_DEBUG && FALSE)

#if SNES_DEBUGSPCIO
Uint32  _SpcOp;
Uint32 _SpcAddr;
Uint32 _SpcData;

static void _SpcDebugRead(SNSpcT *pSpc, Uint32 uAddr, Uint32 uData)
{
	if (_SpcOp || _SpcAddr!=uAddr || _SpcData!=uData)
	{
		_SpcOp = 0;
		_SpcAddr = uAddr;
		_SpcData = uData;
	}
}

static void _SpcDebugWrite(SNSpcT *pSpc, Uint32 uAddr, Uint32 uData)
{
	if (!_SpcOp || _SpcAddr!=uAddr || _SpcData!=uData)
	{
		ConDebug("%08d: spc write %04X %02X %02X %02X %02X %02X %08X\n",
			SNSPCGetCounter(pSpc, SNSPC_COUNTER_TOTAL, 0),
			uAddr, uData,
			pSpc->Regs.rA,
			pSpc->Regs.rX,
			pSpc->Regs.rY,
			pSpc->Regs.rSP,
			SNSPCMemChecksum(pSpc)
			);
		_SpcOp = 1;
		_SpcAddr = uAddr;
		_SpcData = uData;
	}
}
#endif

Bool SNSpcIO::EnqueueWrite(Uint32 uCycle, Uint32 uAddr, Uint8 uData)
{
	return m_Queue.Enqueue(uCycle, uAddr, uData);
}

void SNSpcIO::ResetCpuPortPending()
{
    m_Queue.Reset();
}

void SNSpcIO::SyncCpuPorts(Uint32 uSpcMasterCycle)
{
    SyncQueue(uSpcMasterCycle);
}

void SNSpcIO::WriteCpuPort(Uint32 uCpuMasterCycle, Uint32 uSpcMasterCycle,
    Uint32 uPort, Uint8 uData)
{
    uPort &= 3u;
    SyncCpuPorts(uSpcMasterCycle);
    if ((Int32)(uCpuMasterCycle - uSpcMasterCycle) <= 0)
    {
        m_Regs.apu_w[uPort] = uData;
        return;
    }

    /* The whole-instruction SPC interpreter may be behind the bus time.
       Publish CPU writes only when it reaches the write timestamp, not
       when the CPU happened to request catch-up. Equal-clock writes to
       the same latch need only retain their final value. */
    if (m_Queue.ReplaceSameCycle(uCpuMasterCycle, uPort, uData))
        return;
    if (!m_Queue.Enqueue(uCpuMasterCycle, uPort, uData))
    {
        /* An ordinary CPU write catches up first, leaving at most one
           SPC instruction's worth of events. This defensive fallback
           preserves bus order for an impossible oversized backlog. */
        SyncQueueAll();
        m_Regs.apu_w[uPort] = uData;
    }
}

void SNSpcIO::ClearCpuPorts(Uint8 uPortMask)
{
    for (Uint32 i = 0; i < 4; ++i)
        if (uPortMask & (1u << i))
            m_Regs.apu_w[i] = 0;
    // Later CPU writes remain queued, even across a CONTROL port clear.
}

void SNSpcIO::SavePortState(SNSpcPortStateT *pState) const
{
    memset(pState, 0, sizeof(*pState));
    pState->magic = SNSPC_PORT_STATE_MAGIC;
    pState->count = m_Queue.CopyPending(pState->entries);
}

Bool SNSpcIO::ValidatePortState(const SNSpcPortStateT *pState, Uint32 spcTime)
{
    if (!pState->magic) return pState->count == 0;
    if (pState->magic != SNSPC_PORT_STATE_MAGIC || pState->count > SNQUEUE_SIZE)
        return FALSE;
    Uint32 prev = spcTime;
    for (Uint32 i = 0; i < pState->count; ++i)
    {
        const SNQueueElementT &e = pState->entries[i];
        // A valid catch-up leaves only a short, monotonic future interval.
        if (e.uAddr >= 4 || (Int32)(e.uCycle - prev) < 0 ||
            (Int32)(e.uCycle - spcTime) <= 0 || e.uCycle - spcTime > 4096u)
            return FALSE;
        prev = e.uCycle;
    }
    return TRUE;
}

void SNSpcIO::RestorePortState(const SNSpcPortStateT *pState)
{
    m_Queue.Reset();
    if (pState->magic != SNSPC_PORT_STATE_MAGIC) return;
    for (Uint32 i = 0; i < pState->count; ++i)
    {
        const SNQueueElementT &e = pState->entries[i];
        m_Queue.Enqueue(e.uCycle, e.uAddr, e.uData);
    }
}

void SNSpcIO::SyncQueueAll()
{
	SNQueueElementT *pElement;

	// dequeue all pending writes
	while ( (pElement=m_Queue.Dequeue()) != NULL)
	{
		// perform write
		m_Regs.apu_w[pElement->uAddr] = pElement->uData;
	}

	// empty queue
	m_Queue.Reset();
}

void SNSpcIO::SyncQueue(Uint32 uCycle)
{
	SNQueueElementT *pElement;

	/* CPU->SPC writes become visible when the SPC reaches the same master
	   timestamp.  The generic PPU queue intentionally uses a strict compare,
	   but APUIO needs the inclusive edge. */
	while ( (pElement=m_Queue.DequeueAtOrBefore(uCycle)) != NULL)
		m_Regs.apu_w[pElement->uAddr] = pElement->uData;
}

void SNSpcIO::Reset()
{
	memset(&m_Regs, 0, sizeof(m_Regs));
	ResetCpuPortPending();

	SNSpcTimerReset(&m_Regs.spc_timer[0], 128 * SNSPC_CYCLE); //SNES_MASTERCLOCKRATE / 8000);
	SNSpcTimerReset(&m_Regs.spc_timer[1], 128 * SNSPC_CYCLE); //SNES_MASTERCLOCKRATE / 8000);
	SNSpcTimerReset(&m_Regs.spc_timer[2], 16  * SNSPC_CYCLE); //SNES_MASTERCLOCKRATE / 64000);
}

#if SNES_STATEDEBUG
extern "C" Bool g_bStateDebug;
#endif

Uint8 SNSpcIO::Read8Trap(SNSpcT *pSpc, Uint32 uAddr)
{
	SNSpcIO *pIO = (SNSpcIO *)pSpc->pUserData;

#if SNES_STATEDEBUG
	if (g_bStateDebug)
		ConDebug("read_spc[%04X] %d %d %04X\n", uAddr, pSpc->Cycles, pIO->m_Regs.spc_timer[0].nElapsedCycles, pSpc->Regs.rPC);
#endif
	switch (uAddr)
	{
	case 0xF0: // TEST is write-only
	case 0xF1: // CONTROL is write-only
	case 0xFA: // timer targets are write-only
	case 0xFB:
	case 0xFC:
		return 0;

	case 0xF2:
		return pSpc->Mem[uAddr];

	case 0xF3:
		return pIO->m_pSpcDsp->ReadQueued8(pSpc->Mem[0xF2]);
	case 0xF4: // port 0-4
	case 0xF5:
	case 0xF6:
	case 0xF7:
		#if SNES_DEBUGSPCIO
		#endif

		pIO->SyncCpuPorts((Uint32)SNSPCGetCounter(
			pSpc, SNSPC_COUNTER_TOTAL));
		return pIO->m_Regs.apu_w[uAddr & 3];

	case 0xFD:	// counter0
		return SNSpcTimerGetCounter(&pIO->m_Regs.spc_timer[0], SNSPCGetCounter(pSpc, SNSPC_COUNTER_TOTAL));
	case 0xFE:	// counter1
		return SNSpcTimerGetCounter(&pIO->m_Regs.spc_timer[1], SNSPCGetCounter(pSpc, SNSPC_COUNTER_TOTAL));
	case 0xFF:	// counter2
		return SNSpcTimerGetCounter(&pIO->m_Regs.spc_timer[2], SNSPCGetCounter(pSpc, SNSPC_COUNTER_TOTAL));
	default:
#if SNES_DEBUGPRINT
		ConDebug("read_spc[%04X]\n", uAddr);
#endif
		return 	pSpc->Mem[uAddr];
	}
}

void SNSpcIO::Write8Trap(SNSpcT *pSpc, Uint32 uAddr, Uint8 uData)
{
	SNSpcIO *pIO = (SNSpcIO *)pSpc->pUserData;
	Int32 iCycle;

	iCycle = SNSPCGetCounter(pSpc, SNSPC_COUNTER_TOTAL);

#if SNES_STATEDEBUG
	if (g_bStateDebug)
		ConDebug("write_spc[%04X]=%02X %d %d %04X\n", uAddr, uData, pSpc->Cycles, pIO->m_Regs.spc_timer[0].nElapsedCycles, pSpc->Regs.rPC);
#endif
	switch (uAddr)
	{
    case 0xF0: // TEST: the timer gate is separate from CONTROL.
        // Hardware ignores TEST register writes while PSW.P is set.
        // RAM controls and access-clock selection remain unimplemented.
        if (!(pSpc->Regs.rPSW & SNSPC_FLAG_P))
            for (Uint32 i = 0; i < 3; ++i)
                SNSpcTimerSetTestGate(&pIO->m_Regs.spc_timer[i], iCycle,
                    (uData & 0x09u) == 0x08u);
        break;

	case 0xF1:	// control
		{
			/* Apply already-visible writes, then clear the selected live latches.
               Writes from future CPU bus ticks must survive this clear. */
			pIO->SyncCpuPorts((Uint32)SNSPCGetCounter(
				pSpc, SNSPC_COUNTER_TOTAL));
			if (uData&0x10)
			{
				pIO->ClearCpuPorts(0x03);
			}
			if (uData&0x20)
			{
				pIO->ClearCpuPorts(0x0C);
			}
			SNSpcTimerSetEnable(&pIO->m_Regs.spc_timer[0], iCycle, (uData & 1));
			SNSpcTimerSetEnable(&pIO->m_Regs.spc_timer[1], iCycle, (uData & 2));
			SNSpcTimerSetEnable(&pIO->m_Regs.spc_timer[2], iCycle, (uData & 4));

			// set rom enable
			SNSPCSetRomEnable(pSpc, uData & 0x80);
		}
		break;
	case 0xF2:	// dsp addr
		break;
	case 0xF3:  // dsp data
		/* DSPADDR.7 is a read-only mirror, not a writable alias. */
		if (!CanWriteDspPort(pSpc->Mem[0xF2]))
			break;
		{
            // The SPC may carry a partial instruction into the new frame.
            // A negative frame-relative stamp belongs at its start, not
            // near UINT32_MAX where it would block the entire write queue.
            const Int32 frameCycle = SNSPCGetCounter(pSpc, SNSPC_COUNTER_FRAME);
            const Uint32 stamp = frameCycle > 0 ? (Uint32)frameCycle : 0;
            while (!pIO->m_pSpcDsp->EnqueueWrite(stamp, pSpc->Mem[0xF2] & 0x7F, uData))
                pIO->m_pSpcDsp->Sync();
        }
		//pIO->m_pSpcDsp->Write8(pSpc->Mem[0xF2] & 0x7F, uData);
		break;

	case 0xF4:
	case 0xF5:
	case 0xF6:
	case 0xF7:
		pIO->m_Regs.apu_r[uAddr & 3] = uData;
		#if SNES_DEBUGSPCIO
		_SpcDebugWrite(pSpc, uAddr, uData);
		#endif
		break;

	case 0xFA:	// timer0
		SNSpcTimerSync(&pIO->m_Regs.spc_timer[0], iCycle);
		SNSpcTimerSetTimer(&pIO->m_Regs.spc_timer[0], uData);
		break;
	case 0xFB:	// timer1
		SNSpcTimerSync(&pIO->m_Regs.spc_timer[1], iCycle);
		SNSpcTimerSetTimer(&pIO->m_Regs.spc_timer[1], uData);
		break;
	case 0xFC:	// timer2
		SNSpcTimerSync(&pIO->m_Regs.spc_timer[2], iCycle);
		SNSpcTimerSetTimer(&pIO->m_Regs.spc_timer[2], uData);
		break;

	default:
#if SNES_DEBUGPRINT
		ConDebug("write_spc[%04X]=%02X\n", uAddr, uData);
#endif
		break;
	}

	// store to memory
	pSpc->Mem[uAddr] = uData;
}
