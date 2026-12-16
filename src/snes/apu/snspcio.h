/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snspcio interface for SNES audio processing.
 */

#ifndef _SNSPCIO_H
#define _SNSPCIO_H

#include "snspctimer.h"
#include "snesreg.h"
#include "snqueue.h"

struct SNSpc_t;
class SNSpcDsp;

#define SNSPCIO_WRITEQUEUE (TRUE)

struct SNSpcIORegsT
{
	SnesReg8T		apu_r[4];		// apu read ports
	SnesReg8T		apu_w[4];		// apu write ports
	SNSpcTimerT		spc_timer[3];	// spc timers
};

/* Appended, versioned state extension. The preceding raw PS2 state
   layout remains readable; pending port writes survive new checkpoints. */
#define SNSPC_PORT_STATE_MAGIC 0x31555041u
struct SNSpcPortStateT
{
    Uint32 magic, count;
    SNQueueElementT entries[SNQUEUE_SIZE];
};

class SNSpcIO
{
	SNSpc_t			*m_pSpc;
	SNSpcDsp		*m_pSpcDsp;


public:
	SNSpcIORegsT	m_Regs;

	#if SNSPCIO_WRITEQUEUE
	SNQueue			m_Queue;
	#endif

public:

	/* DSPADDR.7 selects read-only mirrors: reads alias $00-$7f, writes
	   must not reach the underlying S-DSP registers. */
	static Bool CanWriteDspPort(Uint8 uDspAddress)
	{
		return (uDspAddress & 0x80u) == 0;
	}

	static Uint8 Read8Trap(struct SNSpc_t *pSpc, Uint32 uAddr);
	static void Write8Trap(struct SNSpc_t *pSpc, Uint32 uAddr, Uint8 uData);

	void	Reset();
	void	ResetCpuPortPending();
	void	WriteCpuPort(Uint32 uCpuMasterCycle, Uint32 uSpcMasterCycle,
		Uint32 uPort, Uint8 uData);
	void	SyncCpuPorts(Uint32 uSpcMasterCycle);
	void	ClearCpuPorts(Uint8 uPortMask);
	void	SetSpc(struct SNSpc_t *pSpc) {m_pSpc = pSpc;}
	void	SetSpcDsp(SNSpcDsp *pSpcDsp) {m_pSpcDsp = pSpcDsp;}

	void	SaveState(struct SNStateSPCIOT *pState);
	void	RestoreState(struct SNStateSPCIOT *pState);
    void SavePortState(SNSpcPortStateT *pState) const;
    static Bool ValidatePortState(const SNSpcPortStateT *pState, Uint32 spcTime);
    void RestorePortState(const SNSpcPortStateT *pState);

	#if SNSPCIO_WRITEQUEUE
	Bool	EnqueueWrite(Uint32 uCycle, Uint32 uAddr, Uint8 uData);
	void	SyncQueue(Uint32 uCycle);
	void	SyncQueueAll();
	#endif

};

#endif
