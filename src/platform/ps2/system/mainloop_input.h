/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the mainloop input interface for the PlayStation 2 application runtime.
 */

#pragma once

#include "types.h"
#include "emuinput.h"

Uint16 _MainLoopInput(Uint32 pad);
void _MainLoopInputProcess(Uint32 buttons);
void _MainLoopInputSuppressUntilRelease();

enum MainLoopSnesPeripheralModeE
{
	MAINLOOP_SNES_INPUT_STANDARD = 0,
	MAINLOOP_SNES_INPUT_MOUSE,
	MAINLOOP_SNES_INPUT_SUPERSCOPE,
	MAINLOOP_SNES_INPUT_JUSTIFIER,
	MAINLOOP_SNES_INPUT_NTT,
    MAINLOOP_SNES_INPUT_TWINTAP,
    MAINLOOP_SNES_INPUT_MOUSE2,
    MAINLOOP_SNES_INPUT_PACHINKO,
    MAINLOOP_SNES_INPUT_MIRACLE,
    MAINLOOP_SNES_INPUT_MACS,
    MAINLOOP_SNES_INPUT_BARCODE,
    MAINLOOP_SNES_INPUT_NUM
};

void _MainLoopSnesInputCycleMode();
MainLoopSnesPeripheralModeE _MainLoopSnesInputMode();
void _MainLoopSnesQueueBarcode(const char *digits);
void _MainLoopSnesInputAutoSelect(const char *title);
const char *_MainLoopSnesInputModeName();
void _MainLoopSnesInputApply(Emu::SysInputT *pInput);
