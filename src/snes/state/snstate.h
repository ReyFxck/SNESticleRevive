/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snstate interface for SNES save-state serialization.
 */

#ifndef _SNSTATE_H
#define _SNSTATE_H

#include <stddef.h>

struct SNStateCPUT
{
	SNCpuRegsT	Regs;
	Int32		Cycles;							// cycle counter for current execution
	Int32		Counter[SNCPU_COUNTER_NUM];		// counter(s)
	Uint8		uSignal;
};

struct SNStatePPUT
{
	SnesPPURegsT	Regs;
	SnesColor16T	m_CGRAM[SNESPPU_CGRAM_NUM];			// 16-bit palette
	Uint16			m_VRAM[SNESPPU_VRAM_NUMWORDS];
	SnesOAMT		m_OAM;
};

struct SNStateIOT
{
	Emu::SysInputT		Input;
	SnesIORegsT			Regs;
};

struct SNStateDMACT
{
	SnesDMAChT	m_Channels[SNESDMAC_CHANNEL_NUM];
	Uint8		m_MDMAEnable;
	Uint8		m_HDMAEnable;
	Uint8		m_HDMAEnded;
	Uint8		m_HDMADoTransfer;
};

struct SNStateSPCIOT
{
	SNSpcIORegsT		Regs;
};

struct SNStateSPCT
{
	SNSpcRegsT	Regs;
	Int32		Cycles;
	Int32		Counter[SNSPC_COUNTER_NUM];
    Bool        bRomEnable;
	Uint8		uCycleShift;
};

struct SNStateSPCDSPT
{
	Uint8			m_Regs[SNSPCDSP_REG_NUM];
	SNSpcChannelT	m_Channels[SNSPCDSP_CHANNEL_NUM];
};

/* Cartridge devices and optional peripherals have their own payload. Large
   battery-backed memories can use the entire legacy SRAM array. */
struct SNCartridgeStateT
{
    static constexpr Uint32 Magic = 0x31545243; // CRT1
    static constexpr size_t AccessoryBytes = 1024;
    Uint32 magic;
    Uint32 hardware;
    Uint8 chip[SNCX4::StateBytes];
    SNMSU1::State msu1;
    Uint8 accessory[AccessoryBytes];
};

struct SnesStateT
{
	Uint8			Tag[4];
	Uint32			uFrame;
	Uint32			uLine;

	SNStateCPUT		CPU;
	SNStatePPUT		PPU;
	SNStateIOT		IO;
	SNStateDMACT	DMAC;
	SNStateSPCT		SPC;
	SNStateSPCDSPT	SPCDSP;
	SNStateSPCIOT	SPCIO;
	SA1SaveState	SA1;

	Uint8			Ram[SNES_RAMSIZE];
	Uint8			SpcRam[SNSPC_RAM_SIZE];
	Uint8			SRam[SNES_SRAMSIZE];
    SNSpcPortStateT APUPorts;
    alignas(SA1SaveState) SNCartridgeStateT Cartridge;
};

static constexpr size_t SNStateLegacyBytes = offsetof(SnesStateT, APUPorts);
static constexpr size_t SNStatePreviousBytes = offsetof(SnesStateT, Cartridge);
static_assert(SNStatePreviousBytes ==
    ((offsetof(SnesStateT, APUPorts) + sizeof(SNSpcPortStateT) + alignof(SnesStateT) - 1) &
     ~(alignof(SnesStateT) - 1)), "cartridge extension follows the previous payload");
static_assert(sizeof(SNDSP1State) <= sizeof(SNCartridgeStateT::chip), "DSP-1 snapshot fits");
static_assert(sizeof(SNDSP2State) <= sizeof(SNCartridgeStateT::chip), "DSP-2 snapshot fits");
static_assert(SNOBC1::StateBytes <= sizeof(SNCartridgeStateT::chip), "OBC1 snapshot fits");
static_assert(SNSDD1::StateBytes <= sizeof(SNCartridgeStateT::chip), "S-DD1 snapshot fits");
static_assert(sizeof(SNSRTC::State) <= sizeof(SNCartridgeStateT::chip), "S-RTC snapshot fits");
static_assert(SNGSU::StateBytes <= sizeof(SNCartridgeStateT::chip), "GSU snapshot fits");
static_assert(sizeof(SNST018::State) <= sizeof(SNCartridgeStateT::chip), "ST018 snapshot fits");

/* DSP-4 carts have at most a small battery SRAM. Reserve the last 8 KiB
   of the legacy 256 KiB SRAM snapshot for a versioned chip-only blob.
   This is NOT copied into live/battery SRAM. Other cartridges retain
   their entire original payload, layout and bytes. */
static constexpr size_t SNStateDSP4StorageBytes = 8192;
static constexpr size_t SNStateDSP4Offset = SNES_SRAMSIZE - SNStateDSP4StorageBytes;
static_assert(SNDSP4::StateBytes <= SNStateDSP4StorageBytes, "DSP4 state slot too small");

static constexpr size_t SNStateDSP3Offset = SNES_SRAMSIZE - 4096;
static_assert(SNDSP3::StateBytes <= 4096, "DSP3 state slot too small");

// SuperFX uses only spare cartridge-RAM snapshot bytes. The on-disk SNS
// ABI stays unchanged; full-sized RAM carts must not overwrite live SRAM.
static constexpr size_t SNStateGSUOffset = SNES_SRAMSIZE - SNGSU::StateBytes;

// CX4 has no asynchronous CPU state in the HLE, but its RAM survives
// between commands. Use spare snapshot SRAM bytes, not live battery RAM.
static constexpr size_t SNStateCX4Offset = SNES_SRAMSIZE - SNCX4::StateBytes;

static constexpr size_t SNStateMSU1Offset = SNES_SRAMSIZE - 65536;
// Optional controller state in unused snapshot SRAM, below the chip slots.
static constexpr size_t SNStateAccessoryBytes = SNCartridgeStateT::AccessoryBytes;
static constexpr size_t SNStateAccessoryOffset = SNStateMSU1Offset - SNStateAccessoryBytes;

static_assert(sizeof(SNMSU1::State) <= SNStateGSUOffset-SNStateMSU1Offset, "independent MSU1 and GSU state slots");

static_assert(sizeof(SNMSU1::State) <= SNStateCX4Offset-SNStateMSU1Offset, "independent MSU1 and CX4 state slots");

void SNStateCompare(SnesStateT *pStateA, SnesStateT *pStateB);

#endif
