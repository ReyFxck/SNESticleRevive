/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the sndma interface for the SNES emulation core.
 */

#ifndef _SNDMA_H
#define _SNDMA_H

struct SNCpu_t;
class SnesPPU;
class SNSDD1;
class SNSA1;

#define SNESDMAC_CHANNEL_NUM 8

#ifndef SNESDMAC_HDMA_ACTIVE_LIST
#define SNESDMAC_HDMA_ACTIVE_LIST 1
#endif

/* MDMA starts only after SnesSystem has synchronized the queued PPU writes.
   Bytes sent to B-bus PPU ports must then be committed immediately and in
   transfer order; routing some ports back through the scanline queue can make
   $2118/$2119 data overtake $2116/$2117 address writes.  This small entry
   point is also exercised by the host-side mode-4 regression test. */
void SnesDMAWritePPUPort(SnesPPU *pPPU, Uint32 uPort, Uint8 uData);

struct SnesDMAChT
{
	Uint8	dmapx;
	Uint8	bbadx;
	Uint16	a1tx;
	Uint16	dasx;
	Uint8	a1bx;
	Uint8	dasbx;
	Uint16	a2ax;
	Uint8	ntlrx;
	Uint8	unknown;
};

class SnesDMAC
{
public:
	SnesDMAC();
	void                        SetCPU(SNCpu_t *pCPU) {m_pCPU = pCPU;}
	void                        SetPPU(SnesPPU *pPPU) {m_pPPU = pPPU;}
    /* Only the canonical, non-debug system trap may be bypassed. All other
       write mappings and instrumentation keep their original behavior. */
    void                        SetCanonicalPPUWrite(void (*trap)(struct SNCpu_t *, Uint32, Uint8))
    { m_pCanonicalPPUWrite = trap; }
    void SetWorkRAMPort(Uint8 *ram, Uint32 *address)
    { m_pWorkRAM = ram; m_pWorkRAMAddress = address; }
    // A cartridge owner may expose a synchronized, contiguous read-only
    // span for a VRAM upload. NULL retains the ordinary trapped bus path.
    void SetCartVRAMSource(const Uint8 *(*source)(struct SNCpu_t *, Uint32, Uint32))
    { m_pCartVRAMSource = source; }
	void                        SetSDD1(SNSDD1 *pSDD1) {m_pSDD1 = pSDD1;}
	void                        SetSA1(SNSA1 *pSA1) {m_pSA1 = pSA1;}
	void                        SetVideoLine(Uint32 uLine) {m_uVideoLine = uLine;}

	void                        Reset();
	void                        SaveState(struct SNStateDMACT *pState);
	void                        RestoreState(struct SNStateDMACT *pState);

	void                        ProcessMDMA();
	void                        BeginHDMA();
	void                        ProcessHDMA(Uint32 uLine);

	Uint8                       Read8(Uint32 uChan, Uint32 uAddr,
	                                 Uint8 uOpenBus = 0);
	void                        Write8(Uint32 uChan, Uint32 uAddr, Uint8 uData);
	void                        SetMDMAEnable(Uint8 uData);
	void                        SetHDMAEnable(Uint8 uData);
	Uint8                       GetMDMAEnable() {return m_MDMAEnable;}
	Uint8                       GetHDMAEnable() {return m_HDMAEnable;}
	static Bool                 IsABusForbidden(Uint32 uAddr);
	static Uint32               CalcStartSync(Uint32 uMasterClock)
	{
		return 8u - (uMasterClock & 7u);
	}
	static Uint32               CalcEndSync(Uint32 uDmaClocks, Uint32 uCpuSpeed)
	{
        // Avoid variable division in the EE's per-scanline DMA hot path.
        if (uCpuSpeed == 6u) return 6u - (uDmaClocks % 6u);
        if (uCpuSpeed == 12u) return 12u - (uDmaClocks % 12u);
        return 8u - (uDmaClocks & 7u);
	}

private:
	SnesDMAChT	                m_Channels[SNESDMAC_CHANNEL_NUM];
	Uint8		                m_MDMAEnable;
	Uint8		                m_HDMAEnable;		// hdma channel enable
	Uint8		                m_HDMAEnded;		// channels stopped for this frame
	Uint8		                m_HDMADoTransfer;	// repeat/first-line transfer latch
#if SNESDMAC_HDMA_ACTIVE_LIST
	Uint8                        m_HDMAActiveCount;
	Uint8                        m_HDMAActiveList[SNESDMAC_CHANNEL_NUM];
#endif
	Uint8                        m_MDMAStartedMask;
	Bool                         m_bDMATimingActive;
	Uint32                       m_uDMAClockCounter;
	Uint32                       m_uVideoLine;

	SNCpu_t	*                   m_pCPU;
	SnesPPU	*                   m_pPPU;
    void (*m_pCanonicalPPUWrite)(struct SNCpu_t *, Uint32, Uint8);
    Uint8 *m_pWorkRAM;
    Uint32 *m_pWorkRAMAddress;
    const Uint8 *(*m_pCartVRAMSource)(struct SNCpu_t *, Uint32, Uint32);
	SNSDD1  *                   m_pSDD1;
	SNSA1   *                   m_pSA1;

	void                        TransferData(SnesDMAChT *pChan, const Uint8 *pData, Int32 nBytes);
	void                        ProcessMDMAChRead(Uint32 uChan);
	void                        ProcessMDMAChFast(Uint32 uChan);
	void                        ProcessHDMACh(Uint32 uChan, Uint32 uLine);
    Bool                        TryHDMARegisterGroup(Uint32 line, Uint8 port,
        const Uint8 *offsets, const Uint8 *data, Uint32 count);
    Bool                        TryHDMACGADD(Uint32 uLine, Uint8 data);
    void                        WriteHDMACGRAMByte(Uint32 uLine, Uint8 data);
	void                        ConsumeMasterClocks(Int32 nClocks);
	void                        CancelMDMAForHDMA(Uint8 uHDMAChannels);
	void                        BeginDMATiming();
	void                        EndDMATiming();
#if SNESDMAC_HDMA_ACTIVE_LIST
	void                        RebuildHDMAActiveList();
#endif
	Uint32                      GetPausedCpuSpeed() const;
	Bool                        IsWorkRAMAddress(Uint32 uAddr) const;
	Uint8                       ReadABus(Uint32 uAddr);
	Uint16                      ReadHDMAIndirect(SnesDMAChT *pChan, Bool bHighOnly);
	void                        WriteABus(Uint32 uAddr, Uint8 uData);
	void                        CopyDMABusByte(Uint32 uAddrA, Uint32 uAddrB,
	                                           Bool bBToA, Uint32 uHClock);

    //Uint32 ProcessMDMACh(Uint32 uChan);
};

#endif
