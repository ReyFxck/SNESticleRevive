/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SNMIRACLE_H
#define SNMIRACLE_H

#include "types.h"

/* The teaching software talks to the keyboard's MIDI engine over OUT0
   and controller port 1. The piano's own speakers are modeled by a
   simple built-in MIDI synth. */
struct SNMiracle
{
	void Reset();
	void SetKeys(Uint16 keys, Uint8 firstNote, bool sustain);
	void WriteStrobe(bool high, bool wasHigh, Uint32 clock);
	Uint8 ReadBit(bool high, Uint32 clock);
	void Mix(Int16 *left, Int16 *right, Int32 samples, Uint32 rate);
	bool Validate() const;

private:
	static constexpr unsigned FifoSize = 128;
	struct Voice
	{
		Uint32 phase;
		Uint16 level;
		Uint8 note;
		Uint8 channel;
		Uint8 velocity;
		bool held;
		bool released;
	};

	Uint8 fifo[FifoSize];
	Uint8 fifoHead, fifoCount;
	Uint8 rxBit, txBits, txByte;
	bool measuringStrobe;
	Uint32 strobeClock;

	Uint8 sysex[10];
	Uint8 sysexSize;
	Uint8 runningStatus, firstData;
	bool inSysex, secondData;
	Uint16 keysDown;
	Uint8 keyBase;
	bool inputSustain, localOff;
	Voice voices[24];
	Uint8 patch[16], volume[16];
	bool volumeSet[16], pedal[16];

	void Queue(const Uint8 *bytes, unsigned length);
	void Receive(Uint8 byte);
	void Note(Uint8 channel, Uint8 note, Uint8 velocity);
	void Control(Uint8 channel, Uint8 command, Uint8 value);
};

#endif
