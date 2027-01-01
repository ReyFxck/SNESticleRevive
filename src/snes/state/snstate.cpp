/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snstate behavior for SNES save-state serialization.
 */

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "types.h"
#include "console.h"
#include "snes.h"
#include "snstate.h"
#include "sntiming.h"

void SnesSystem::SaveState(void *pState, Int32 nStateBytes)
{
    if (nStateBytes == sizeof(SnesStateT))
    {
        SaveState((SnesStateT *)pState);
    }
}

void SnesSystem::RestoreState(void *pState, Int32 nStateBytes)
{
    if (nStateBytes == sizeof(SnesStateT))
    {
        RestoreState((SnesStateT *)pState);
    }
}

Int32 SnesSystem::GetStateSize()
{
    return sizeof(SnesStateT);
}

void SnesSystem::SaveState(SnesStateT *pState)
{
	/* The state is persisted as an opaque payload by the PS2 front-end.
	   Clear padding and currently-unused fields first so two equivalent
	   states have deterministic bytes (and therefore a deterministic
	   CRC), instead of leaking whatever happened to be in the buffer. */
	memset(pState, 0, sizeof(*pState));

	// set tag
	pState->Tag[0] = 'S';
	pState->Tag[1] = 'N';
	pState->Tag[2] = 'S';
	pState->Tag[3] = '\0';

	pState->uFrame = m_uFrame;
	pState->uLine  = m_uLine;

	// copy cpu state
	pState->CPU.Regs = m_Cpu.Regs;
	pState->CPU.Cycles = m_Cpu.Cycles;
	pState->CPU.Counter[0] = m_Cpu.Counter[0];
	pState->CPU.Counter[1] = m_Cpu.Counter[1];
	pState->CPU.Counter[2] = m_Cpu.Counter[2];
	pState->CPU.Counter[3] = m_Cpu.Counter[3];
	pState->CPU.uSignal    = m_Cpu.uSignal;

	pState->SPC.Regs = m_Spc.Regs;
	pState->SPC.Cycles = m_Spc.Cycles;
	pState->SPC.Counter[0] = m_Spc.Counter[0];
	pState->SPC.Counter[1] = m_Spc.Counter[1];
	pState->SPC.uCycleShift = 0;

	m_PPU.SaveState(&pState->PPU);
	m_DMAC.SaveState(&pState->DMAC);
	m_IO.SaveState(&pState->IO);
	m_SpcDsp.SaveState(&pState->SPCDSP);
	m_SpcDspMixer.SaveState(&pState->SPCDSP);
	m_SpcIO.SaveState(&pState->SPCIO);
    m_SpcIO.SavePortState(&pState->APUPorts);
	m_SA1.SaveState(&pState->SA1);

	// save memory state
	memcpy(pState->Ram, m_Ram, sizeof(pState->Ram));
	if (m_pDsp == &m_DSP4)
	{
		// Refuse to overwrite any addressable SRAM, even on unusual ROM headers.
		if (m_uSramSize <= SNStateDSP4Offset)
		{
			memcpy(pState->SRam, m_SRam, SNStateDSP4Offset);
			m_DSP4.SaveState(pState->SRam + SNStateDSP4Offset, SNDSP4::StateBytes);
		}
	}
	else if(m_pDsp==&m_DSP3) {
        if(m_uSramSize<=SNStateDSP3Offset) {
            memcpy(pState->SRam,m_SRam,SNStateDSP3Offset);
            m_DSP3.SaveState(pState->SRam+SNStateDSP3Offset,SNDSP3::StateBytes);
        }
    }
    else if(m_bSuperFX) {
        if(m_uSramSize<=SNStateGSUOffset) {
            memcpy(pState->SRam,m_SRam,SNStateGSUOffset);
            m_GSU.SaveState(pState->SRam+SNStateGSUOffset);
        }
    }
    else if(m_pRom && (m_pRom->m_Flags & SNROM_FLAG_CX4)) {
        if(m_uSramSize <= SNStateCX4Offset) {
            memcpy(pState->SRam, m_SRam, SNStateCX4Offset);
            m_CX4.SaveState(pState->SRam + SNStateCX4Offset);
        }
    }
    else if(m_bSPC7110) {
        constexpr size_t offset=SNES_SRAMSIZE-4096;
        static_assert(sizeof(SNSPC7110::Chip::State)+sizeof(SNSPC7110::RTC4513::State)<=4096,"SPC7110 state fits");
        memcpy(pState->SRam,m_SRam,offset);
        const auto chip=m_SPC7110.GetState();
        memcpy(pState->SRam+offset,&chip,sizeof(chip));
        const auto rtc=m_RTC4513.GetState();
        memcpy(pState->SRam+offset+sizeof(chip),&rtc,sizeof(rtc));
    }
    else if(m_ST018.Ready()) {
        constexpr size_t offset=SNES_SRAMSIZE-32768;
        static_assert(sizeof(SNST018::State)<=32768,"ST018 state fits reserved SRAM tail");
        if(m_uSramSize<=offset) {
            memcpy(pState->SRam,m_SRam,offset);
            const auto &chip=m_ST018.GetState();
            memcpy(pState->SRam+offset,&chip,sizeof(chip));
        }
    }
    else if(m_ST011.Ready()) {
        memcpy(pState->SRam,m_SRam,SNST011::RamBytes);
        const auto &chip=m_ST011.GetState();
        memcpy(pState->SRam+SNST011::RamBytes,&chip,sizeof(chip));
    }
    else
        memcpy(pState->SRam, m_SRam, sizeof(pState->SRam));

    if(m_MSU1.Enabled() && m_uSramSize<=SNStateMSU1Offset){
        const auto msu=m_MSU1.GetState();
        memcpy(pState->SRam+SNStateMSU1Offset,&msu,sizeof(msu));
    }

    if (m_IO.HasAccessoryState() && m_uSramSize <= SNStateAccessoryOffset)
        m_IO.SaveAccessoryState(pState->SRam + SNStateAccessoryOffset);

    // copy spc ram
    pState->SPC.bRomEnable = m_Spc.bRomEnable;

    SNSPCSetRomEnable(&m_Spc, FALSE);
	memcpy(pState->SpcRam, m_Spc.Mem, SNSPC_MEM_SIZE);
    SNSPCSetRomEnable(&m_Spc,  pState->SPC.bRomEnable);
}

Bool SnesSystem::RestoreState(SnesStateT *pState)
{
    if (!pState || memcmp(pState->Tag, "SNS", 4))
	{
		return FALSE;
	}

	// Validate all pending port events before modifying the live machine.
    const Uint32 savedSpcTime = (Uint32)pState->SPC.Counter[SNSPC_COUNTER_TOTAL] -
                              (Uint32)pState->SPC.Cycles;
    if (!SNSpcIO::ValidatePortState(&pState->APUPorts, savedSpcTime))
        return FALSE;

    // Validate the chip extension before altering CPU, RAM or PPU. Legacy
	// DSP4 snapshots have no marker and are never silently resumed.
	if (m_pDsp == &m_DSP4 &&
	    (m_uSramSize > SNStateDSP4Offset ||
	     !m_DSP4.RestoreState(pState->SRam + SNStateDSP4Offset, SNDSP4::StateBytes)))
		return FALSE;

    // A legacy SuperFX state lacks the chip pipeline/cache/bus latches.
    // Never silently resume one with a reset GSU.
    if(m_bSuperFX && (m_uSramSize>SNStateGSUOffset ||
        !m_GSU.ValidateState(pState->SRam+SNStateGSUOffset))) return FALSE;

    if(m_pDsp==&m_DSP3 && (m_uSramSize>SNStateDSP3Offset ||
       !m_DSP3.RestoreState(pState->SRam+SNStateDSP3Offset,SNDSP3::StateBytes))) return FALSE;
    const bool cx4 = m_pRom && (m_pRom->m_Flags & SNROM_FLAG_CX4);
    if(cx4 && (m_uSramSize > SNStateCX4Offset ||
               !m_CX4.ValidateState(pState->SRam + SNStateCX4Offset))) return FALSE;
    if(m_MSU1.Enabled()){
        SNMSU1::State msu;
        if(m_uSramSize>SNStateMSU1Offset)return FALSE;
        memcpy(&msu,pState->SRam+SNStateMSU1Offset,sizeof(msu));
        if(!m_MSU1.Restore(msu))return FALSE;
    }
    if(m_bSPC7110) {
        SNSPC7110::Chip::State chip;
        memcpy(&chip,pState->SRam+SNES_SRAMSIZE-4096,sizeof(chip));
        SNSPC7110::RTC4513::State rtc;
        memcpy(&rtc,pState->SRam+SNES_SRAMSIZE-4096+sizeof(chip),sizeof(rtc));
        // Validate temporaries before touching the live chip.
        SNSPC7110::RTC4513 checked;
        if(!checked.Restore(rtc)||!m_SPC7110.Restore(chip)) return FALSE;
        m_RTC4513=checked;
        RemapSPC7110();
    }
    if(m_ST018.Ready()) {
        constexpr size_t offset=SNES_SRAMSIZE-32768;
        if(m_uSramSize>offset) return FALSE;
        // The EE stack is limited; keep the 16 KiB transient chip copy off it.
        SNST018::State *chip=(SNST018::State*)malloc(sizeof(SNST018::State));
        if(!chip) return FALSE;
        memcpy(chip,pState->SRam+offset,sizeof(*chip));
        const bool restored=m_ST018.Restore(*chip);
        free(chip);
        if(!restored) return FALSE;
    }
    if(m_ST011.Ready()) {
        SNST011::State chip;
        memcpy(&chip,pState->SRam+SNST011::RamBytes,sizeof(chip));
        if(!m_ST011.Restore(chip)) return FALSE;
    }

	m_uFrame = pState->uFrame;
	m_uLine  = pState->uLine;

	// restore state
	m_Cpu.Regs = pState->CPU.Regs;
	m_Cpu.Cycles = pState->CPU.Cycles;
	m_Cpu.Counter[0] = pState->CPU.Counter[0];
	m_Cpu.Counter[1] = pState->CPU.Counter[1];
	m_Cpu.Counter[2] = pState->CPU.Counter[2];
	m_Cpu.Counter[3] = pState->CPU.Counter[3];
	m_Cpu.nAbortCycles = 0;
	m_Cpu.uSignal    = pState->CPU.uSignal;
	m_Cpu.uNmiDmaDelay = 0;
	m_Cpu.uIrqPending = 0;
	/* Legacy states have no CPU data-bus or 5A22 machine-cycle timestamp. */
	m_Cpu.uOpenBus = 0;
	m_Cpu.uCpuCycleCount = 0;

	m_Spc.Regs = pState->SPC.Regs;
	m_Spc.Cycles = pState->SPC.Cycles;
	m_Spc.Counter[0] = pState->SPC.Counter[0];
	m_Spc.Counter[1] = pState->SPC.Counter[1];
	m_Spc.uPad = 0;

	m_PPU.RestoreState(&pState->PPU);
	/* Region is hardware identity, not game state. Older PAL save states were
	   written while STAT78 bit 4 was incorrectly clear, so re-derive it from
	   the currently loaded ROM after restoring the serialized PPU registers. */
	m_PPU.SetVideoRegion(
		m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL ? TRUE : FALSE);
	m_DMAC.RestoreState(&pState->DMAC);
	m_IO.RestoreState(&pState->IO);
	if (m_IO.HasAccessoryState() && m_uSramSize <= SNStateAccessoryOffset)
		m_IO.RestoreAccessoryState(pState->SRam + SNStateAccessoryOffset);
	/* The legacy state payload does not contain the DSP write queue,
	   echo history or noise generator.  Reset those transient pieces
	   before applying the serialized registers/channels so a load does
	   not inherit audio work from the future state it is replacing. */
	m_SpcDsp.Reset();
	m_SpcDspMixer.Reset();
	m_SpcDspSilentMixer.Reset();
	m_SpcDsp.RestoreState(&pState->SPCDSP);
	m_SpcDspMixer.RestoreState(&pState->SPCDSP);
	m_SpcIO.RestoreState(&pState->SPCIO);
    if (pState->APUPorts.magic)
        m_SpcIO.RestorePortState(&pState->APUPorts);
    else
    {
        // Historical snapshots synchronized frame-relative counters and
        // could accumulate total-clock drift. Rebase only the SPC clock
        // and its timer epochs, retaining the saved within-frame phase.
        const Uint32 cpuFrame = (Uint32)SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_FRAME);
        const Uint32 spcFrame = (Uint32)SNSPCGetCounter(&m_Spc, SNSPC_COUNTER_FRAME);
        Int32 phase = (Int32)(cpuFrame - spcFrame);
        if (phase < -4096 || phase > 4096) phase = 0;
        const Uint32 target = (Uint32)SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_TOTAL) - (Uint32)phase;
        const Uint32 shift = target - savedSpcTime;
        m_Spc.Counter[SNSPC_COUNTER_TOTAL] = (Int32)((Uint32)m_Spc.Counter[SNSPC_COUNTER_TOTAL] + shift);
        for (Uint32 i = 0; i < 3; ++i)
            m_SpcIO.m_Regs.spc_timer[i].iCycleSync =
                (Int32)((Uint32)m_SpcIO.m_Regs.spc_timer[i].iCycleSync + shift);
    }

	// Restore shared RAM before rebuilding the SA-1 maps, because BW-RAM is
	// backed by m_SRam and the coprocessor keeps only that live pointer.
	memcpy(m_Ram, pState->Ram, sizeof(m_Ram));
	const size_t restoredRamBytes=
	       m_pDsp == &m_DSP4 ? SNStateDSP4Offset :
           m_pDsp == &m_DSP3 ? SNStateDSP3Offset :
           m_bSuperFX ? SNStateGSUOffset :
           cx4 ? SNStateCX4Offset :
           m_bSPC7110 ? SNES_SRAMSIZE-4096 :
           m_ST011.Ready() ? SNST011::RamBytes :
           m_ST018.Ready() ? SNES_SRAMSIZE-32768 : sizeof(m_SRam);
    size_t copyRamBytes = restoredRamBytes;
    if (m_MSU1.Enabled() && copyRamBytes > SNStateMSU1Offset)
        copyRamBytes = SNStateMSU1Offset;
    if (m_IO.HasAccessoryState() && m_uSramSize <= SNStateAccessoryOffset &&
        copyRamBytes > SNStateAccessoryOffset)
        copyRamBytes = SNStateAccessoryOffset;
    memcpy(m_SRam, pState->SRam, copyRamBytes);
	if (m_bSA1)
	{
		m_SA1.SetMemory(m_pRom ? m_pRom->GetData() : NULL,
		                 m_pRom ? m_pRom->GetBytes() : 0,
		                 m_SRam, m_uSramSize);
		m_SA1.RestoreState(&pState->SA1);
		for (Uint32 i = 0; i < 4; i++)
			RemapSA1ROM(i, pState->SA1.State.Registers[0x020 + i]);
		RefreshSCPUIRQ();
	}

    if(m_bSuperFX) {
        RevokeGSUIdleRomPages();
        RevokeGSUIdleRamPages();
        if(!m_GSU.RestoreState(pState->SRam+SNStateGSUOffset)) return FALSE;
        m_nGSULineClock=0;
        m_nGSULineLimit=SNES_CYCLESPERLINE;
        RefreshSCPUIRQ();
#if SNDBG_LOG
        RestartGSUDiagnosticWindow();
#endif
    }

    if(cx4 && !m_CX4.RestoreState(pState->SRam + SNStateCX4Offset)) return FALSE;

	// Base RAM/SRAM were restored above so coprocessor maps already point at
	// the restored backing bytes.

    // copy spc ram
    SNSPCSetRomEnable(&m_Spc, FALSE);
	memcpy(m_Spc.Mem, pState->SpcRam, SNSPC_MEM_SIZE);
    SNSPCSetRomEnable(&m_Spc, pState->SPC.bRomEnable);

	// set fast or slow rom
	if (m_IO.m_Regs.memsel & 1)
	{
		SetFastRom();
	} else
	{
		SetSlowRom();
	}

	/* Per-scanline SA-1 synchronization is transient scheduler state.  A
	   restored frame begins a fresh line slice. */
	m_nSA1LineClock = 0;
	m_uNmiFlagSetClock = GetSCPUMasterClock();
	m_uIrqFlagSetClock = GetSCPUMasterClock();

	return TRUE;
}

void SnesIO::SaveState(struct SNStateIOT *pState)
{
	pState->Input = m_Input;
	pState->Regs = m_Regs;
}
void SnesIO::RestoreState(struct SNStateIOT *pState)
{
	m_Input = pState->Input;
	m_Regs = pState->Regs;
	/* The existing state format predates in-flight ALU timing. Preserve its
	   binary size: restored result/input latches remain, pending work stops. */
	ResetALUTiming(0);
	m_uAutoReadClockStart = 0;
	m_uAutoReadNextClock = 0;
	m_uAutoReadPort1Value = 0;
	m_uAutoReadPort2Value = 0;
	m_bAutoReadActive = FALSE;
	m_bAutoReadDisabled = TRUE;
	/* Keep the historical state-file size unchanged. Peripheral reports are
	   re-latched on the next OUT0 strobe after restore. */
	m_uMouseSerial = 0xFFFFFFFFu;
	m_uScopeSerial = 0xFFFFu;
	m_uJustifierSerial = 0xFFFFFFFFu;
	m_uMouseSensitivity = 0;
	m_uJustifierActive = 0;
	m_uPeripheralPad = 0;
	m_Accessory = {};
}

void SnesIO::SaveAccessoryState(Uint8 *pStorage) const
{
	static_assert(sizeof(AccessoryState) + 4 <= SNStateAccessoryBytes, "accessory state fits");
	memcpy(pStorage, "ACC1", 4);
	memcpy(pStorage + 4, &m_Accessory, sizeof(m_Accessory));
}

void SnesIO::RestoreAccessoryState(const Uint8 *pStorage)
{
	if (memcmp(pStorage, "ACC1", 4))
		return;
	AccessoryState state;
	memcpy(&state, pStorage + 4, sizeof(state));
	if (state.barcodeBit <= 80 && state.piano.Validate())
		m_Accessory = state;
}

void SNSpcIO::SaveState(struct SNStateSPCIOT *pState)
{
	pState->Regs = m_Regs;
}
void SNSpcIO::RestoreState(struct SNStateSPCIOT *pState)
{
	m_Regs = pState->Regs;
	/* The top-level state restores the optional port history separately. */
	ResetCpuPortPending();
}

void SnesDMAC::SaveState(struct SNStateDMACT *pState)
{
	pState->m_HDMAEnable = m_HDMAEnable;
	pState->m_HDMAEnded = m_HDMAEnded;
	pState->m_HDMADoTransfer = m_HDMADoTransfer;
	pState->m_MDMAEnable = m_MDMAEnable;
	memcpy(pState->m_Channels, m_Channels, sizeof(pState->m_Channels));
}

void SnesDMAC::RestoreState(struct SNStateDMACT *pState)
{
	m_HDMAEnable = pState->m_HDMAEnable;
	m_HDMAEnded = pState->m_HDMAEnded;
	m_HDMADoTransfer = pState->m_HDMADoTransfer;
	m_MDMAEnable = pState->m_MDMAEnable;
	memcpy(m_Channels, pState->m_Channels, sizeof(m_Channels));
#if SNESDMAC_HDMA_ACTIVE_LIST
	RebuildHDMAActiveList();
#endif
	/* Legacy states do not serialize sub-cycle DMA ownership. Resume from a
	   clean boundary and let an enabled MDMA command reacquire the bus. */
	m_MDMAStartedMask = 0;
	m_bDMATimingActive = FALSE;
	m_uDMAClockCounter = 0;
}

void SnesPPU::SaveState(struct SNStatePPUT *pState)
{
	pState->Regs  = m_Regs;
	memcpy(pState->m_CGRAM,   m_CGRAM, sizeof(pState->m_CGRAM));
	memcpy(pState->m_VRAM,    m_VRAM, sizeof(pState->m_VRAM));
	pState->m_OAM = m_OAM;
}

void SnesPPU::RestoreState(struct SNStatePPUT *pState)
{
	m_Regs = pState->Regs;
	// Legacy save format has no mosaic phase; normal saves are frame-boundary.
	m_uMosaicCounter = m_uMosaicBlockSize = 0;
	memcpy(m_CGRAM,   pState->m_CGRAM, sizeof(m_CGRAM));
	m_pRender->InvalidateHiresPalette();
	memcpy(m_VRAM,    pState->m_VRAM,  sizeof(m_VRAM));
	m_OAM = pState->m_OAM;
	m_OAMLatch = 0;
	/* The legacy state format has no half-written $2122 latch.  States are
	   normally captured at frame boundaries; use the current entry's low byte
	   as the safest reconstruction without changing the on-disk format. */
	m_CGRAMLatch = (Uint8)(m_CGRAM[(m_Regs.cgadd.w >> 1) &
	                              (SNESPPU_CGRAM_NUM - 1)] & 0xFF);
	m_PPU1OpenBus = 0;
	m_PPU2OpenBus = 0;
	m_bCountersLatched = FALSE;
	m_pRender->UpdateVRAMRange(0, SNESPPU_VRAM_NUMWORDS);
	UpdateOAMPriority();
}

void SNSpcDsp::SaveState(struct SNStateSPCDSPT *pState)
{
	memcpy(pState->m_Regs, m_Regs, sizeof(m_Regs));
}

void SNSpcDsp::RestoreState(struct SNStateSPCDSPT *pState)
{
	memcpy(m_Regs, pState->m_Regs, sizeof(m_Regs));
}

void SNSpcDspMix::SaveState(struct SNStateSPCDSPT *pState)
{
	memcpy(pState->m_Channels, m_Channels, sizeof(m_Channels));
}

void SNSpcDspMix::RestoreState(struct SNStateSPCDSPT *pState)
{
	memcpy(m_Channels, pState->m_Channels, sizeof(m_Channels));
}

void _SNStateMemDiff(const char *pTag, Uint8 *pA, Uint8 *pB, Int32 nBytes)
{
    Int32 iOffset;

    for (iOffset=0; iOffset < nBytes; iOffset++)
    {
        if (pA[iOffset]!=pB[iOffset])
        {
            ConDebug("%s: %04X %02X %02X\n", pTag, iOffset, pA[iOffset], pB[iOffset]);
        }
    }

}

void SNStateCompare(SnesStateT *pStateA, SnesStateT *pStateB)
{
    _SNStateMemDiff("Mem", pStateA->Ram, pStateB->Ram, SNES_RAMSIZE);
    _SNStateMemDiff("SpcMem", pStateA->SpcRam, pStateB->SpcRam, SNSPC_RAM_SIZE);
    _SNStateMemDiff("SRM", pStateA->SRam, pStateB->SRam, SNES_SRAMSIZE);
    _SNStateMemDiff("Cpu", (Uint8 *)&pStateA->CPU, (Uint8 *)&pStateB->CPU, sizeof(pStateA->CPU));
    _SNStateMemDiff("SPC", (Uint8 *)&pStateA->SPC, (Uint8 *)&pStateB->SPC, sizeof(pStateA->SPC));
	_SNStateMemDiff("SPCIO", (Uint8 *)&pStateA->SPCIO, (Uint8 *)&pStateB->SPCIO, sizeof(pStateA->SPCIO));
    _SNStateMemDiff("DSP", (Uint8 *)&pStateA->SPCDSP, (Uint8 *)&pStateB->SPCDSP, sizeof(pStateA->SPCDSP));
    _SNStateMemDiff("IO", (Uint8 *)&pStateA->IO, (Uint8 *)&pStateB->IO, sizeof(pStateA->IO));
    _SNStateMemDiff("PPU", (Uint8 *)&pStateA->PPU, (Uint8 *)&pStateB->PPU, sizeof(pStateA->PPU));
    _SNStateMemDiff("DMAC", (Uint8 *)&pStateA->DMAC, (Uint8 *)&pStateB->DMAC, sizeof(pStateA->DMAC));
    _SNStateMemDiff("SA1", (Uint8 *)&pStateA->SA1, (Uint8 *)&pStateB->SA1, sizeof(pStateA->SA1));

}
