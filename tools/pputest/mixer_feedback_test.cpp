/* Preserve complete mixer PCM and voice feedback across PMON changes.
   Reference hashes updated after independently tested GAIN/KON/ENDX,
   timestamped writes, echo-feedback saturation and DAC gain fixes;
   see docs/DSP_VOICE_LIFECYCLE.md. Synthetic BRR data only. */
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "types.h"
#include "mixbuffer.h"
#include "snspcdsp.h"
#include "snspcmix.h"
#include "snspcdefs.h"

#ifdef SNSPCDSP_MMI_HOST_TEST
// Host-only leaf model: verify integration, alignment dispatch and tails.
// The linked R5900 instructions are checked separately by check_ps2_voice.py.
#include <cstdlib>
static unsigned mmiMainCalls, mmiEchoCalls, mmiFirCalls;
extern "C" void SNSpcMixVoiceMMIPS2(Int32 *left, Int32 *right,
	const Int16 *pcm, const Uint8 *env, Int32 count,
	Int32 volumeLeft, Int32 volumeRight, Int16 *const *echo)
{
	if (count <= 0 || (count & 3) ||
	    ((uintptr_t(left) | uintptr_t(right)) & 15u) ||
	    (uintptr_t(pcm) & 7u) || (uintptr_t(env) & 3u) ||
	    (echo && ((uintptr_t(echo[0]) | uintptr_t(echo[1])) & 7u)))
		std::abort();
	if (echo) ++mmiEchoCalls; else ++mmiMainCalls;
	for (Int32 i = 0; i < count; ++i)
	{
		const Int32 sample = (Int32(pcm[i]) * env[i]) >> 7;
		const Int32 volumes[2] = { volumeLeft, volumeRight };
		Int32 *main[2] = { left, right };
		for (int ch = 0; ch < 2; ++ch)
		{
			const Int32 product = sample * volumes[ch];
			main[ch][i] = Int32(Uint32(main[ch][i]) + Uint32(product));
			if (echo)
			{
				const Int32 e = echo[ch][i] + (product >> 7);
				echo[ch][i] = e < -32768 ? -32768 : e > 32767 ? 32767 : e;
			}
		}
	}
}
extern "C" void SNSpcFIRDotMMIPS2(const Int16 *left, const Int16 *right,
	const Int16 *coeff, Int32 *result)
{
	if ((uintptr_t(left) | uintptr_t(right) | uintptr_t(coeff)) & 15u)
		std::abort();
	++mmiFirCalls;
	result[0] = result[1] = 0;
	for (int i = 0; i < 8; ++i)
	{
		result[0] += Int32(left[i]) * coeff[i];
		result[1] += Int32(right[i]) * coeff[i];
	}
}
#endif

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

static uint64_t Exercise(Uint32 rate, bool extended = false, bool fixedPitch = false)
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
                // Alternate fractional steps with exact integer phase steps
                // (including zero pitch) at the native output rate. This
                // covers fixed coefficients at nonzero fractional phases.
                if (fixedPitch && step >= 2)
                    for (Uint32 voice = 0; voice < 8; ++voice)
                    {
                        const Uint32 pitch = (step & 1) ?
                            ((voice + mask) & 3) * 0x1000 : (0x101 + voice * 0x471);
                        dsp.Write8(voice * 16 + SNSPCDSP_REG_PITCHLO, (Uint8)pitch);
                        dsp.Write8(voice * 16 + SNSPCDSP_REG_PITCHHI, (Uint8)(pitch >> 8));
                    }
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

// Synthetic non-ending or looping BRR; no echo and no commercial ROM.
struct VoiceFixture
{
    Uint8 ram[65536] = {};
    SNSpcDsp dsp{};
    SNSpcDspMixFull mixer{};
    VoiceFixture(bool loop = true)
    {
        dsp.SetMem(ram); dsp.SetMixer(0,&mixer); mixer.SetDsp(&dsp);
        dsp.Reset(); mixer.Reset();
        ram[0x1001] = ram[0x1003] = 0x20;
        for (unsigned block=0; block<128; ++block)
        {
            ram[0x2000+9*block] = (loop && block==0) ? 0x87 : 0x84;
            for (unsigned i=1; i<9; ++i)
                ram[0x2000+9*block+i] = (Uint8)(17*i+37*block);
        }
        dsp.Write8(SNSPCDSP_REG_DIR,0x10);
        dsp.Write8(SNSPCDSP_REG_VOLL,127); dsp.Write8(SNSPCDSP_REG_VOLR,127);
        dsp.Write8(SNSPCDSP_REG_MVOLL,127); dsp.Write8(SNSPCDSP_REG_MVOLR,127);
        dsp.Write8(SNSPCDSP_REG_PITCHHI,0x10);
        dsp.Write8(SNSPCDSP_REG_GAIN,96);
        dsp.Write8(SNSPCDSP_REG_FLG,0x20);
        dsp.Write8(SNSPCDSP_REG_KON,1);
    }
    uint64_t Mix(int n)
    {
        Capture out; out.rate=32000; out.samples=n;
        mixer.Mix(&out); dsp.UpdateFlags(&mixer);
        return out.produced==(Uint32)n ? out.hash : 0;
    }
    Uint8 Env() { return dsp.Read8(SNSPCDSP_REG_ENVX); }
};

struct DacCapture : Capture {
    Uint32 channels=2;
    uint64_t left=UINT64_C(1469598103934665603);
    void GetFormat(Uint32 *r, Uint32 *b, Uint32 *c) override {
        *r=rate; *b=16; *c=channels;
    }
    void OutputSamplesStereo(Int16 *l, Int16 *r, Int32 n) override {
        Capture::OutputSamplesStereo(l,r,n);
        for(Int32 i=0;i<n;++i) { left^=(Uint16)l[i]; left*=UINT64_C(1099511628211); }
    }
    void OutputSamplesMono(Int16 *p, Int32 n) override {
        produced+=n;
        for(Int32 i=0;i<n;++i) { left^=(Uint16)p[i]; left*=UINT64_C(1099511628211); }
    }
};
static bool CheckMonoDac()
{
    VoiceFixture a,b;
    bool ok=true;
    for(unsigned step=0;step<8;++step) {
        DacCapture stereo, mono;
        stereo.rate=mono.rate=32000; stereo.samples=mono.samples=137+step;
        mono.channels=step==7?2:1;
        Uint8 flg=step==3?0x60:0x20;
        a.dsp.Write8(SNSPCDSP_REG_FLG,flg); b.dsp.Write8(SNSPCDSP_REG_FLG,flg);
        a.mixer.Mix(&stereo); b.mixer.Mix(&mono);
        a.dsp.UpdateFlags(&a.mixer); b.dsp.UpdateFlags(&b.mixer);
        ok &= stereo.produced==mono.produced && stereo.left==mono.left && a.Env()==b.Env();
        if(step==7) ok &= stereo.hash==mono.hash;
    }
    std::printf("Mono/stereo DAC resume: %s\n",ok?"PASS":"FAIL");
    return ok;
}

static bool CheckDirectGain()
{
    VoiceFixture a,b;
    a.Mix(19); b.Mix(19);
    a.dsp.Write8(SNSPCDSP_REG_GAIN,32);
    a.Mix(1);
    bool change = a.Env()==32;
    // Give both voices identical BRR time, but mute only one.
    b.Mix(1);
    a.dsp.Write8(SNSPCDSP_REG_GAIN,0);
    Capture zero;
    for (int i=0;i<2*37;++i) zero.Add(0);
    bool silence = a.Mix(37)==zero.hash && a.Env()==0;
    b.Mix(37);
    a.dsp.Write8(SNSPCDSP_REG_GAIN,96);
    bool continuity = a.Mix(31)==b.Mix(31) && a.Env()==96;
    std::printf("direct GAIN change/mute/continuity: %s/%s/%s\n",
        change?"PASS":"FAIL",silence?"PASS":"FAIL",continuity?"PASS":"FAIL");
    return change && silence && continuity;
}

static bool CheckStoppedGainRate()
{
    bool ok=true;
    for (Uint8 mode : {0x80,0xA0,0xC0,0xE0})
    {
        VoiceFixture a;
        a.Mix(1);
        a.dsp.Write8(SNSPCDSP_REG_GAIN,mode);
        a.Mix(5000);
        if (a.Env()!=96) ok=false;
        // Re-enabling highest rate must not inherit a thousands-sample wait.
        a.dsp.Write8(SNSPCDSP_REG_GAIN,mode|31);
        a.Mix(8);
        if (a.Env()==96) ok=false;
    }
    std::printf("GAIN rate zero hold/resume: %s\n",ok?"PASS":"FAIL");
    return ok;
}

static bool CheckStoppedSustain()
{
    VoiceFixture a;
    a.dsp.Write8(SNSPCDSP_REG_ADSR1,0xff);
    a.dsp.Write8(SNSPCDSP_REG_ADSR2,0x80); // 5/8 sustain, rate 0
    a.dsp.Write8(SNSPCDSP_REG_KON,1);
    a.Mix(4096);
    Uint8 level=a.Env();
    a.Mix(12000);
    bool held=level>0 && level==a.Env();
    a.dsp.Write8(SNSPCDSP_REG_ADSR2,0x9f);
    a.Mix(128);
    bool resumed=a.Env()<level;
    std::printf("ADSR sustain rate zero hold/resume: %s/%s\n",
        held?"PASS":"FAIL",resumed?"PASS":"FAIL");
    return held && resumed;
}

static bool CheckRetrigger()
{
    VoiceFixture a,b;
    a.Mix(29);
    a.dsp.Write8(SNSPCDSP_REG_KON,1);
    bool pcm = a.Mix(49)==b.Mix(49);
    // ADSR attack should start at the same level as a fresh attack.
    VoiceFixture c,d;
    c.Mix(39);
    c.dsp.Write8(SNSPCDSP_REG_ADSR1,0x83);
    d.dsp.Write8(SNSPCDSP_REG_ADSR1,0x83);
    c.dsp.Write8(SNSPCDSP_REG_KON,1);
    d.dsp.Write8(SNSPCDSP_REG_KON,1);
    c.Mix(1); d.Mix(1);
    bool env = c.Env()==d.Env();
    std::printf("KON restarts BRR/envelope: %s/%s\n",pcm?"PASS":"FAIL",env?"PASS":"FAIL");
    return pcm && env;
}

static bool CheckReleaseEndx()
{
    VoiceFixture a(false), b(false);
    a.Mix(19); b.Mix(19);
    a.dsp.Write8(SNSPCDSP_REG_KOFF,1);
    b.dsp.Write8(SNSPCDSP_REG_KOFF,1);
    a.dsp.Write8(SNSPCDSP_REG_GAIN,0);
    a.Mix(1); b.Mix(1);
    bool releasing = a.Env()>0 && a.Env()<96 && a.Env()==b.Env();
    a.Mix(300); b.Mix(300);
    bool ended = a.Env()==0 && !(a.dsp.Read8(SNSPCDSP_REG_ENDX)&1) &&
                 b.Env()==0 && !(b.dsp.Read8(SNSPCDSP_REG_ENDX)&1);
    a.dsp.Write8(SNSPCDSP_REG_GAIN,127);
    a.Mix(50);
    bool stopped = a.Env()==0;
    std::printf("KOFF release/ENDX/no revival: %s/%s/%s\n",
        releasing?"PASS":"FAIL",ended?"PASS":"FAIL",stopped?"PASS":"FAIL");
    return releasing && ended && stopped;
}

/* Independent hardware envelope landmarks, at the native 32 kHz rate.
   These check the actual mixer rather than comparing its two backends.
   The current mixer still uses a local rate countdown, not global phase. */
class EnvelopeProbe : public SNSpcDspMixFull {
public:
    void SetupRate(Uint32 rate=32000) { BuildLookupTables(rate); m_nSampleRate=rate; }
    void Advance(Uint8 *out, int n) { OutputEnvelope(0,out,n); }
    int Level11() { return GetChannel(0)->iEnvelope >> 12; }
};
static bool CheckEnvelopeHardware()
{
    Uint8 ram[65536]={};
    SNSpcDsp dsp{};
    EnvelopeProbe probe{};
    dsp.SetMem(ram); dsp.SetMixer(0,&probe);
    probe.SetDsp(&dsp); dsp.Reset(); probe.Reset(); probe.SetupRate();
    Uint8 env[1281]={};
    dsp.Write8(SNSPCDSP_REG_DIR,0x10);
    ram[0x1001]=0x20;
    dsp.Write8(SNSPCDSP_REG_ADSR1,0xff);
    dsp.Write8(SNSPCDSP_REG_ADSR2,0xe0);
    dsp.Write8(SNSPCDSP_REG_KON,1);
    probe.Advance(env,2);
    const bool attack=(env[0]==64 && env[1]==127 && probe.Level11()==2047);
    probe.Advance(env,64);
    const bool sustain=(probe.Level11()==2039 && env[63]==127);
    // The rate-31 exponential mode must reach actual zero, not merely ENVX=0.
    dsp.Write8(SNSPCDSP_REG_ADSR1,0);
    dsp.Write8(SNSPCDSP_REG_GAIN,1);
    dsp.Write8(SNSPCDSP_REG_KON,1);
    probe.Advance(env,1);
    dsp.Write8(SNSPCDSP_REG_GAIN,0xbf);
    probe.Advance(env,16);
    const bool expZero=probe.Level11()==0;
    dsp.Write8(SNSPCDSP_REG_GAIN,0);
    dsp.Write8(SNSPCDSP_REG_KON,1);
    probe.Advance(env,1);
    dsp.Write8(SNSPCDSP_REG_GAIN,0xde); // linear increase, native period 2
    probe.Advance(env,4);
    const bool gainRate=(env[0]==2 && env[1]==2 && env[2]==4 && env[3]==4);
    dsp.Write8(SNSPCDSP_REG_GAIN,0);
    dsp.Write8(SNSPCDSP_REG_KON,1);
    probe.Advance(env,1);
    dsp.Write8(SNSPCDSP_REG_GAIN,0xc3); // rate 3: 1280 native clocks
    probe.Advance(env,1281);
    const bool slowRate=env[0]==2 && env[1279]==2 && env[1280]==4;
    // 48kHz: a native release tick spans 1.5 output frames.
    probe.SetupRate(48000);
    dsp.Write8(SNSPCDSP_REG_GAIN,16);
    dsp.Write8(SNSPCDSP_REG_KON,1);
    probe.Advance(env,1);
    dsp.Write8(SNSPCDSP_REG_KOFF,1);
    probe.Advance(env,3);
    const bool releaseRate=probe.Level11()==240;
    std::printf("S-DSP envelope fast attack / top sustain / exponential zero / rate periods / release scaling: %s/%s/%s/%s/%s\n",
        attack?"PASS":"FAIL",sustain?"PASS":"FAIL",expZero?"PASS":"FAIL",
        gainRate&&slowRate?"PASS":"FAIL",releaseRate?"PASS":"FAIL");
    return attack&&sustain&&expZero&&gainRate&&slowRate&&releaseRate;
}

int main()
{
	static const Uint32 rates[] = { 32000, 44100, 48000, 24000 };
	static const uint64_t expected[] = {
		UINT64_C(0x40A222946EF03CCB), UINT64_C(0xF939CB6ECED41529),
		UINT64_C(0x4ABB846249456CA3), UINT64_C(0xC6411D867037B946)
	};
	int failures = CheckEchoWriteDisable() ? 0 : 1;
	if (!CheckMasterMute()) failures++;
	if (!CheckMonoDac()) failures++;
	if (!CheckDirectGain()) failures++;
	if (!CheckStoppedGainRate()) failures++;
	if (!CheckStoppedSustain()) failures++;
	if (!CheckRetrigger()) failures++;
	if (!CheckReleaseEndx()) failures++;
	if (!CheckEnvelopeHardware()) failures++;
	for (Uint32 i = 0; i < sizeof(rates)/sizeof(rates[0]); i++)
	{
		uint64_t result = Exercise(rates[i]);
		std::printf("mixer_feedback_test: rate=%u hash=%016llX\n",
			(unsigned)rates[i], (unsigned long long)result);
		if (result != expected[i]) failures++;
	}
	static const uint64_t extendedExpected[] = { UINT64_C(0xD06E3FA0FD6BF507), UINT64_C(0x9AABD4394F19C46C), UINT64_C(0xCD0D5DD921465248), UINT64_C(0x81CFFF0DB78445AC) };
	for (Uint32 i = 0; i < sizeof(rates)/sizeof(rates[0]); i++)
	{
		uint64_t result = Exercise(rates[i], true);
		std::printf("mixer_feedback_extended: rate=%u hash=%016llX\n",
			(unsigned)rates[i], (unsigned long long)result);
		if (result != extendedExpected[i]) failures++;
	}
    // Reference hashes from the corrected scalar mixer; PS2 prefix/tail and cache variants must match.
    static const uint64_t fixedExpected[] = {
        UINT64_C(0x5BB0A4E816DCEA90), UINT64_C(0x9CBAE02E9B61C3CB),
        UINT64_C(0x6C361821C65140BE), UINT64_C(0xCA96474276E8DAB9)
    };
    for (Uint32 i = 0; i < sizeof(rates)/sizeof(rates[0]); ++i)
    {
        const uint64_t result = Exercise(rates[i], true, true);
        if (result != fixedExpected[i]) failures++;
        std::printf("mixer_feedback_fixed_pitch: rate=%u hash=%016llX\n",
            (unsigned)rates[i], (unsigned long long)result);
    }
#ifdef SNSPCDSP_MMI_HOST_TEST
	std::printf("MMI wrapper model: main=%u echo=%u FIR=%u\n", mmiMainCalls, mmiEchoCalls, mmiFirCalls);
	if (!mmiMainCalls || !mmiEchoCalls || !mmiFirCalls) ++failures;
#endif
	return failures ? 1 : 0;
}
