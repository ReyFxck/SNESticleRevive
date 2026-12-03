/* Preserve complete mixer PCM and voice feedback across PMON changes.
   Golden hashes come from main 6c6eb4a, using synthetic BRR data only. */
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "types.h"
#include "mixbuffer.h"
#include "snspcdsp.h"
#include "snspcmix.h"
#include "snspcdefs.h"

class Capture : public CMixBuffer
{
public:
	Uint32 rate;
	Int32 samples = 0;
	Uint32 produced = 0;
	uint64_t hash = UINT64_C(1469598103934665603);
	void Add(Uint16 value)
	{
		hash ^= value;
		hash *= UINT64_C(1099511628211);
	}
	void GetFormat(Uint32 *r, Uint32 *b, Uint32 *c) override
	{
		*r = rate; *b = 16; *c = 2;
	}
	Int32 GetOutputSamples() override { return samples; }
	void OutputSamplesStereo(Int16 *left, Int16 *right, Int32 count) override
	{
		produced += count;
		for (Int32 i = 0; i < count; i++)
		{
			Add((Uint16)left[i]);
			Add((Uint16)right[i]);
		}
	}
};

static uint64_t Exercise(Uint32 rate, bool extended = false)
{
	Capture capture;
	capture.rate = rate;
	static const Int32 lengths[] = { 0, 1, 2, 67, 68, 69, 137, 533 };
	for (Uint32 mask = 0; mask < 256; mask++)
	{
		Uint8 ram[65536] = {};
		SNSpcDsp dsp{};
		SNSpcDspMixFull mixer{};
		dsp.SetMem(ram);
		dsp.SetMixer(0, &mixer);
		dsp.SetMixer(1, NULL);
		mixer.SetDsp(&dsp);
		dsp.Reset();
		mixer.Reset();
		dsp.Write8(SNSPCDSP_REG_DIR, 0x10);
		dsp.Write8(SNSPCDSP_REG_MVOLL, 91);
		dsp.Write8(SNSPCDSP_REG_MVOLR, (Uint8)-73);
		dsp.Write8(SNSPCDSP_REG_EVOLL, 47);
		dsp.Write8(SNSPCDSP_REG_EVOLR, (Uint8)-39);
		dsp.Write8(SNSPCDSP_REG_EON, (Uint8)(mask ^ 0xA5));
		dsp.Write8(SNSPCDSP_REG_EFB, 31);
		dsp.Write8(SNSPCDSP_REG_EDL, 1);
		dsp.Write8(SNSPCDSP_REG_ECHOFIR0, 127);
		dsp.Write8(SNSPCDSP_REG_FLG, 7);
		dsp.Write8(SNSPCDSP_REG_PMON, (Uint8)mask);
		dsp.Write8(SNSPCDSP_REG_NOV, (Uint8)(mask & 0x55));
		for (Uint32 voice = 0; voice < 8; voice++)
		{
			Uint32 address = 0x2000 + voice * 18;
			ram[0x1000 + voice * 4 + 0] = (Uint8)address;
			ram[0x1000 + voice * 4 + 1] = (Uint8)(address >> 8);
			ram[0x1000 + voice * 4 + 2] = (Uint8)address;
			ram[0x1000 + voice * 4 + 3] = (Uint8)(address >> 8);
			for (Uint32 block = 0; block < 2; block++)
			{
				ram[address + block * 9] = (Uint8)(0x80 |
					((voice & 3) << 2) | (block ? 3 : 0));
				for (Uint32 byte = 1; byte < 9; byte++)
					ram[address + block * 9 + byte] =
						(Uint8)(mask * 17 + voice * 31 + byte * 43);
			}
			dsp.Write8(voice * 16 + SNSPCDSP_REG_VOLL, (Uint8)(21 + voice * 11));
			dsp.Write8(voice * 16 + SNSPCDSP_REG_VOLR, (Uint8)(-97 + (int)voice * 13));
			dsp.Write8(voice * 16 + SNSPCDSP_REG_PITCHLO, (Uint8)(31 + voice * 17));
			dsp.Write8(voice * 16 + SNSPCDSP_REG_PITCHHI, (Uint8)(8 + voice * 7));
			dsp.Write8(voice * 16 + SNSPCDSP_REG_SRCN, (Uint8)voice);
			dsp.Write8(voice * 16 + SNSPCDSP_REG_GAIN, (Uint8)(64 + voice * 7));
		}
		/* Alternating active/silent predecessors catch stale PMON feedback. */
		dsp.Write8(SNSPCDSP_REG_KON, (Uint8)(mask | 0xAA));
		for (Uint32 step = 0; step < sizeof(lengths) / sizeof(lengths[0]); step++)
		{
			capture.samples = lengths[step];
			capture.produced = 0;
			if (step == 5) dsp.Write8(SNSPCDSP_REG_KOFF, 0x55);
			if (step == 6) dsp.Write8(SNSPCDSP_REG_KON, 0xFF);
			if (extended)
			{
				/* Switch from one tap to all taps, then back. A one-tap fast
				   path must still retain the complete history. */
				for (Uint32 tap = 1; tap < 8; tap++)
					dsp.Write8((SNSpcDspRegE)(SNSPCDSP_REG_ECHOFIR0 + tap * 16),
						(step & 1) ? (Uint8)(mask + 19 * tap) : 0);
				dsp.Write8(SNSPCDSP_REG_ECHOFIR0, (Uint8)(mask + step));
				/* Muted voices still drive pitch modulation and OUTX. */
				dsp.Write8(SNSPCDSP_REG_VOLL, (step & 1) ? 21 : 0);
				dsp.Write8(SNSPCDSP_REG_VOLR, (step & 1) ? (Uint8)-97 : 0);
				dsp.Write8(SNSPCDSP_REG_EDL, (step % 3) ? 1 : 0);
			}
			/* PMON changes inside a multi-block call must remain block-local. */
			dsp.EnqueueWrite(0, SNSPCDSP_REG_PMON, (Uint8)(mask ^ (step * 29)));
			dsp.EnqueueWrite(68 * 32 * SNSPC_CYCLE, SNSPCDSP_REG_PMON,
				(Uint8)(mask ^ 0xFE));
			mixer.Mix(&capture);
			if (capture.produced != (Uint32)capture.samples)
			{
				std::fprintf(stderr, "incorrect mixer sample count\n");
				return 0;
			}
			dsp.Sync();
			dsp.UpdateFlags(&mixer);
			for (Uint32 voice = 0; voice < 8; voice++)
			{
				capture.Add(dsp.Read8(voice * 16 + SNSPCDSP_REG_ENVX));
				capture.Add(dsp.Read8(voice * 16 + SNSPCDSP_REG_OUTX));
			}
			capture.Add(dsp.Read8(SNSPCDSP_REG_ENDX));
		}
	}
	return capture.hash;
}

// EDL=0 repeats one stereo cell. Seed the cell with a constant BRR
// voice, then gate writes and main output: repeated reads must be audible
// and must not overwrite the cell with zero.
static bool CheckEchoWriteDisable()
{
    Uint8 ram[65536] = {};
    SNSpcDsp dsp{}; SNSpcDspMixFull mixer{};
    dsp.SetMem(ram); dsp.SetMixer(0,&mixer); dsp.SetMixer(1,NULL);
    mixer.SetDsp(&dsp); dsp.Reset(); mixer.Reset();
    ram[0x1001]=ram[0x1003]=0x20;
    ram[0x2000]=0x83;
    for(unsigned i=1;i<9;++i) ram[0x2000+i]=0x77;
    dsp.Write8(SNSPCDSP_REG_DIR,0x10);
    dsp.Write8(SNSPCDSP_REG_VOLL,127); dsp.Write8(SNSPCDSP_REG_VOLR,127);
    dsp.Write8(SNSPCDSP_REG_PITCHHI,0x10); dsp.Write8(SNSPCDSP_REG_GAIN,127);
    dsp.Write8(SNSPCDSP_REG_EON,1); dsp.Write8(SNSPCDSP_REG_EDL,0);
    dsp.Write8(SNSPCDSP_REG_EFB,0); dsp.Write8(SNSPCDSP_REG_ECHOFIR0,127);
    dsp.Write8(SNSPCDSP_REG_EVOLL,127); dsp.Write8(SNSPCDSP_REG_EVOLR,127);
    dsp.Write8(SNSPCDSP_REG_MVOLL,0); dsp.Write8(SNSPCDSP_REG_MVOLR,0);
    dsp.Write8(SNSPCDSP_REG_FLG,0); dsp.Write8(SNSPCDSP_REG_KON,1);
    Capture seed; seed.rate=32000; seed.samples=64; mixer.Mix(&seed);
    dsp.Write8(SNSPCDSP_REG_FLG,0x20);
    Capture a,b,zero;
    a.rate=b.rate=zero.rate=32000; a.samples=b.samples=zero.samples=32;
    mixer.Mix(&a); mixer.Mix(&b);
    for(unsigned i=0;i<64;++i) zero.Add(0);
    const bool ok=a.produced==32 && b.produced==32 && a.hash==b.hash && a.hash!=zero.hash;
    std::printf("echo write-disable readback: %s\n",ok?"PASS":"FAIL");
    return ok;
}
// Compare two identical DSP timelines; one is muted for the middle block.
static bool CheckMasterMute()
{
    uint64_t hashes[2][3] = {};
    Uint8 feedback[2][3][3] = {};
    Capture zero; zero.rate=32000; zero.samples=137;
    for(int n=0;n<zero.samples*2;++n) zero.Add(0);
    for(unsigned mode=0;mode<2;++mode)
    {
        Uint8 ram[65536] = {};
        SNSpcDsp dsp{}; SNSpcDspMixFull mixer{};
        dsp.SetMem(ram); dsp.SetMixer(0,&mixer); dsp.SetMixer(1,NULL);
        mixer.SetDsp(&dsp); dsp.Reset(); mixer.Reset();
        ram[0x1001]=ram[0x1003]=0x20;
        ram[0x2000]=0x80; ram[0x2009]=0x83;
        for(unsigned i=1;i<9;++i)
        {
            ram[0x2000+i]=(Uint8)(i*17);
            ram[0x2009+i]=(Uint8)(i*31);
        }
        dsp.Write8(SNSPCDSP_REG_DIR,0x10);
        dsp.Write8(SNSPCDSP_REG_VOLL,127); dsp.Write8(SNSPCDSP_REG_VOLR,99);
        dsp.Write8(SNSPCDSP_REG_PITCHHI,0x0C); dsp.Write8(SNSPCDSP_REG_PITCHLO,0x21);
        dsp.Write8(SNSPCDSP_REG_GAIN,127);
        dsp.Write8(SNSPCDSP_REG_EON,1); dsp.Write8(SNSPCDSP_REG_EDL,0);
        dsp.Write8(SNSPCDSP_REG_EFB,31); dsp.Write8(SNSPCDSP_REG_ECHOFIR0,127);
        dsp.Write8(SNSPCDSP_REG_EVOLL,80); dsp.Write8(SNSPCDSP_REG_EVOLR,80);
        dsp.Write8(SNSPCDSP_REG_MVOLL,127); dsp.Write8(SNSPCDSP_REG_MVOLR,127);
        dsp.Write8(SNSPCDSP_REG_KON,1);
        for(unsigned step=0;step<3;++step)
        {
            dsp.Write8(SNSPCDSP_REG_FLG,mode && step==1 ? 0x40 : 0);
            Capture out; out.rate=32000; out.samples=137;
            mixer.Mix(&out);
            if(out.produced!=137) return false;
            hashes[mode][step]=out.hash;
            dsp.UpdateFlags(&mixer);
            feedback[mode][step][0]=dsp.Read8(SNSPCDSP_REG_ENVX);
            feedback[mode][step][1]=dsp.Read8(SNSPCDSP_REG_OUTX);
            feedback[mode][step][2]=dsp.Read8(SNSPCDSP_REG_ENDX);
        }
    }
    bool ok=hashes[0][0]==hashes[1][0] &&
            hashes[0][1]!=zero.hash && hashes[1][1]==zero.hash &&
            hashes[0][2]!=zero.hash && hashes[0][2]==hashes[1][2] &&
            !memcmp(feedback[0],feedback[1],sizeof(feedback[0]));
    std::printf("DSP master mute / timeline: %s\n",ok?"PASS":"FAIL");
    return ok;
}

int main()
{
	static const Uint32 rates[] = { 32000, 44100, 48000 };
	static const uint64_t expected[] = {
		UINT64_C(0x62FA954A37C83057), UINT64_C(0x0D19ED458CD96149),
		UINT64_C(0xCD9D6A629D9DBC95)
	};
	int failures = CheckEchoWriteDisable() ? 0 : 1;
	if (!CheckMasterMute()) failures++;
	for (Uint32 i = 0; i < 3; i++)
	{
		uint64_t result = Exercise(rates[i]);
		std::printf("mixer_feedback_test: rate=%u hash=%016llX\n",
			(unsigned)rates[i], (unsigned long long)result);
		if (result != expected[i]) failures++;
	}
	static const uint64_t extendedExpected[] = { UINT64_C(0xEF0951F459842211), UINT64_C(0xA1F6512DEEDC7F0A), UINT64_C(0xCEB20D72D82A1D00) };
	for (Uint32 i = 0; i < 3; i++)
	{
		uint64_t result = Exercise(rates[i], true);
		std::printf("mixer_feedback_extended: rate=%u hash=%016llX\n",
			(unsigned)rates[i], (unsigned long long)result);
		if (result != extendedExpected[i]) failures++;
	}
	return failures ? 1 : 0;
}
