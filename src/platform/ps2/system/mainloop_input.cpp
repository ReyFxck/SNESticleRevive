/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements mainloop input behavior for the PlayStation 2 application runtime.
 */

#include "types.h"
#include <stdio.h>
#include <string.h>
#include <libpad.h>
#include <kernel.h>
#include "mainloop_input.h"
#include "snperipheral.h"
#include "mainloop_iop.h"
#include "mainloop_menu.h"
#include "mainloop_state.h"
#include "mainloop_ui.h"
#include "mainloop_shared.h"
#include "mainloop.h"
#include "input.h"
#include "memcard.h"
#include "prof.h"
#include "sndbglog.h"

extern "C" {
#include "audio.h"
#include "gskit_backend.h"
}

#define MENU_REPEAT_DELAY (25)
#define MENU_REPEAT_RATE  (2)

//#define MENU_REPEATBUTTONS (PAD_UP|PAD_DOWN|PAD_SQUARE|PAD_CIRCLE)
#define MENU_REPEATBUTTONS (PAD_UP|PAD_DOWN|PAD_SQUARE|PAD_CIRCLE|PAD_CROSS|PAD_TRIANGLE|PAD_LEFT|PAD_RIGHT)

static Bool _MainLoop_bSuppressGameInputUntilRelease = FALSE;

static MainLoopSnesPeripheralModeE _MainLoop_eSnesInputMode =
	MAINLOOP_SNES_INPUT_STANDARD;

static int s_gunX[2]={128,128}, s_gunY[2]={112,112};
static Uint16 s_pachinkoDial = 0;
static Uint8 s_pianoBank = 2;
static Uint32 s_pianoShoulders = 0;
static Uint64 s_barcode = 0;
static bool s_barcodeQueued = false;

static void ResetSpecialInput()
{
    for (int i = 0; i < 2; ++i)
    {
        s_gunX[i] = 128;
        s_gunY[i] = 112;
    }
    s_pachinkoDial = 0;
    s_pianoBank = 2;
    s_pianoShoulders = 0;
    s_barcodeQueued = false;
}

void _MainLoopSnesQueueBarcode(const char *digits)
{
    s_barcode = 0;
    for (; *digits; ++digits)
        s_barcode = s_barcode * 10u + (*digits - '0');
    s_barcodeQueued = true;
}

MainLoopSnesPeripheralModeE _MainLoopSnesInputMode()
{
    return _MainLoop_eSnesInputMode;
}

void _MainLoopSnesInputAutoSelect(const char *title)
{
    ResetSpecialInput();
    switch(SNPeripheral::Detect(title)){
        case SNPeripheral::Mouse:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_MOUSE;break;
        case SNPeripheral::Scope:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_SUPERSCOPE;break;
        case SNPeripheral::Justifier:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_JUSTIFIER;break;
        case SNPeripheral::NTT:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_NTT;break;
        case SNPeripheral::TwinTap:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_TWINTAP;break;
        case SNPeripheral::Pachinko:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_PACHINKO;break;
        case SNPeripheral::Miracle:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_MIRACLE;break;
        case SNPeripheral::MACS:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_MACS;break;
        case SNPeripheral::Barcode:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_BARCODE;break;
        default:_MainLoop_eSnesInputMode=MAINLOOP_SNES_INPUT_STANDARD;break;
    }
    // A held launch button must not become a MIDI note ahead of the
    // teaching software's initial keyboard detection.
    if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MIRACLE)
        _MainLoopInputSuppressUntilRelease();
    _MainLoopSnesInputEntryRefresh();
}
void _MainLoopSnesInputCycleMode()
{
    ResetSpecialInput();
	_MainLoop_eSnesInputMode = (MainLoopSnesPeripheralModeE)
		(((Int32)_MainLoop_eSnesInputMode + 1) % MAINLOOP_SNES_INPUT_NUM);
	if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MIRACLE)
		_MainLoopInputSuppressUntilRelease();
}

const char *_MainLoopSnesInputModeName()
{
	switch (_MainLoop_eSnesInputMode)
	{
	case MAINLOOP_SNES_INPUT_MOUSE: return "SNES Mouse (port 1)";
    case MAINLOOP_SNES_INPUT_MOUSE2: return "SNES Mouse (port 2)";
	case MAINLOOP_SNES_INPUT_SUPERSCOPE: return "Super Scope (port 2)";
	case MAINLOOP_SNES_INPUT_JUSTIFIER: return "Konami Justifier (port 2)";
	case MAINLOOP_SNES_INPUT_NTT: return "NTT Data Keypad (port 1)";
    case MAINLOOP_SNES_INPUT_TWINTAP: return "Twin Tap (experimental)";
    case MAINLOOP_SNES_INPUT_PACHINKO: return "Sunsoft Pachinko (port 2)";
    case MAINLOOP_SNES_INPUT_MIRACLE: return "Miracle Piano (port 1)";
    case MAINLOOP_SNES_INPUT_MACS: return "M.A.C.S. (port 2)";
    case MAINLOOP_SNES_INPUT_BARCODE: return "Barcode Battler II (port 2)";
    default: return "Standard Pad";
	}
}

static Int8 _MainLoopSnesMouseAxis(Uint8 uAxis)
{
	Int32 iDelta = (Int32)uAxis - 128;
	if (iDelta > -18 && iDelta < 18)
		return 0;

	/* A full DualShock deflection becomes roughly eight SNES mouse mickeys
	   per emulated frame: controllable in Mario Paint without making the
	   pointer crawl on a 60 Hz title. */
	iDelta /= 16;
	if (iDelta < -127) iDelta = -127;
	if (iDelta > 127) iDelta = 127;
	return (Int8)iDelta;
}

static void Aim(int port, Uint8 lx, Uint8 ly, Uint32 buttons)
{
    int dx=_MainLoopSnesMouseAxis(lx),dy=_MainLoopSnesMouseAxis(ly);
    if(!dx)dx=((buttons&PAD_RIGHT)?4:0)-((buttons&PAD_LEFT)?4:0);
    if(!dy)dy=((buttons&PAD_DOWN)?4:0)-((buttons&PAD_UP)?4:0);
    s_gunX[port]+=dx;s_gunY[port]+=dy;
    if(s_gunX[port]<0)s_gunX[port]=0;
    if(s_gunX[port]>255)s_gunX[port]=255;
    if(s_gunY[port]<0)s_gunY[port]=0;
    if(s_gunY[port]>223)s_gunY[port]=223;
}

void _MainLoopSnesInputApply(Emu::SysInputT *pInput)
{
	if (!pInput || _MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_STANDARD)
		return;

	Uint32 uAnalog = InputGetPadAnalog(0);
	Uint8 uLX = (Uint8)((uAnalog >> 16) & 0xFF);
	Uint8 uLY = (Uint8)((uAnalog >> 24) & 0xFF);
	Uint32 uButtons = InputGetPadData(0);
    if((uButtons&(PAD_L2|PAD_R2))||_MainLoop_bSuppressGameInputUntilRelease)uButtons=0;

    if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_PACHINKO)
    {
        const bool secondPad = InputIsPadConnected(1);
        const Uint32 buttons = secondPad ? InputGetPadData(1) : uButtons;
        const Uint32 analog = secondPad ? InputGetPadAnalog(1) : uAnalog;
        const bool blocked = _MainLoop_bSuppressGameInputUntilRelease ||
                             (InputGetPadData(secondPad ? 1 : 0) & (PAD_L2 | PAD_R2));
        if (!blocked)
        {
            const int delta = -_MainLoopSnesMouseAxis((Uint8)(analog >> 8)) / 2;
            const int dial = (int)s_pachinkoDial + delta;
            s_pachinkoDial = (Uint16)(dial < 0 ? 0 : dial > 127 ? 127 : dial);
        }
        pInput->uPad[2] = s_pachinkoDial | ((!blocked && (buttons & PAD_R3)) ? 0x80 : 0);
        pInput->uPad[4] = EMUSYS_SNES_SPECIAL_PACHINKO;
    }
    else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MIRACLE)
    {
        const bool secondPad = InputIsPadConnected(1);
        const bool usePad = !secondPad && (uButtons & PAD_R3);
        if (!secondPad)
            pInput->uPad[1] = usePad ? pInput->uPad[0] : 0;

        Uint16 keys = 0;
        if (!usePad)
        {
            const Uint32 shoulders = uButtons & (PAD_L1 | PAD_R1);
            const Uint32 pressed = shoulders & ~s_pianoShoulders;
            const Uint8 previousBank = s_pianoBank;
            if (pressed == PAD_L1 && s_pianoBank > 0) --s_pianoBank;
            if (pressed == PAD_R1 && s_pianoBank < 4) ++s_pianoBank;
            if (s_pianoBank != previousBank)
                MainLoopStatusPrintf(60, "Piano octave: %u", (unsigned)s_pianoBank + 2);
            s_pianoShoulders = shoulders;

            const Uint32 buttons[] = {PAD_LEFT, PAD_UP, PAD_RIGHT, PAD_DOWN,
                                      PAD_SQUARE, PAD_CROSS, PAD_TRIANGLE};
            const Uint8 white[] = {0, 2, 4, 5, 7, 9, 11};
            const Uint8 black[] = {1, 3, 6, 8, 10};
            const bool sharps = (uButtons & PAD_L3) != 0;
            const Uint8 *notes = sharps ? black : white;
            for (unsigned i = 0; i < (sharps ? 5u : 7u); ++i)
                if (uButtons & buttons[i])
                    keys |= (Uint16)(1u << notes[i]);
        }
        pInput->uPad[2] = keys | ((Uint16)s_pianoBank << 12);
        pInput->uPad[3] = !usePad && (uButtons & PAD_CIRCLE) ? 1 : 0;
        pInput->uPad[4] = EMUSYS_SNES_SPECIAL_MIRACLE;
    }
    else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MACS)
    {
        const bool secondPad = InputIsPadConnected(1);
        const unsigned port = secondPad ? 1 : 0;
        if (secondPad)
        {
            uAnalog = InputGetPadAnalog(1);
            uButtons = InputGetPadData(1);
            uLX = (Uint8)(uAnalog >> 16);
            uLY = (Uint8)(uAnalog >> 24);
        }
        if (_MainLoop_bSuppressGameInputUntilRelease ||
            (InputGetPadData(port) & (PAD_L2 | PAD_R2)))
        {
            uButtons = 0;
            uLX = uLY = 128;
        }
        // With one pad, hold R3 to use the port-1 buttons.
        const bool usePad = !secondPad && (uButtons & PAD_R3);
        if (!usePad)
        {
            Aim(0, uLX, uLY, uButtons);
            if (s_gunY[0] > 183) s_gunY[0] = 183;
            if (!secondPad && pInput->uPad[0] != EMUSYS_DEVICE_DISCONNECTED)
                pInput->uPad[0] &= SNESIO_JOY_START | SNESIO_JOY_SELECT;
        }

        pInput->uPad[2] = (Uint16)(s_gunX[0] | (s_gunY[0] << 8));
        pInput->uPad[3] = !usePad && (uButtons & PAD_CROSS) ? EMUSYS_SNES_MACS_TRIGGER : 0;
        if (!usePad && (uButtons & PAD_L1))
            pInput->uPad[3] |= EMUSYS_SNES_MACS_OFFSCREEN;
        pInput->uPad[4] = EMUSYS_SNES_SPECIAL_MACS;
    }
    else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_BARCODE)
    {
        pInput->uPad[1] = (Uint16)s_barcode;
        pInput->uPad[2] = (Uint16)(s_barcode >> 16);
        pInput->uPad[3] = (Uint16)(s_barcode >> 32);
        if (s_barcodeQueued)
            pInput->uPad[3] |= EMUSYS_SNES_BARCODE_SCAN;
        s_barcodeQueued = false;
        pInput->uPad[4] = EMUSYS_SNES_SPECIAL_BARCODE;
    }
    else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_NTT)
    {
        // L3 switches the ordinary pad to the numeric bank; R3 selects end.
        Uint16 keys=0;
        if(uButtons&PAD_L3){
            const Uint32 buttons[]={PAD_UP,PAD_RIGHT,PAD_DOWN,PAD_LEFT,
                PAD_TRIANGLE,PAD_CIRCLE,PAD_CROSS,PAD_SQUARE,PAD_L1,PAD_R1,
                PAD_SELECT,PAD_START};
            for(unsigned k=0;k<12;++k)if(uButtons&buttons[k])keys|=Uint16(0x8000u>>k);
            pInput->uPad[0]=0;
        }else if(uButtons&PAD_R3){
            if(uButtons&PAD_CROSS)keys|=8;
            if(uButtons&PAD_CIRCLE)keys|=4;
            if(uButtons&PAD_START)keys|=1;
            pInput->uPad[0]=0;
        }
        pInput->uPad[4]=EMUSYS_SNES_SPECIAL_NTT;
        pInput->uPad[2]=keys;pInput->uPad[3]=0;
    }
    else if(_MainLoop_eSnesInputMode==MAINLOOP_SNES_INPUT_TWINTAP){
        for(unsigned i=0;i<5;++i)if(pInput->uPad[i]!=EMUSYS_DEVICE_DISCONNECTED){
            const Uint32 b=InputGetPadData(i);
            pInput->uPad[i]=(b&(PAD_L2|PAD_R2))?0:
                ((b&PAD_CROSS?SNESIO_JOY_B:0)|(b&PAD_CIRCLE?SNESIO_JOY_Y:0));
        }
    }
    else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MOUSE ||
             _MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MOUSE2)
    {
        const Bool bPort2 = _MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_MOUSE2;
        if (bPort2)
        {
            const Bool bSecondPad = InputIsPadConnected(1);
            if (bSecondPad)
            {
                uAnalog = InputGetPadAnalog(1);
                uLX = (Uint8)(uAnalog >> 16);
                uLY = (Uint8)(uAnalog >> 24);
                uButtons = InputGetPadData(1);
                if ((uButtons & (PAD_L2|PAD_R2)) || _MainLoop_bSuppressGameInputUntilRelease)
                    uButtons = 0;
            }
            else
            {
                // One physical pad controls the mouse, not both SNES ports.
                if (pInput->uPad[0] != EMUSYS_DEVICE_DISCONNECTED)
                    pInput->uPad[0] = 0;
            }
        }
        if (_MainLoop_bSuppressGameInputUntilRelease ||
            ((bPort2 && InputIsPadConnected(1) ? InputGetPadData(1) : InputGetPadData(0))
             & (PAD_L2|PAD_R2)))
        {
            uLX = uLY = 128;
        }
		Int8 iDX = _MainLoopSnesMouseAxis(uLX);
		Int8 iDY = _MainLoopSnesMouseAxis(uLY);
		Uint16 uMouseButtons = 0;

		if (uButtons & PAD_CROSS)
			uMouseButtons |= EMUSYS_SNES_MOUSE_LEFT;
		if (uButtons & PAD_CIRCLE)
			uMouseButtons |= EMUSYS_SNES_MOUSE_RIGHT;

		/* uPad[4] is a tag; special peripherals and multitap are mutually
		   exclusive on real hardware. Payload remains inside the historical
		   five-word SysInputT so movies/save states keep their binary size. */
		pInput->uPad[4] = bPort2 ? EMUSYS_SNES_SPECIAL_MOUSE2 : EMUSYS_SNES_SPECIAL_MOUSE;
		pInput->uPad[2] =
			(Uint16)(Uint8)iDX | ((Uint16)(Uint8)iDY << 8);
		pInput->uPad[3] = uMouseButtons;
	}
	else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_SUPERSCOPE)
	{
		Uint16 uScopeButtons = 0;
		Aim(0,uLX,uLY,uButtons);
		Uint8 uX=(Uint8)s_gunX[0],uY=(Uint8)s_gunY[0];

		if (uButtons & PAD_CROSS)
			uScopeButtons |= EMUSYS_SNES_SCOPE_FIRE;
		if (uButtons & PAD_SQUARE)
			uScopeButtons |= EMUSYS_SNES_SCOPE_CURSOR;
		if (uButtons & PAD_R1)
			uScopeButtons |= EMUSYS_SNES_SCOPE_TURBO;
		if (uButtons & PAD_TRIANGLE)
			uScopeButtons |= EMUSYS_SNES_SCOPE_PAUSE;
        if(uButtons & PAD_L1)uScopeButtons |= EMUSYS_SNES_SCOPE_OFFSCREEN;

		pInput->uPad[4] = EMUSYS_SNES_SPECIAL_SUPERSCOPE;
		pInput->uPad[2] = (Uint16)uX | ((Uint16)uY << 8);
		pInput->uPad[3] = uScopeButtons;
	}
	else if (_MainLoop_eSnesInputMode == MAINLOOP_SNES_INPUT_JUSTIFIER)
	{
		Uint16 uGunButtons = 0;
		Uint32 uAnalog2 = InputGetPadAnalog(1);
		Uint32 uButtons2 = InputGetPadData(1);
        if(uButtons2&(PAD_L2|PAD_R2))uButtons2=0;
		Aim(0,uLX,uLY,uButtons);
		Aim(1,(Uint8)(uAnalog2>>16),(Uint8)(uAnalog2>>24),uButtons2);
		Uint8 uX1=(Uint8)s_gunX[0],uY1=(Uint8)s_gunY[0];
		Uint8 uX2=(Uint8)s_gunX[1],uY2=(Uint8)s_gunY[1];
		Bool bDual = InputIsPadConnected(1);

		if (uButtons & PAD_CROSS)
			uGunButtons |= EMUSYS_SNES_JUSTIFIER1_TRIGGER;
		if (uButtons & PAD_START)
			uGunButtons |= EMUSYS_SNES_JUSTIFIER1_START;
		if (bDual && (uButtons2 & PAD_CROSS))
			uGunButtons |= EMUSYS_SNES_JUSTIFIER2_TRIGGER;
		if (bDual && (uButtons2 & PAD_START))
			uGunButtons |= EMUSYS_SNES_JUSTIFIER2_START;

		pInput->uPad[4] = bDual
			? EMUSYS_SNES_SPECIAL_JUSTIFIERS
			: EMUSYS_SNES_SPECIAL_JUSTIFIER;
		pInput->uPad[2] = (Uint16)uX1 | ((Uint16)uY1 << 8);
		pInput->uPad[3] = bDual
			? ((Uint16)uX2 | ((Uint16)uY2 << 8))
			: 0xFFFFu;
		pInput->uPad[1] = (Uint16)((pInput->uPad[1] & 0xFFF0u) | uGunButtons);
	}
}

void _MainLoopInputSuppressUntilRelease()
{
	_MainLoop_bSuppressGameInputUntilRelease = TRUE;
}

static Uint16 _MainLoopSnesInput(Uint32 cond)
{
	Uint32 pad = 0;

	if (cond & PAD_LEFT)    pad|= (SNESIO_JOY_LEFT);
	if (cond & PAD_RIGHT)   pad|= (SNESIO_JOY_RIGHT);
	if (cond & PAD_UP)      pad|= (SNESIO_JOY_UP);
	if (cond & PAD_DOWN)    pad|= (SNESIO_JOY_DOWN);

	if (cond & PAD_SQUARE)   pad|= (SNESIO_JOY_Y);
	if (cond & PAD_TRIANGLE) pad|= (SNESIO_JOY_X);
	if (cond & PAD_CROSS)    pad|= (SNESIO_JOY_B);
	if (cond & PAD_CIRCLE)   pad|= (SNESIO_JOY_A);

	if (cond & PAD_L1)   pad|= (SNESIO_JOY_L);
	if (cond & PAD_R1)   pad|= (SNESIO_JOY_R);

	if (cond & PAD_SELECT)  pad|= (SNESIO_JOY_SELECT);
	if (cond & PAD_START)   pad|= (SNESIO_JOY_START);
	return pad;
}

Uint16 _MainLoopInput(Uint32 pad)
{
	if (_MainLoop_bSuppressGameInputUntilRelease)
	{
		return 0;
	}

	if (pad & (PAD_R2|PAD_L2))
    {
        return 0;
    }
	return _MainLoopSnesInput(pad);

}

static void _MainLoopQuickStateAction(Bool bSave)
{
	Bool bOK;

	/* The first quick-save opens the isolated destination chooser. Its
	   selection callback remembers the target, performs this pending save
	   and closes back to the game; later L2+X presses save directly. */
	if (bSave && !MainLoopStateHasDeviceChoice())
	{
		_MainLoopStateDevicePromptOpen();
		return;
	}

	if (_MainLoop_bAudioReady)
	{
		Aud_Setvol(0);
	}

	MainLoopInfoPrintf(
		1,
		bSave ? "Saving state slot %d..." : "Loading state slot %d...",
		(int)MainLoopStateGetSlot() + 1
	);

	bOK = bSave ? _MainLoopSaveState() : _MainLoopLoadState();

	if (bSave && !bOK && MainLoopStateGetUnformattedCard() >= 0)
	{
		Int32 iPort = MainLoopStateGetUnformattedCard();

		if (_MainLoop_bAudioReady)
		{
			Aud_Setvol(0x3FFF);
		}
		_MainLoopMemCardFormatPromptOpen(
			iPort,
			MAINLOOP_MEMCARDFORMAT_STATE_SAVE
		);
		return;
	}

	if (_MainLoop_bAudioReady)
	{
		Aud_Setvol(0x3FFF);
	}

	MainLoopStatusPrintf(
		bOK ? 90 : 180,
		"%s",
		MainLoopStateGetLastMessage()
	);
}

void _MainLoopInputProcess(Uint32 buttons)
{
	static Uint32 lastbuttons= ~0;
	static Uint32 repeat=0;
	static Uint32 repeatRate=0;
	static int _MenuTriggerTimeout[2] = {0,0};
	static Bool bStateHotkeyHeld = FALSE;
	Uint32 trigger;

	if (_MainLoop_bSuppressGameInputUntilRelease &&
	    !(buttons & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT |
	                 PAD_CROSS | PAD_CIRCLE | PAD_START)))
	{
		_MainLoop_bSuppressGameInputUntilRelease = FALSE;
	}

	if (!(buttons & MENU_REPEATBUTTONS))
	{
		repeat = 0;
		repeatRate = 0;
	}
	else
	{
		repeat++;
		if (repeat > MENU_REPEAT_DELAY)
		{
			repeatRate++;
			if (repeatRate >= MENU_REPEAT_RATE)
			{
				repeatRate = 0;
				lastbuttons &= ~MENU_REPEATBUTTONS;
			}
		}
	}

	trigger = ((buttons ^ lastbuttons) & buttons);
	lastbuttons = buttons;

        if ((buttons & (PAD_L1 | PAD_L2 | PAD_R1 | PAD_R2 |
                    PAD_START | PAD_SELECT)) ==
        (PAD_L1 | PAD_L2 | PAD_R1 | PAD_R2 |
         PAD_START | PAD_SELECT))
    {
        MainLoopRequestSystemAction(MAINLOOP_SYSTEM_BROWSER);
        return;
    }
	if (!(buttons & PAD_L2) ||
	    !(buttons & (PAD_CROSS | PAD_CIRCLE)))
	{
		bStateHotkeyHeld = FALSE;
	}

	/* Release-build quick states, matching the recovered iaddis controls:
	     L2 + Cross  = save
	     L2 + Circle = load
	   L2+R2 remains exclusively the menu/SRAM shortcut below.  The latch
	   prevents the menu's key-repeat logic from writing a state repeatedly
	   when the combination is held. */
	if (!_bMenu &&
	    !bStateHotkeyHeld &&
	    (buttons & PAD_L2) &&
	    !(buttons & PAD_R2))
	{
		Bool bSaveTrigger =
			(buttons & PAD_CROSS) &&
			(trigger & (PAD_L2 | PAD_CROSS));
		Bool bLoadTrigger =
			(buttons & PAD_CIRCLE) &&
			(trigger & (PAD_L2 | PAD_CIRCLE));

		if (bSaveTrigger || bLoadTrigger)
		{
			bStateHotkeyHeld = TRUE;
			_MenuTriggerTimeout[0] = 0;
			_MenuTriggerTimeout[1] = 0;
			_MainLoopQuickStateAction(bSaveTrigger);
			return;
		}
	}

	if (_bMenu && _MainLoopBarcodeEditorInput(trigger))
		return;

	/* The one-time destination prompt is intentionally isolated from the
	   regular L1/R1 menu ring and from the L2+R2 SRAM shortcut. */
	if (_bMenu &&
	    _MainLoop_pScreen == (CScreen *)_MainLoop_pStateDeviceScreen)
	{
		if (trigger & (PAD_CIRCLE | PAD_TRIANGLE))
		{
			_MainLoopStateDevicePromptCancel();
		}
		else
		{
			_MainLoop_pStateDeviceScreen->Input(buttons, trigger);
		}
		return;
	}

	if (_bMenu &&
	    _MainLoop_pScreen ==
	            (CScreen *)_MainLoop_pMemCardFormatScreen)
	{
		if (trigger & (PAD_CIRCLE | PAD_TRIANGLE))
		{
			_MainLoopMemCardFormatPromptCancel();
		}
		else
		{
			_MainLoop_pMemCardFormatScreen->Input(buttons, trigger);
		}
		return;
	}

	/* Diagnóstico contínuo/ao vivo: captura automática periódica enquanto joga.
	   Não requer input do usuário - o sistema monitora gargalos em tempo real. */

    #ifdef DEBUG // CODE_DEBUG
	if (trigger & PAD_L2)
	{
        if (_WavFile.IsOpen())
        {
            _WavFile.Close();
            printf("WavOut Closed\n");
        } else
        {
        /*
            if (!_WavFile.Open(_pSnesWavFileName, 32000, 16, 2))
            {
                 printf("WavOut Open\n");
            }
            */
            if (!_WavFile.Open(_pSnesWavFileName, 48000, 16, 2))
            {
                 printf("WavOut Open\n");
            }

        }
	}
    #endif

    #ifdef DEBUG // CODE_DEBUG
	if (buttons & PAD_L2)
	{
        if (trigger&PAD_TRIANGLE)
		{
            _MainLoop_uDebugDisplay++;
            _MainLoop_uDebugDisplay&=3;
		}

        if (trigger&PAD_L3)
		{

	        // stop recording if we are recording
	        if (s_pMovieClip->IsRecording())
	        {
	            printf("Movie: Record End\n");
	            s_pMovieClip->RecordEnd();
	        } else
	        // stop playing if we are playing
	        if (s_pMovieClip->IsPlaying())
	        {
	            printf("Movie: Play End\n");
	            s_pMovieClip->PlayEnd();
	        } else

	        if (_pSystem)
	        {
	            s_pMovieClip->RecordBegin(_pSystem);
	            printf("Movie: Record Begin\n");
	        }
		}

        if (trigger&PAD_R3)
		{
	        // stop recording if we are recording
	        if (s_pMovieClip->IsRecording())
	        {
	            printf("Movie: Record End\n");
	            s_pMovieClip->RecordEnd();
	        }

	        // stop playing if we are playing
	        if (s_pMovieClip->IsPlaying())
	        {
	            printf("Movie: Play End\n");
	            s_pMovieClip->PlayEnd();
	        }
	        if (_pSystem)
	        {
	            s_pMovieClip->PlayBegin(_pSystem);
	            printf("Movie: Play Begin\n");
	        }
		}

    }

			/*
	if (buttons & PAD_R2)
	{
		if (buttons & PAD_SQUARE)
		{
        if (trigger&PAD_LEFT)
			_ColorCalib.i_mul-=0.1f;
        if (trigger&PAD_RIGHT)
			_ColorCalib.i_mul+=0.1f;
        if (trigger&PAD_UP)
			_ColorCalib.i_add+=0.005f;
        if (trigger&PAD_DOWN)
			_ColorCalib.i_add-=0.005f;
		}

		if (buttons & PAD_CROSS)
		{
        if (trigger&PAD_LEFT)
			_ColorCalib.q_mul-=0.01f;
        if (trigger&PAD_RIGHT)
			_ColorCalib.q_mul+=0.01f;
        if (trigger&PAD_UP)
			_ColorCalib.q_add+=0.005f;
        if (trigger&PAD_DOWN)
			_ColorCalib.q_add-=0.005f;
		}

		if (buttons & PAD_CIRCLE)
		{
        if (trigger&PAD_LEFT)
			_ColorCalib.y_mul-=0.01f;
        if (trigger&PAD_RIGHT)
			_ColorCalib.y_mul+=0.01f;
        if (trigger&PAD_UP)
			_ColorCalib.y_add+=0.005f;
        if (trigger&PAD_DOWN)
			_ColorCalib.y_add-=0.005f;
		}

		SNPPUBlendGS::ColorCalibrate(&_ColorCalib);
    }

			  */

    #endif

	if (trigger & PAD_L2)
	{
		_MenuTriggerTimeout[0]=5;
	}

	if (trigger & PAD_R2)
	{
		_MenuTriggerTimeout[1]=5;
	}

	if (_MenuTriggerTimeout[0] > 0)
	{
		if (trigger & PAD_R2)
		{
			_MenuTriggerTimeout[0] = 0;
			 // toggle menu
			 _MenuEnable(!_bMenu);
			 return;
		}
		_MenuTriggerTimeout[0]--;
	}

	if (_MenuTriggerTimeout[1] > 0)
	{
		if (trigger & PAD_L2)
		{
			_MenuTriggerTimeout[1] = 0;
			 // toggle menu
			 _MenuEnable(!_bMenu);
			 return;
		}
		_MenuTriggerTimeout[1]--;
	}

	if (_bMenu)
	{
		if (_MainLoop_pScreen)
		{
		    /* Keep the old tools screen out of the normal L1/R1 screen ring.
		       At the browser root, Select toggles System / Tools.  Inside an
		       actual directory, Select is still owned by CBrowserScreen and
		       opens the existing copy/paste/delete file submenu. */
		    if (_MainLoop_pScreen == (CScreen *)_MainLoop_pMenuScreen)
		    {
		        if (trigger & PAD_SELECT)
		        {
		            _MainLoop_pBrowserScreen->RefreshRootDevices();
		            _MainLoopSetScreen((CScreen *)_MainLoop_pBrowserScreen);
		        }
		        else
		        {
		            _MainLoop_pMenuScreen->Input(buttons, trigger);
		        }
		        return;
		    }

		    if (_MainLoop_pScreen == (CScreen *)_MainLoop_pBrowserScreen &&
		        _MainLoop_pBrowserScreen->IsRoot() &&
		        (trigger & PAD_SELECT))
		    {
		        _MainLoopSetScreen((CScreen *)_MainLoop_pMenuScreen);
		        return;
		    }

		    if (_MainLoop_pScreen ==
		            (CScreen *)_MainLoop_pStateBrowserScreen &&
		        ((trigger & PAD_L1) ||
		         ((trigger & PAD_TRIANGLE) &&
		          _MainLoop_pStateBrowserScreen->IsStateManagerTop())))
		    {
		        _MainLoopStateMenuRefresh();
		        _MainLoopSetScreen((CScreen *)_MainLoop_pStateScreen);
		        return;
		    }

		    /* L1 / R1 cycle through the normal runtime screens only:
		       Browser -> State Manager -> Network -> Log -> Video Config.
		       System / Tools is intentionally Select-only at browser root. */
		    if (trigger & PAD_R1)
		    {
		        _MainLoopCycleScreen(+1);
		    } else
		    if (trigger & PAD_L1)
		    {
		        _MainLoopCycleScreen(-1);
		    } else
		    {
		        _MainLoop_pScreen->Input(buttons, trigger);
		    }
		}

	}
	else
	{

		if (buttons & PAD_L2)
		{
			if (trigger & PAD_SELECT)
			{
				_MainLoop_BlackScreen^=1;
			}
		}

	}
}
