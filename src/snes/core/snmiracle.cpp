/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <math.h>
#include <string.h>
#include "snmiracle.h"

void SNMiracle::Reset()
{
	memset(this, 0, sizeof(*this));
}

void SNMiracle::Queue(const Uint8 *bytes, unsigned length)
{
	if (length > FifoSize - fifoCount)
		return;
	for (unsigned i = 0; i < length; ++i)
	{
		fifo[(fifoHead + fifoCount) % FifoSize] = bytes[i];
		++fifoCount;
	}
}

void SNMiracle::SetKeys(Uint16 keys, Uint8 firstNote, bool sustain)
{
	for (unsigned pass = 0; pass < 2; ++pass)
	{
		const bool pressing = pass == 1;
		const Uint16 changed = pressing ? keys & ~keysDown : keysDown & ~keys;
		const Uint16 affected = firstNote == keyBase ? changed : (pressing ? keys : keysDown);
		const Uint8 base = pressing ? firstNote : keyBase;
		for (unsigned i = 0; i < 12; ++i)
		{
			if (!(affected & (1u << i)) || base + i > 84)
				continue;
			const Uint8 note = (Uint8)(base + i);
			const Uint8 velocity = pressing ? 96 : 0;
			const Uint8 message[] = {0x90, note, velocity};
			Queue(message, sizeof(message));
			if (!localOff)
				Note(0, note, velocity);
		}
	}
	if (inputSustain != sustain)
	{
		const Uint8 message[] = {0xb0, 0x40, (Uint8)(sustain ? 0x7f : 0)};
		Queue(message, sizeof(message));
		if (!localOff)
			Control(0, 0x40, message[2]);
	}
	keysDown = keys;
	keyBase = firstNote;
	inputSustain = sustain;
}

/* Fullsnes measures 102 master clocks for a read and 528 for a write.
   Auto-joypad uses 256. A threshold between 256 and 528 recognizes both
   short transfers without mistaking an auto-joypad poll for MIDI output. */
static constexpr Uint32 MiracleWriteStrobe = 400;

void SNMiracle::WriteStrobe(bool high, bool wasHigh, Uint32 clock)
{
	if (txBits)
		return;
	if (measuringStrobe && clock - strobeClock >= MiracleWriteStrobe)
	{
		measuringStrobe = false;
		txBits = 8;
		txByte = 0;
		return;
	}
	if (high && !wasHigh)
	{
		strobeClock = clock;
		measuringStrobe = true;
		rxBit = 0;
	}
	else if (!high && wasHigh && measuringStrobe)
	{
		measuringStrobe = false;
		rxBit = fifoCount ? 9 : 0;
	}
}

Uint8 SNMiracle::ReadBit(bool high, Uint32 clock)
{
	if (measuringStrobe && clock - strobeClock >= MiracleWriteStrobe)
	{
		measuringStrobe = false;
		txBits = 8;
		txByte = 0;
	}
	if (txBits)
	{
		txByte = (Uint8)((txByte << 1) | high);
		if (!--txBits)
			Receive(txByte);
		return 0;
	}

	if (!rxBit || high)
		return 0;
	const unsigned bit = --rxBit;
	if (bit == 8)
		return 1;

	const Uint8 result = (Uint8)(1 ^ ((fifo[fifoHead] >> bit) & 1));
	if (!bit)
	{
		fifoHead = (fifoHead + 1) % FifoSize;
		--fifoCount;
	}
	return result;
}

void SNMiracle::Receive(Uint8 byte)
{
	if (byte == 0xff)
	{
		Reset();
		return;
	}
	if (byte >= 0xf8)
		return;

	if (byte == 0xf0)
	{
		inSysex = true;
		sysexSize = 0;
		runningStatus = 0;
		return;
	}
	if (inSysex)
	{
		if (byte == 0xf7)
		{
			const Uint8 request[] = {0x00, 0x00, 0x42, 0x01, 0x04};
			if (sysexSize == sizeof(request) && !memcmp(sysex, request, sizeof(request)))
			{
				const Uint8 identity[] = {0xf0, 0x00, 0x00, 0x42, 0x01, 0x05, 1, 0, 0xf7};
				Queue(identity, sizeof(identity));
			}
			inSysex = false;
			return;
		}
		if (byte < 0x80)
		{
			if (sysexSize < sizeof(sysex))
				sysex[sysexSize++] = byte;
			return;
		}
		inSysex = false;
	}

	if (byte & 0x80)
	{
		runningStatus = byte < 0xf0 ? byte : 0;
		secondData = false;
		return;
	}

	const Uint8 channel = runningStatus & 15;
	const Uint8 command = runningStatus & 0xf0;
	if (command == 0xc0)
	{
		patch[channel] = byte;
		return;
	}
	if (command == 0xd0 || !runningStatus)
		return;

	if (!secondData)
		firstData = byte;
	else if (command == 0x80 || command == 0x90)
		Note(channel, firstData, command == 0x90 ? byte : 0);
	else if (command == 0xb0)
		Control(channel, firstData, byte);
	secondData = !secondData;
}

void SNMiracle::Note(Uint8 channel, Uint8 note, Uint8 velocity)
{
	Voice *voice = &voices[0];
	for (Voice &candidate : voices)
	{
		if (candidate.level && candidate.channel == channel && candidate.note == note)
		{
			voice = &candidate;
			break;
		}
		if (candidate.level < voice->level)
			voice = &candidate;
	}
	if (velocity)
		*voice = {0, 4096, note, channel, velocity, true, false};
	else if (voice->channel == channel && voice->note == note)
	{
		voice->held = false;
		voice->released = !pedal[channel];
	}
}

void SNMiracle::Control(Uint8 channel, Uint8 command, Uint8 value)
{
	switch (command)
	{
	case 0x07:
		volume[channel] = value;
		volumeSet[channel] = true;
		break;
	case 0x40:
		pedal[channel] = value >= 64;
		if (!pedal[channel])
		{
			for (Voice &voice : voices)
				if (voice.channel == channel && !voice.held)
					voice.released = true;
		}
		break;
	case 0x78:
	case 0x7b:
		for (Voice &voice : voices)
		{
			if (voice.channel != channel)
				continue;
			voice.held = false;
			voice.released = true;
			if (command == 0x78)
				voice.level = 0;
		}
		break;
	case 0x7a:
		localOff = value < 64;
		break;
	}
}

static Int16 MixSample(Int16 previous, Int32 sample)
{
	const Int32 sum = previous + sample;
	if (sum < -32768) return -32768;
	if (sum > 32767) return 32767;
	return (Int16)sum;
}

void SNMiracle::Mix(Int16 *left, Int16 *right, Int32 samples, Uint32 rate)
{
	if (!rate || samples <= 0)
		return;

	for (Voice &voice : voices)
	{
		if (!voice.level)
			continue;

		const double hz = 440.0 * pow(2.0, (voice.note - 69) / 12.0);
		if (hz * 2 >= rate)
		{
			voice.level = 0;
			continue;
		}
		const Uint32 step = (Uint32)(hz * 4294967296.0 / rate);
		const int gain = voice.velocity * (volumeSet[voice.channel] ? volume[voice.channel] : 100);
		const bool organ = patch[voice.channel] == 6 || patch[voice.channel] == 7;
		if (!left && !right)
		{
			voice.phase += step * (Uint32)samples;
		}
		else
		{
			const int amplitude = gain * voice.level / 65536;
			for (Int32 i = 0; i < samples; ++i)
			{
				const int phase = (int)(voice.phase >> 24);
				const int triangle = (phase < 128 ? phase : 255 - phase) - 64;
				const int sample = triangle * amplitude / 32;
				if (left) left[i] = MixSample(left[i], sample);
				if (right) right[i] = MixSample(right[i], sample);
				voice.phase += step;
			}
		}

		// Apply a gradual decay and a shorter release, using output time so
		// both PAL and NTSC produce the same envelope.
		const Uint32 decay = voice.released ? 28000 : organ ? 0 : 2000;
		const Uint32 drop = decay * (Uint32)samples / rate;
		voice.level = drop >= voice.level ? 0 : (Uint16)(voice.level - drop);
	}
}

bool SNMiracle::Validate() const
{
	if (fifoHead >= FifoSize || fifoCount > FifoSize || rxBit > 9 ||
	    (rxBit && !fifoCount) || txBits > 8 || sysexSize > sizeof(sysex) ||
	    keyBase > 84)
		return false;
	for (const Voice &voice : voices)
		if (voice.channel >= 16 || voice.level > 4096 ||
		    voice.note >= 128 || voice.velocity >= 128)
			return false;
	return true;
}
