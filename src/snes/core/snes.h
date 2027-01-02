/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snes interface for the SNES emulation core.
 */

#ifndef _SNES_H
#define _SNES_H

#include "emusys.h"

extern "C" {
#include "sndisasm.h"
#include "sncpu.h"
#include "snspcdisasm.h"
#include "snspc.h"
}
#include "snspcio.h"
#include "snspcdsp.h"
#include "snspcmix.h"
#include "snio.h"
#include "snppu.h"
#include "sndma.h"
#include "snrom.h"
#include "snppurender.h"
#include "sndebug.h"

#include "sndsp1.h"
#include "sndsp2.h"
#include "sndsp3.h"
#include "sndsp4.h"
#include "snobc1.h"
#include "sncx4.h"
#include "sngsu.h"
#include "snsa1.h"
#include "snsdd1.h"
#include "snsrtc.h"
#include "snspc7110.h"
#include "snrtc4513.h"
#include "snmsu1.h"
#include "snst011.h"
#include "snst010.h"
#include "snst018.h"

#define SNES_RAMSIZE  0x20000
#define SNES_SRAMSIZE (256 * 1024)

#define SNES_DSP1 1

class SnesSystem : public Emu::System
{
public:
    SnesSystem();
    ~SnesSystem();
    SNCpuT *GetCpu() {return &m_Cpu;}
    SNSpcT *GetSpc() {return &m_Spc;}
    SnesPPU *GetPPU() {return &m_PPU;}
    Bool GetMACSAim(Uint16 *x, Uint16 *y) const
    {
        return m_IO.IsMACSMode() && m_IO.GetLightGunPosition(x, y);
    }

    Uint32	GetFrame() {return m_uFrame;}
    Uint8	*GetSRAM() {return m_SRam;}

    void 	SetRom(class Emu::Rom *pRom);
    void	SetSnesRom(SnesRom *pRom);
    bool LoadST011Firmware(const Uint8 *data, size_t size) {
        return m_pRom && (m_pRom->m_Flags&SNROM_FLAG_ST011) && m_ST011.Load(data,size);
    }
    bool LoadST018Firmware(const Uint8 *data, size_t size) {
        return m_pRom && (m_pRom->m_Flags&SNROM_FLAG_ST018) && m_ST018.Load(data,size);
    }
    bool AttachMSU1(const char *stem){return m_MSU1.Attach(stem);}
    bool HasMSU1() const{return m_MSU1.Enabled();}
    void	Reset();
    void	SoftReset();
	void	ExecuteFrame(Emu::SysInputT *pInput, class CRenderSurface *pTarget, class CMixBuffer *pSound, ModeE eMode);

    void	SaveState(struct SnesStateT *pState);
    Bool	RestoreState(struct SnesStateT *pState);

    void    SaveState(void *pState, Int32 nStateBytes);
    void    RestoreState(void *pState, Int32 nStateBytes);
    Int32   GetStateSize();
    const Char *GetStateUnavailableReason() const;

    Int32   GetSRAMBytes();
    Uint8   *GetSRAMData();
    Uint32  GetCartridgeRAMBytes() const { return m_uSramSize; }
    void    RestoreBatteryClock();

	virtual const char *GetString(StringE eString);
    virtual Uint32 GetSampleRate() {return 32000;}

    static const Char *GetRegName(Uint32 uAddr);

private:
	Uint32      GetCartridgeStateHardware() const;
	SNCpuT		m_Cpu;
	SnesPPU		m_PPU;
	SnesDMAC	m_DMAC;
	SnesIO		m_IO;
	SNSpcIO		m_SpcIO;
	SNSpcT		m_Spc;
	SNSpcDsp	m_SpcDsp;

	// extra hardware
	ISNDSP		*m_pDsp;

#if SNES_DSP1
	SNDSP1		m_DSP1;
	SNDSP2		m_DSP2;
    SNDSP3 m_DSP3;
	// DSP-4 (Top Gear 3000), self-contained HLE.
	SNDSP4		m_DSP4;
#endif

	SNOBC1		m_OBC1;

	SNCX4		m_CX4;

	// SuperFX / GSU (Star Fox, Yoshi's Island, etc.) -- core experimental
	SNGSU		m_GSU;
	Int32 m_nGSULineClock;
	Int32 m_nGSULineLimit;
    // Read-only ROM pages borrowed while GO is clear. Trap callbacks stay
    // installed, so revocation is only a pointer clear per touched page.
    Uint16 m_GSUIdleRomPages[64];
    Uint32 m_nGSUIdleRomPages;
    void RevokeGSUIdleRomPages();
    // RAM pages can be borrowed only after the timed write buffer drains.
    Uint16 m_GSUIdleRamPages[64];
    Uint32 m_nGSUIdleRamPages;
    void AdmitGSUIdleRamPage(Uint32 addr, Uint32 offset);
    void RevokeGSUIdleRamPages();
#if SNDBG_LOG
    Uint32 m_uGSUJobTrace;
    Uint32 m_uGSUBusTrace;
    Uint32 m_uGSUIRQTrace;
    void RestartGSUDiagnosticWindow();
    void TraceGSUJob(const char *event);
    void TraceGSUBus(const char *event, Uint32 addr);
    Uint8 PeekGSUCode(Uint32 addr);
#endif

	// SA-1: independent state/memory/timing; CPU execution lands in phase 2.
	SNSA1		m_SA1;
	Bool		m_bSA1;

	SNSDD1		m_SDD1;
	Bool        m_bSDD1;
    Bool        m_bSPC7110;
    SNSPC7110::Chip m_SPC7110;
    SNSPC7110::RTC4513 m_RTC4513;
    SNMSU1 m_MSU1;
    void RemapSPC7110(unsigned groups=7);
    static Uint8 SNCPU_TRAPFUNC ReadSufamiRAM(SNCpuT *,Uint32);
    static void SNCPU_TRAPFUNC WriteSufamiRAM(SNCpuT *,Uint32,Uint8);
    static Uint8 SNCPU_TRAPFUNC ReadSPC7110Stream(SNCpuT *, Uint32);
    static Uint8 SNCPU_TRAPFUNC ReadSPC7110SRAM(SNCpuT *, Uint32);
    static void SNCPU_TRAPFUNC WriteSPC7110SRAM(SNCpuT *, Uint32, Uint8);

	SNSRTC		m_SRTC;
	Bool		m_bSRTC;
	Bool		m_bSuperFX;   // cartucho usa SuperFX/GSU -> rotear $3000-34FF

	SnesRom		*m_pRom;

	SnesPPURender	m_PPURender;
	SNSpcDspMixFull		m_SpcDspMixer;		    // non-deterministic mixer
	SNSpcDspMixSilent	m_SpcDspSilentMixer;    // deterministic mixer

	Uint32		m_uSramSize;

	/* Preserve the historical extra CPU slice boundary for the older
	   raster-sensitive cartridge profiles. All carts reschedule H/V IRQs.
	   The following scheduler fields are transient, not save-state data. */
	Bool		m_bDynamicHVIRQ;
	Bool		m_bLineIRQActive;
	Bool		m_bLineIRQReschedule;
	Bool		m_bLineIRQFired;
	Bool		m_bLineIRQInstant;
	Int32		m_nLineIRQCycle;
	Int32		m_nLineIRQClock;
	/* Master-clock stamps for the 5A22's four-clock sticky status windows. */
	Uint32		m_uNmiFlagSetClock;
	Uint32		m_uIrqFlagSetClock;
	/* S-CPU master-clock position already delivered to the SA-1 this line. */
	Int32		m_nSA1LineClock;
	/* Transient light-gun optical event for the current frame. Scope and
	   Justifier share the controller-port-2 PPU counter-latch line. */
	Bool		m_bLightGunLatchPending;
	Uint16		m_uLightGunLatchLine;
	Uint16		m_uLightGunLatchX;
	Uint16		m_uLightGunLatchY;
	Int32		m_nLightGunLatchCycle;
	Uint8		m_Ram[SNES_RAMSIZE] _ALIGN(16);
	Uint8		m_SRam[SNES_SRAMSIZE + SNSRTC::BatteryBytes] _ALIGN(16);

private:
	static Uint8 SNCPU_TRAPFUNC ReadMem(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteMem(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC Read2000(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  Write2000(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC Read4000(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  Write4000(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadSRAM(SNCpuT *pCpu, Uint32 uAddr);
    static const Uint8 *BorrowCartVRAMSource(SNCpuT *pCpu, Uint32 addr, Uint32 bytes);
	static void SNCPU_TRAPFUNC  WriteSRAM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadDSP1(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteDSP1(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
    SNST010::RasterCache m_ST010Raster;
    SNST011 m_ST011;
    SNST018 m_ST018;
    static Uint8 SNCPU_TRAPFUNC ReadST010(SNCpuT *pCpu, Uint32 uAddr);
    static void SNCPU_TRAPFUNC WriteST010(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
    static Uint8 SNCPU_TRAPFUNC ReadST010Port(SNCpuT *pCpu, Uint32 uAddr);
    static void SNCPU_TRAPFUNC WriteST010Port(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
#if SNDBG_LOG
    Uint32 m_ST010Unimplemented;
    bool m_SETALoggedFault=false;
#endif
	static Uint8 SNCPU_TRAPFUNC ReadOBC1(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteOBC1(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadCX4(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteCX4(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadSuperFXROM(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC WriteSuperFXROM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadGSU(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteGSU(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 SNCPU_TRAPFUNC ReadSA1BWRAM(SNCpuT *pCpu, Uint32 uAddr);
	static void SNCPU_TRAPFUNC  WriteSA1BWRAM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	static Uint8 CX4ReadMem(void *pCtx, Uint32 uAddr);

    static Uint8 SNCPU_TRAPFUNC Read2000Debug(SNCpuT *pCpu, Uint32 uAddr);
    static Uint8 SNCPU_TRAPFUNC Read4000Debug(SNCpuT *pCpu, Uint32 uAddr);
    static void SNCPU_TRAPFUNC  Write2000Debug(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
    static void SNCPU_TRAPFUNC  Write4000Debug(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);

	void	MapLoRom();
	void	MapHiRom();
	static void _MapSuperFXRom(SNCpuT *pCpu, Uint8 *pRom, Uint32 uRomBytes);
	void	MapMem(struct SnesMemMapT *pMemMap);
	void	MapMem(SNRomMappingE eRomMapping, Uint32 uFlags);
	void	MapMemExLoRom(void);
	void	MapMemLoRom24MBit(void);
	void	MapMemLoRomSRAM128K(void);
	void	RemapSA1ROM(Uint32 uWhich, Uint8 uMap);
	void	RemapSDD1(Uint32 uGroupMask = 0x0F); // $4804-$4807, one MiB per group
	void	DumpMemMap();

	void	SetFastRom();
	void	SetSlowRom();

	void	SyncSPC(Int32 uExtra = 0);
	void	SyncPPU();
	void	SyncSA1();
	void SyncGSUTo(Int32 nClock);
	void SyncGSU();
	void	SyncSA1To(Int32 nClock);
	void	RefreshSCPUIRQ();
	Uint32	GetSCPUMasterClock() const;
	Uint32	GetSCPULineClock() const;
	void	AssertTimerIRQ();
	Int32	CalculateLineIRQCycle();
	void	RescheduleLineIRQ(Bool bAllowImmediate);
	void	ExecuteLine();
	void	ExecuteTimedSlice(Int32 nCycles, Int32 &nIRQCycles, Int32 &nLineClock);
    void    ExecuteWithIRQ(Int32 nCycles, Int32 &nIRQCycles);
    Bool    TryExecuteGSUPoll();
    Bool    TryExecuteGSUBitPoll();
    Bool    TryFastForwardSCPUPoll();
    Bool    TryFastForwardSA1ROMPoll(Uint32 pc, const SNCpuBankT &bank);
    Bool    TryExecuteSCPUROMIRAMPoll(Uint32 pc, const SNCpuBankT &bank);
#if defined(__mips__)
    Bool    TryPairedSA1Poll(const SNCPUSA1HostPollPair *pairs, Uint32 count);
#endif
    Bool    TryFastForwardWRAMPoll();
    Bool    TryExecuteBlockMove(Uint32 pc, const SNCpuBankT &bank);
    Bool    TryExecuteAPUPoll(Uint32 pc, const SNCpuBankT &bank);
    Bool    TryFastForwardLoadPoll(Uint32 pc, const SNCpuBankT &bank);
    Bool    TryExecuteSCPUIRAMPoll(Uint32 pc, const SNCpuBankT &bank);
    Bool    TryExecuteSCPUWordPoll(Uint32 pc, const SNCpuBankT &bank);
    void    ExecuteCPU(Int32 nExecCycles);
};

void SnesDebugBegin(SnesSystem *pSnes, const char *pFileName);
void SnesDebugEnd();

#endif
