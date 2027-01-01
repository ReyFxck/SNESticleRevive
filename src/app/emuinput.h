/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the emuinput interface for the emulator application layer.
 */

#ifndef _emuinput_h
#define _emuinput_h

#include <stdlib.h>

namespace Emu {

#define EMUSYS_DEVICE_NUM (5)
#define EMUSYS_DEVICE_DISCONNECTED 0xFFFF

/* Keep SysInputT binary-compatible with existing movies/save states.
   Standard SNES pads never use the low four bits, so uPad[4] values 1/2 are
   reserved as a special-peripheral tag. The remaining words carry the device-specific payload. */
#define EMUSYS_SNES_SPECIAL_MOUSE       0x0001
#define EMUSYS_SNES_SPECIAL_SUPERSCOPE  0x0002
#define EMUSYS_SNES_SPECIAL_JUSTIFIER   0x0003
#define EMUSYS_SNES_SPECIAL_JUSTIFIERS  0x0004
#define EMUSYS_SNES_SPECIAL_NTT         0x0005 // uPad[2] carries keypad bits 16-31
#define EMUSYS_SNES_SPECIAL_MOUSE2      0x0006 // mouse on port 2, pad stays on port 1

#define EMUSYS_SNES_SPECIAL_PACHINKO   0x0007 // uPad[2]: dial, then Stop in bit 7
#define EMUSYS_SNES_SPECIAL_MIRACLE    0x0008 // uPad[2]: keys + octave, uPad[3]: sustain
#define EMUSYS_SNES_SPECIAL_MACS       0x0009 // uPad[2]: XY, uPad[3]: trigger/offscreen
#define EMUSYS_SNES_SPECIAL_BARCODE    0x000A // uPad[1..3]: 13-digit value plus scan flag

#define EMUSYS_SNES_MACS_TRIGGER       0x0001
#define EMUSYS_SNES_MACS_OFFSCREEN     0x0002
#define EMUSYS_SNES_BARCODE_SCAN       0x8000 // flag in uPad[3]

#define EMUSYS_SNES_MOUSE_LEFT          0x0001
#define EMUSYS_SNES_MOUSE_RIGHT         0x0002

#define EMUSYS_SNES_SCOPE_FIRE          0x0001
#define EMUSYS_SNES_SCOPE_CURSOR        0x0002
#define EMUSYS_SNES_SCOPE_TURBO         0x0004
#define EMUSYS_SNES_SCOPE_PAUSE         0x0008
#define EMUSYS_SNES_SCOPE_OFFSCREEN     0x0010

/* Justifier(s) use controller port 2. Coordinates live in uPad[2]/uPad[3].
   The four low bits of uPad[1] are free in the SNES pad format and carry
   trigger/start state without changing SysInputT's historical size. */
#define EMUSYS_SNES_JUSTIFIER1_TRIGGER  0x0001
#define EMUSYS_SNES_JUSTIFIER1_START    0x0002
#define EMUSYS_SNES_JUSTIFIER2_TRIGGER  0x0004
#define EMUSYS_SNES_JUSTIFIER2_START    0x0008

struct SysInputT
{
	Uint16	uPad[EMUSYS_DEVICE_NUM];
};

} // namespace
#endif // _emuinput_h
