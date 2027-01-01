/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snio interface for the SNES emulation core.
 */

#ifndef _SNIO_H
#define _SNIO_H

#include "emuinput.h"
#include "snesreg.h"
#include "snspctimer.h"
#include "sncpu.h"
#include "snmiracle.h"

#define SNESIO_JOY_R		0x0010
#define SNESIO_JOY_L		0x0020
#define SNESIO_JOY_X		0x0040
#define SNESIO_JOY_A		0x0080
#define SNESIO_JOY_RIGHT	0x0100
#define SNESIO_JOY_LEFT		0x0200
#define SNESIO_JOY_DOWN		0x0400
#define SNESIO_JOY_UP		0x0800
#define SNESIO_JOY_START	0x1000
#define SNESIO_JOY_SELECT	0x2000
#define SNESIO_JOY_Y		0x4000
#define SNESIO_JOY_B		0x8000

#define SNESIO_DEVICE_NUM 5

struct SnesIORegsT
{
	SnesReg16T  	wrdiv;
	SnesReg16T  	rdmpy;
	SnesReg16T  	rddiv;
	SnesReg8T  		wrmpya;
	SnesReg8T  		wrmpyb;
	SnesReg8T  		wrdivb;

	SnesReg8T  		nmitimen;
	SnesReg16T		vtime;
	SnesReg16T		htime;
	SnesReg8T		timeup;
	SnesReg8T		rdnmi;
	SnesReg8T		hvbjoy;
	SnesReg8T		memsel;
	SnesReg8T		wrio;
	SnesReg32T		wmadd;

	SnesReg8T		joydata;
	SnesReg16T		joy1;
	SnesReg16T		joy2;
	SnesReg16T		joy3;
	SnesReg16T		joy4;

	Uint16			joyserial[SNESIO_DEVICE_NUM];	// latched joypad data
};

class SnesIO
{
	Emu::SysInputT	m_Input;

	/* 5A22 multiply/divide unit. The result registers live in m_Regs; these
	   fields are the in-flight shift/add state MesenCE models cycle-by-cycle. */
	Uint8			m_uMultCounter;
	Uint8			m_uDivCounter;
	Uint16			m_uAluPad;
	Uint32			m_uAluShift;
	Uint32			m_uAluPrevCpuCycle;

	/* Auto-joypad sequencer. Clocks are absolute S-CPU master clocks; unsigned
	   subtraction keeps comparisons correct across 32-bit wrap. */
	Uint32			m_uAutoReadClockStart;
	Uint32			m_uAutoReadNextClock;
	Uint8			m_uAutoReadPort1Value;
	Uint8			m_uAutoReadPort2Value;
	Bool			m_bAutoReadActive;
	Bool			m_bAutoReadDisabled;

	Uint8			ReadSerialPad(Uint32 uPad);
	void			ShiftSerialPad(Uint32 uPad);
	void			RunALU(SNCpuT *pCpu, Bool bReadPhase);

	Uint32			m_uMouseSerial;
	Uint16			m_uScopeSerial;
	Uint32			m_uJustifierSerial;
	Uint8			m_uMouseSensitivity;
	Uint8			m_uJustifierActive;
	Uint8			m_uPeripheralPad;

	struct AccessoryState
	{
		Uint32 pachinkoSerial;
		Uint8 barcodeDigits[13];
		Uint8 barcodeBit;
		bool barcodePending;
		bool barcodeReading;
		SNMiracle piano;
	};
	AccessoryState m_Accessory;

	Bool IsPachinkoMode() const { return m_Input.uPad[4] == EMUSYS_SNES_SPECIAL_PACHINKO; }
	Bool IsBarcodeMode() const { return m_Input.uPad[4] == EMUSYS_SNES_SPECIAL_BARCODE; }
	Uint8 ReadBarcodeSerial();
	void QueueBarcode();
	Bool IsMouseMode() const;
    Bool IsMouse2Mode() const {return m_Input.uPad[4]==EMUSYS_SNES_SPECIAL_MOUSE2;}
    Bool IsNTTMode() const {return m_Input.uPad[4]==EMUSYS_SNES_SPECIAL_NTT;}
	Bool			IsSuperScopeMode() const;
	Bool			IsJustifierMode() const;
	Bool			IsDualJustifierMode() const;
	void			LatchMouseSerial();
	void			LatchScopeSerial();
	void			LatchJustifierSerial();
	Uint8			ReadMouseSerial();
	Uint8			ReadScopeSerial();
	Uint8			ReadJustifierSerial();

public:
	SnesIORegsT		m_Regs;

public:
	SnesIO();

	void	Reset();
	void	SaveState(struct SNStateIOT *pState);
	void	RestoreState(struct SNStateIOT *pState);

	void	LatchInput(Emu::SysInputT *pInput);
	void	WriteSerial(Uint8 uData, Uint32 uClock = 0);
	Uint8	ReadSerial0(Uint32 uClock = 0);
	Uint8	ReadSerial1();
	void	UpdateJoyPads();

	void	BeginAutoJoypad(Uint32 uMasterClock);
	void	ProcessAutoJoypad(Uint32 uMasterClock);
	void	PrepareAutoJoypadEnableChange(Uint32 uMasterClock, Bool bEnable);
	Bool	IsAutoJoypadActive() const { return m_bAutoReadActive; }
	Bool	IsAutoJoypadSettled() const { return m_bAutoReadDisabled && !m_bAutoReadActive; }
	Bool	GetSuperScopePosition(Uint16 *pX, Uint16 *pY) const;
	Bool	GetJustifierPosition(Uint16 *pX, Uint16 *pY) const;
	Bool IsMiracleMode() const { return m_Input.uPad[4] == EMUSYS_SNES_SPECIAL_MIRACLE; }
	Bool IsMACSMode() const { return m_Input.uPad[4] == EMUSYS_SNES_SPECIAL_MACS; }
	Bool HasAccessoryState() const { return IsPachinkoMode() || IsBarcodeMode() || IsMiracleMode(); }
	void SaveAccessoryState(Uint8 *pStorage) const;
	void RestoreAccessoryState(const Uint8 *pStorage);
	void MixMiracle(Int16 *pLeft, Int16 *pRight, Int32 nSamples, Uint32 uRate)
	{
		m_Accessory.piano.Mix(pLeft, pRight, nSamples, uRate);
	}
	Bool	GetLightGunPosition(Uint16 *pX, Uint16 *pY) const;

	Uint8	ReadALU(SNCpuT *pCpu, Uint32 uAddr);
	void	WriteALU(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData);
	void	ResetALUTiming(Uint32 uCpuCycle = 0);
};

#endif
