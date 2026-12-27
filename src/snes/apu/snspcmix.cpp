/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snspcmix behavior for SNES audio processing.
 */

#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include "types.h"
#include "prof.h"
#include "snspcdsp.h"
#include "snspcmix.h"
#include "snspcmath.h"
#include "console.h"
#include "mixbuffer.h"
#include "sntiming.h"
#include "snspcdefs.h"
#include "sndbglog.h"
extern "C" {
#include "snspcbrr.h"
};
#if CODE_PLATFORM == CODE_PS2
#include "ps2mem.h"
#endif

#define SNSPCDSP_INFOSCRATCHPAD ((CODE_PLATFORM == CODE_PS2) && TRUE)
#define SNSPCDSP_MIXSILENCE (FALSE)

#define SNSPCDSP_MIXASM ((CODE_PLATFORM == CODE_PS2) && 1)
#ifndef SNSPCDSP_VOICE_MMI
#define SNSPCDSP_VOICE_MMI 1
#endif
#if ((CODE_PLATFORM == CODE_PS2) && SNSPCDSP_VOICE_MMI) || defined(SNSPCDSP_MMI_HOST_TEST)
#define SNSPCDSP_MMI_VOICE_ACTIVE 1
#else
#define SNSPCDSP_MMI_VOICE_ACTIVE 0
#endif


#ifndef SNSPCDSP_BRR_CACHE
#define SNSPCDSP_BRR_CACHE 1
#endif

#ifndef SNSPCDSP_FIR_MMI
#define SNSPCDSP_FIR_MMI 1
#endif
#if ((CODE_PLATFORM == CODE_PS2) && SNSPCDSP_FIR_MMI) || defined(SNSPCDSP_MMI_HOST_TEST)
#define SNSPCDSP_MMI_FIR_ACTIVE 1
#else
#define SNSPCDSP_MMI_FIR_ACTIVE 0
#endif

extern "C" void SNSpcFIRDotMMIPS2(const Int16 *pHistoryLeft,
	const Int16 *pHistoryRight, const Int16 *pCoeff, Int32 *pResult);

/* PS2 EE hot path for the historical Revive voice-mix formula.
   PMON/OUTX remain on the separate hardware-even voice-output path. */
#if CODE_PLATFORM == CODE_PS2
extern "C" void SNSpcMixVoicePS2(Int32 *pOutLeft, Int32 *pOutRight,
	const Int16 *pIn, const Uint8 *pEnvelope, Int32 nSamples,
	Int32 iVolLeft, Int32 iVolRight);
#endif

#if SNSPCDSP_MMI_VOICE_ACTIVE
extern "C" void SNSpcMixVoiceMMIPS2(Int32 *pOutLeft, Int32 *pOutRight,
	const Int16 *pIn, const Uint8 *pEnvelope, Int32 nSamples,
	Int32 iVolLeft, Int32 iVolRight, Int16 *const *pEcho);
#endif

Uint32 _ChMask=0xFF;

#if SNESTICLE_ROMLAB
Uint64 g_RomLabDspWriteSplits = 0;
Uint64 g_RomLabDspFinalBlocks = 0;
Uint64 g_RomLabDspEchoSaturations = 0;
#endif

typedef Int16 SNSpcEchoSampleT;
typedef Int32 SNSpcMixSampleT;

static void _SNSpcDspBuildVoiceOutput(
	Int16 *pOut, const Int16 *pIn,
	const Uint8 *pEnvelope, Int32 nSamples)
{
	while (nSamples-- > 0)
		*pOut++ = SNSpcDspVoiceOutput(*pIn++, *pEnvelope++);
}

/* Native S-DSP envelope intervals in 32 kHz sample clocks. These are
   hardware rate indices rather than rounded millisecond durations.
   The legacy mixer still uses one countdown per voice; the shared DSP
   counter phase and five-sample KON pipeline are separate accuracy work. */
static const Uint16 kEnvPeriods[32] = {
    0, 2048, 1536, 1280, 1024, 768, 640, 512,
    384, 320, 256, 192, 160, 128, 96, 80,
    64, 48, 40, 32, 24, 20, 16, 12,
    10, 8, 6, 5, 4, 3, 2, 1
};

// Keep the existing 23-bit save-state representation; perform envelope
// arithmetic in the DSP's actual 11-bit domain (ENVX is the upper seven).
static const unsigned kEnvShift = SNSPCDSP_ENVELOPE_BITS - 11;
static const Int32 kEnvMax = 0x7ff;

static inline Int32 EnvelopeExponentialDown(Int32 level)
{
    if (level <= 0) return 0;
    --level;
    return level - (level >> 8);
}

static Uint32 _SNSpcDsp_NoiseFreq[32]=
{
	0,	16,	21,	25,	31,	42,	50,	63,	83,	100,
	125,	107,	200,	250,	333,	400,	500,	667,	800,	1000,	1300,
	1600,	2000,	2700,	3200,	4000,	5300,	6400,	8000,	10700,	16000,	32000
};

void SNSpcDspMix::BuildLookupTables(Uint32 nSampleRate)
{
    const Uint32 scale = (Uint32)(((Uint64)nSampleRate << 16) / SNSPCDSP_SAMPLERATE);
    m_EnvTicks[0] = 0;
    for (unsigned i=1; i<32; ++i)
    {
        const Uint32 ticks = kEnvPeriods[i] * scale;
        // The non-native mixer remains one update at most per output sample.
        m_EnvTicks[i] = ticks < 65536u ? 65536u : ticks;
    }
}

void SNSpcDspMix::Reset()
{
	memset(m_Channels, 0, sizeof(m_Channels));
	m_nSampleRate = 0;
}

void SNSpcDspMix::KeyOn(Int32 iChannel)
{
	SNSpcChannelT *pChannel = &m_Channels[iChannel];
	const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);

	pChannel->eEnvState  = SNSPCDSP_ENVSTATE_ATTACK;
	pChannel->nEnvCount  = 0;
	/* Restart the envelope, BRR filter and Gaussian history even if the
	   sample directory points to the block already being played. */
	pChannel->iEnvelope = 0;
	pChannel->iPhase = 14 << 16;
	pChannel->SetBlockAddress(m_pDsp->GetSampleDir(pRegs->srcn, 0));
	pChannel->uOldBlockAddr = pChannel->uBlockAddr;
	memset(pChannel->BlockData, 0, sizeof(pChannel->BlockData));
	pChannel->envx = pChannel->outx = 0;
    // clear endx
	pChannel->endx		 = FALSE;
}

void SNSpcDspMix::KeyOff(Int32 iChannel)
{
	SNSpcChannelT *pChannel = &m_Channels[iChannel];

	if ((pChannel->eEnvState!= SNSPCDSP_ENVSTATE_RELEASE) && (pChannel->eEnvState!= SNSPCDSP_ENVSTATE_SILENCE))
	{
		pChannel->eEnvState = SNSPCDSP_ENVSTATE_RELEASE;
		pChannel->nEnvCount = 0;
	}
}

Bool SNSpcDspMix::GetChannelState(Int32 iChannel, Uint8 *pEnvX, Uint8 *pOutX)
{
	SNSpcChannelT *pChannel = &m_Channels[iChannel];
	Bool endx = FALSE;

	*pEnvX = pChannel->envx;
	*pOutX = pChannel->outx;
	endx   = pChannel->endx;

	pChannel->endx = FALSE;
	return endx;
}

Int32 SNSpcDspMix::OutputEnvelope(Int32 iChannel, Uint8 *pOut, Int32 nSamples)
{
	SNSpcChannelT *pChannel = GetChannel(iChannel);
	const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);
	Int32 iEnvelope;
	Int32 nEnvCount;
	Int32 nEnvRate = 0;

	// envx=0 by default
	pChannel->envx = 0;
	pChannel->outx = 0;

	#if !SNSPCDSP_MIXSILENCE
	// sample has ended
	if (!pChannel->HasPlayback())
	{
		return 0;
	}
	#endif

	// initialze envelope state based on register settings
	if (!(pRegs->adsr1 & 0x80))
	{
		SNSpcEnvStateE eNewState = pChannel->eEnvState;

		if (pChannel->eEnvState!=SNSPCDSP_ENVSTATE_RELEASE && pChannel->eEnvState!=SNSPCDSP_ENVSTATE_SILENCE)
		{
			// enforce gain modes
			switch (pRegs->gain >> 5)
			{
			case 0x6:
				eNewState = SNSPCDSP_ENVSTATE_INCREASELINEAR;
				break;
			case 0x7:
				eNewState = SNSPCDSP_ENVSTATE_INCREASEBENTLINE;
				break;
			case 0x4:
				eNewState = SNSPCDSP_ENVSTATE_DECREASELINEAR;
				break;
			case 0x5:
				eNewState = SNSPCDSP_ENVSTATE_DECREASEEXP;
				break;
			default:
				eNewState = SNSPCDSP_ENVSTATE_DIRECT;
			}

			// the equivilent of a gain "key-on"
			if (eNewState!= pChannel->eEnvState)
			{
				pChannel->eEnvState = eNewState;
				pChannel->nEnvCount = 0;
			}
		}
	}

#if !SNSPCDSP_MIXSILENCE
	if (pChannel->eEnvState==SNSPCDSP_ENVSTATE_SILENCE)
	{
		return 0;
	}
#endif

	/* Fixed GAIN is sampled continuously, including zero. Zero volume
	   must not stop BRR decoding or override an active release. */
	if (pChannel->eEnvState == SNSPCDSP_ENVSTATE_DIRECT)
	{
		pChannel->iEnvelope = (pRegs->gain & 0x7f) << (SNSPCDSP_ENVELOPE_BITS - 7);
		pChannel->nEnvCount = 0;
		pChannel->envx = pRegs->gain & 0x7f;
		memset(pOut, pChannel->envx, nSamples);
		return 1;
	}

	/* Rate zero has no ticks, not a very long but finite period.
	   Clear the local countdown so a later nonzero rate can resume. */
	const Bool bStoppedSustain =
		pChannel->eEnvState == SNSPCDSP_ENVSTATE_SUSTAIN && !(pRegs->adsr2 & 0x1f);
	const Bool bStoppedGain =
		pChannel->eEnvState >= SNSPCDSP_ENVSTATE_INCREASELINEAR &&
		pChannel->eEnvState <= SNSPCDSP_ENVSTATE_DECREASEEXP &&
		!(pRegs->gain & 0x1f);
	if (bStoppedSustain || bStoppedGain)
	{
		pChannel->nEnvCount = 0;
        // Older save states could contain the invalid envelope value 0x800.
        if (pChannel->iEnvelope > (kEnvMax << kEnvShift))
            pChannel->iEnvelope = kEnvMax << kEnvShift;
		pChannel->envx = pChannel->iEnvelope >> (SNSPCDSP_ENVELOPE_BITS - 7);
		memset(pOut, pChannel->envx, nSamples);
		return 1;
	}

	PROF_ENTER("SNSpcDspOutputEnvelope");

	// process envelope
    iEnvelope = pChannel->iEnvelope >> kEnvShift;
    if (iEnvelope > kEnvMax) iEnvelope = kEnvMax;
    if (iEnvelope < 0) iEnvelope = 0;
    nEnvCount = pChannel->nEnvCount;
    while (nSamples > 0)
    {
        if (nEnvCount <= 0)
        {
            switch (pChannel->eEnvState)
            {
            case SNSPCDSP_ENVSTATE_ATTACK:
            {
                const unsigned attack = pRegs->adsr1 & 15u;
                nEnvRate = m_EnvTicks[2u * attack + 1u];
                iEnvelope += attack == 15u ? 0x400 : 0x20;
                if (iEnvelope > kEnvMax)
                {
                    iEnvelope = kEnvMax;
                    pChannel->eEnvState = SNSPCDSP_ENVSTATE_DECAY;
                }
                break;
            }
            case SNSPCDSP_ENVSTATE_DECAY:
                nEnvRate = m_EnvTicks[16u + ((pRegs->adsr1 >> 4) & 7u) * 2u];
                iEnvelope = EnvelopeExponentialDown(iEnvelope);
                if ((iEnvelope >> 8) == (pRegs->adsr2 >> 5))
                    pChannel->eEnvState = SNSPCDSP_ENVSTATE_SUSTAIN;
                break;
            case SNSPCDSP_ENVSTATE_SUSTAIN:
                if (!(pRegs->adsr2 & 31u))
                {
                    // Decay can enter stopped sustain during this very block.
                    nEnvCount = 0;
                    nEnvRate = 0;
                    memset(pOut, (Uint8)(iEnvelope >> 4), nSamples);
                    nSamples = 0;
                    continue;
                }
                nEnvRate = m_EnvTicks[pRegs->adsr2 & 31u];
                iEnvelope = EnvelopeExponentialDown(iEnvelope);
                break;
            case SNSPCDSP_ENVSTATE_RELEASE:
                nEnvRate = m_EnvTicks[31];
                iEnvelope -= 8;
                if (iEnvelope <= 0)
                {
                    iEnvelope = 0;
                    pChannel->eEnvState = SNSPCDSP_ENVSTATE_SILENCE;
                }
                break;
            case SNSPCDSP_ENVSTATE_DECREASELINEAR:
                nEnvRate = m_EnvTicks[pRegs->gain & 31u];
                iEnvelope -= 0x20;
                if (iEnvelope < 0) iEnvelope = 0;
                break;
            case SNSPCDSP_ENVSTATE_DECREASEEXP:
                nEnvRate = m_EnvTicks[pRegs->gain & 31u];
                iEnvelope = EnvelopeExponentialDown(iEnvelope);
                break;
            case SNSPCDSP_ENVSTATE_INCREASELINEAR:
                nEnvRate = m_EnvTicks[pRegs->gain & 31u];
                iEnvelope += 0x20;
                if (iEnvelope > kEnvMax) iEnvelope = kEnvMax;
                break;
            case SNSPCDSP_ENVSTATE_INCREASEBENTLINE:
                nEnvRate = m_EnvTicks[pRegs->gain & 31u];
                iEnvelope += iEnvelope >= 0x600 ? 8 : 0x20;
                if (iEnvelope > kEnvMax) iEnvelope = kEnvMax;
                break;
            default:
                iEnvelope = 0;
                // Emit the remaining zero run without processing the counter.
                nEnvCount = 0;
                nEnvRate = 0;
                memset(pOut, 0, nSamples);
                nSamples = 0;
                continue;
            }
            nEnvCount += nEnvRate;
        }

		// A positive countdown holds this exact envelope until the next
		// update. Emit the whole constant run, including the current sample.
		// If the rate is <= one sample, retain one update per sample.
		Int32 run = nEnvCount > 0 ?
			(Int32)(((Uint32)nEnvCount + 0xFFFFu) >> 16) : 1;
		if (run > nSamples) run = nSamples;
		const Uint8 value = (Uint8)(iEnvelope >> 4);
		if (run == 1) *pOut = value;
		else memset(pOut, value, run);
		pOut += run;
		nEnvCount -= run * (1 << 16);
		nSamples -= run;
	}

	// cleanup
	pChannel->iEnvelope = iEnvelope << kEnvShift;
	pChannel->nEnvCount = nEnvCount;

	// update envx
	pChannel->envx = iEnvelope >> 4;

	// ENDX belongs to BRR end headers, not to envelope release.

	PROF_LEAVE("SNSpcDspOutputEnvelope");
	return 1;
}

// full (real) mixer

void SNSpcDspMixFull::Reset()
{
	SNSpcDspMix::Reset();

	memset(&m_Echo, 0, sizeof(m_Echo));
	memset(m_EchoBuffer, 0, sizeof(m_EchoBuffer));
	memset(&m_BRRCache, 0, sizeof(m_BRRCache));
	m_iNoisePhase = 0;
	m_uNoiseGen   = 1;
}

Int32 SNSpcDspMixFull::OutputNoise(Int16 *pOut, Int32 nSamples, Int32 nSampleRate)
{
	Uint32 uNoiseFreq;
	Int32 iNoisePhase;
	Int32 iNoisePhaseInc;
	Uint32 uNoiseGen;

	iNoisePhase = m_iNoisePhase;
	uNoiseGen   = m_uNoiseGen;
	if (uNoiseGen==0) uNoiseGen=1;

	// get noise frequency
	uNoiseFreq = _SNSpcDsp_NoiseFreq[m_pDsp->GetReg(SNSPCDSP_REG_FLG) & 0x1F];

	iNoisePhaseInc = 0x10000 * uNoiseFreq / nSampleRate;

	while (nSamples > 0)
	{
		while (iNoisePhase >= 0x10000)
		{
			uNoiseGen<<=1;
			if (uNoiseGen & 0x80000000)
			{
				uNoiseGen^=0x0040001;
			}

			iNoisePhase-= 0x10000;
		}

		iNoisePhase+=iNoisePhaseInc;

		*pOut++ = (Int16)uNoiseGen;
		nSamples--;
	}

	m_iNoisePhase = iNoisePhase;
	m_uNoiseGen   = uNoiseGen;
	return 1;
}

void SNSpcDspMixFull::FetchBlock(Int32 iChannel)
{
	SNSpcChannelT *pChannel = GetChannel(iChannel);
	Uint8 uFlags = 0;

	// Keep the three decoded samples immediately before the new BRR block.
	// Gaussian interpolation at phase -2 needs [-3,-2,-1,0].
	pChannel->BlockData[0][13] = pChannel->BlockData[1][13];
	pChannel->BlockData[0][14] = pChannel->BlockData[1][14];
	pChannel->BlockData[0][15] = pChannel->BlockData[1][15];

	// decode next block
	if (pChannel->HasBlock())
	{
		PROF_ENTER("SNSpcBRRDecode");
		Uint8 scratch[9];
#if SNSPCDSP_BRR_CACHE
		uFlags = SNSpcBRRDecodeCached(&m_BRRCache, pChannel->uBlockAddr,
			m_pDsp->GetSampleBlock(pChannel->uBlockAddr, scratch),
			pChannel->BlockData[1], pChannel->BlockData[0][15], pChannel->BlockData[0][14]);
#else
		uFlags = SNSpcBRRDecode(m_pDsp->GetSampleBlock(pChannel->uBlockAddr, scratch),
			pChannel->BlockData[1], pChannel->BlockData[0][15], pChannel->BlockData[0][14]);
#endif
		PROF_LEAVE("SNSpcBRRDecode");
		pChannel->SetBlockAddress((Uint16)(pChannel->uBlockAddr + 9));
	}  else
	{
		// fade out slowly
		SNSpcBRRClear(pChannel->BlockData[1], 0);
	}

	// end of sample reached?
	if (uFlags&1)
	{
		const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);

		//$ set ENDX
		pChannel->endx = TRUE;
		//m_RegsSNSPCDSP_REG_ENDX] |=   1 << iChannel;

		if (uFlags & 2 )
		{
			// do looping here?
			pChannel->SetBlockAddress(m_pDsp->GetSampleDir(pRegs->srcn, 2));
		} else
		{
			#if SNESTICLE_ROMLAB
            ++g_RomLabDspFinalBlocks;
#endif
            pChannel->BeginDecodedTail();
		}
	}
}

Int32 SNSpcDspMixFull::OutputSample(Int32 iChannel, Int16 *pOut, Int32 nSamples, Int32 nSampleRate, const Int16 *pPitchMod)
{
	SNSpcChannelT *pChannel = GetChannel(iChannel);
	const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);
	Int32 iPhase;
	Int32 iPhaseInc;
	Uint32 uPitch;
	Int16 *pBlockData;
	Int16 *const outputStart = pOut;
	const Int32 outputCount = nSamples;

#if !SNSPCDSP_MIXSILENCE
	if (!pChannel->HasPlayback())
	{
		pChannel->uOldBlockAddr = pChannel->uBlockAddr;
		// silent sample data
		return 0;
	}
#endif

	PROF_ENTER("SNSpcDspOutputSample");

	pBlockData = pChannel->BlockData[1];

	// did something external change the block address?
	// fix to keep interpolation correct
	if (pChannel->uBlockAddr!= pChannel->uOldBlockAddr)
	{
		/* Preserve a complete Gaussian history window when SRCN/sample address
		   changes underneath a playing voice. Indices below zero intentionally
		   refer to the previous-row tail maintained by FetchBlock(). */
		Int32 iSampleIndex = pChannel->iPhase >> 16;
		Int16 iPrevSample = pBlockData[iSampleIndex - 1];
		Int16 iCurrentSample = pBlockData[iSampleIndex + 0];
		Int16 iNextSample = pBlockData[iSampleIndex + 1];
		pBlockData[13] = iPrevSample;
		pBlockData[14] = iCurrentSample;
		pBlockData[15] = iNextSample;

		// trigger decode, retain fractional component
		pChannel->iPhase &= 0xFFFF;
		pChannel->iPhase |= 14 << 16;
	}

	// get pitch
	uPitch = pRegs->pitch_lo | (pRegs->pitch_hi<<8);
	uPitch&= 0x3FFF;

	iPhase = pChannel->iPhase;

	// output at correct pitch based on sample rate
	const Bool bNativeRate = nSampleRate == SNSPCDSP_SAMPLERATE;
	iPhaseInc = bNativeRate ? uPitch : uPitch * SNSPCDSP_SAMPLERATE / nSampleRate;
	iPhaseInc <<= 4;

    // Unmodulated voices are common. Resolve pitch once per block and
    // avoid testing PMON for every sample. Integer phase steps keep the
    // same Gaussian coefficient quartet, even across BRR block refills.
    if (!pPitchMod && !(iPhaseInc & 0xffff))
    {
        const Uint32 frac = ((Uint32)iPhase >> 8) & 0xffu;
        const SNSpcDspGaussianQuartet &coeff = _SNSpcDspGaussianQuartets.Row[frac];
        const Int32 c0 = coeff.C[0], c1 = coeff.C[1];
        const Int32 c2 = coeff.C[2], c3 = coeff.C[3];
        if (!iPhaseInc && nSamples > 0 && iPhase < (30 << 16))
        {
            // With zero pitch the same interpolated sample is repeated.
            // Fetch once if the initial phase crosses the BRR boundary.
            // A larger initial phase stays on the regular path.
            if (iPhase >= (14 << 16))
            {
                if (!pChannel->HasBlock()) {
                    pChannel->EndBlock();
                    goto finished;
                }
                FetchBlock(iChannel);
                iPhase -= (16 << 16);
            }
            const Int16 value = SNSpcDspInterpolateGaussian(
                &pBlockData[iPhase >> 16], (Uint16)iPhase);
            while (nSamples > 0) { *pOut++ = value; --nSamples; }
        }
        while (nSamples-- > 0)
        {
            if (iPhase >= (14 << 16))
            {
                if (!pChannel->HasBlock()) {
                    pChannel->EndBlock();
                    goto finished;
                }
                FetchBlock(iChannel);
                iPhase -= (16 << 16);
            }
            const Int16 *sample = &pBlockData[iPhase >> 16];
            Int32 value = (c0 * sample[-1]) >> 11;
            value += (c1 * sample[0]) >> 11;
            value += (c2 * sample[1]) >> 11;
            value = (Int16)value;
            value += (c3 * sample[2]) >> 11;
            *pOut++ = (Int16)(SNSpcDspClamp16(value) & ~1);
            iPhase += iPhaseInc;
        }
    }
    else if (!pPitchMod)
    {
        while (nSamples-- > 0)
        {
            if (iPhase >= (14 << 16))
            {
                if (!pChannel->HasBlock()) {
                    pChannel->EndBlock();
                    goto finished;
                }
                FetchBlock(iChannel);
                iPhase -= (16 << 16);
            }
            *pOut++ = SNSpcDspInterpolateGaussian(&pBlockData[iPhase >> 16],
                                                     (Uint16)iPhase);
            iPhase += iPhaseInc;
        }
    }
    else
    {
        // PMON is sample-dependent and must retain the original ordering.
        while (nSamples-- > 0)
        {
            if (iPhase >= (14 << 16))
            {
                if (!pChannel->HasBlock()) {
                    pChannel->EndBlock();
                    goto finished;
                }
                FetchBlock(iChannel);
                iPhase -= (16 << 16);
            }
            *pOut++ = SNSpcDspInterpolateGaussian(&pBlockData[iPhase >> 16],
                                                     (Uint16)iPhase);
            const Uint32 modPitch = SNSpcDspApplyPitchMod(uPitch, *pPitchMod++);
            iPhase += (Int32)((bNativeRate ? modPitch :
                       modPitch * SNSPCDSP_SAMPLERATE / nSampleRate) << 4);
        }
    }

finished:
    const Int32 produced = (Int32)(pOut - outputStart);
    if (produced < outputCount)
        memset(pOut, 0, (outputCount - produced) * sizeof(Int16));
    if (!pChannel->HasPlayback())
    {
        pChannel->eEnvState = SNSPCDSP_ENVSTATE_SILENCE;
        pChannel->iEnvelope = pChannel->nEnvCount = 0;
        pChannel->envx = pChannel->outx = 0;
        pChannel->endx = TRUE;
    }

    pChannel->uOldBlockAddr = pChannel->uBlockAddr;
    pChannel->iPhase = iPhase;
    PROF_LEAVE("SNSpcDspOutputSample");
    return produced;
}

/*
 * Keep the historical Revive main/echo mix math bit-for-bit:
 * decoded PCM * envelope >> 7, then per-channel volume. PMON/OUTX use the
 * separately clamped/even S-DSP voice latch and must not be substituted here.
 */
#if SNSPCDSP_MMI_VOICE_ACTIVE
/* Return the number of samples consumed by the MMI leaf. LQ/SQ require
   16-byte-aligned accumulators; LD/SD require 8-byte-aligned PCM/echo.
   Do not round up or read beyond the valid samples. */
static inline Int32 _MixVoiceMMIPrefix(
	Int32 *pOutLeft, Int32 *pOutRight,
	const Int16 *pIn, const Uint8 *pEnvelope,
	Int32 nSamples, Int32 iVolLeft, Int32 iVolRight,
	Int16 *pEchoLeft = NULL, Int16 *pEchoRight = NULL)
{
	if (nSamples < 4 ||
	    ((reinterpret_cast<uintptr_t>(pOutLeft) | reinterpret_cast<uintptr_t>(pOutRight)) & 15u) ||
	    ((reinterpret_cast<uintptr_t>(pIn) | reinterpret_cast<uintptr_t>(pEchoLeft) |
	      reinterpret_cast<uintptr_t>(pEchoRight)) & 7u) ||
	    (reinterpret_cast<uintptr_t>(pEnvelope) & 3u))
		return 0;
	const Int32 nVector = nSamples & ~3;
	Int16 *echo[2] = { pEchoLeft, pEchoRight };
	SNSpcMixVoiceMMIPS2(pOutLeft, pOutRight, pIn, pEnvelope, nVector,
		iVolLeft, iVolRight, pEchoLeft ? echo : NULL);
	return nVector;
}
#endif

static void _MixChannel(
	Int32 *pOutLeft, Int32 *pOutRight,
	const Int16 *pIn, const Uint8 *pEnvelope,
	Int32 nSamples, Int32 iVolLeft, Int32 iVolRight)
{
#if SNSPCDSP_MMI_VOICE_ACTIVE
	const Int32 done = _MixVoiceMMIPrefix(pOutLeft, pOutRight, pIn, pEnvelope,
		nSamples, iVolLeft, iVolRight);
	nSamples -= done;
	if (!nSamples) return;
	pOutLeft += done; pOutRight += done;
	pIn += done; pEnvelope += done;
#endif
#if CODE_PLATFORM == CODE_PS2
	SNSpcMixVoicePS2(pOutLeft, pOutRight, pIn, pEnvelope, nSamples,
		iVolLeft, iVolRight);
#else
	while (nSamples-- > 0)
	{
		Int32 iSample = SNSpcDspEnvelopeMixSample(*pIn++, *pEnvelope++);
		*pOutLeft++  += iSample * iVolLeft;
		*pOutRight++ += iSample * iVolRight;
	}
#endif
}

static void _MixChannelEcho(
	Int32 *pOutLeft, Int32 *pOutRight,
	SNSpcEchoSampleT *pEchoLeft, SNSpcEchoSampleT *pEchoRight,
	const Int16 *pIn, const Uint8 *pEnvelope,
	Int32 nSamples, Int32 iVolLeft, Int32 iVolRight)
{
#if SNSPCDSP_MMI_VOICE_ACTIVE
	const Int32 done = _MixVoiceMMIPrefix(pOutLeft, pOutRight, pIn, pEnvelope,
		nSamples, iVolLeft, iVolRight, pEchoLeft, pEchoRight);
	nSamples -= done;
	pOutLeft += done; pOutRight += done;
	pEchoLeft += done; pEchoRight += done;
	pIn += done; pEnvelope += done;
#endif
	while (nSamples-- > 0)
	{
		Int32 iSample = SNSpcDspEnvelopeMixSample(*pIn++, *pEnvelope++);
		Int32 iSampleLeft = iSample * iVolLeft;
		Int32 iSampleRight = iSample * iVolRight;
		Int32 iEchoLeft;
		Int32 iEchoRight;

		*pOutLeft++  += iSampleLeft;
		*pOutRight++ += iSampleRight;

		iEchoLeft  = (iSampleLeft >> 7) + *pEchoLeft;
		iEchoRight = (iSampleRight >> 7) + *pEchoRight;
		*pEchoLeft++  = (Int16)SNSpcDspClamp16(iEchoLeft);
		*pEchoRight++ = (Int16)SNSpcDspClamp16(iEchoRight);
	}
}

static void _SNSpcDspMemset64(Uint64 *pDest, Int32 nDwords)
{
	while (nDwords>=4)
	{
		pDest[0] = 0;
		pDest[1] = 0;
		pDest[2] = 0;
		pDest[3] = 0;
		pDest+=4;
		nDwords-=4;
	}

	while (nDwords > 0)
	{
		pDest[0] = 0;
		pDest+=1;
		nDwords-=1;
	}
}

/* The voice accumulator is in Q7 volume units. Clamp it before
   applying signed Q7 master volume, as on the PS2 MMI leaf. The previous
   final shift of six doubled the DAC gain (+6 dB); the host path also
   multiplied the unbounded accumulator, potentially wrapping int32.
   Use the same arithmetic for scalar and aligned vector samples. */
static inline void _MixEchoScalar(Int16 *out, const Int32 *main,
    const Int16 *echo, Int32 count, Int32 mainVol, Int32 echoVol)
{
    for (Int32 i=0;i<count;++i)
    {
        const Int32 m=SNSpcDspClamp16(main[i] >> 7);
        out[i]=(Int16)SNSpcDspClamp16((m*mainVol+echo[i]*echoVol) >> 7);
    }
}

#if SNSPCDSP_MIXASM

#if 1
__attribute__((noinline))
void _MixEcho(Int16 *pOut, Int32 *pMain, Int16 *pEcho, Int32 nSamples, Int32 iMainVol, Int32 iEchoVol)
{
	/* The DSP supplies aligned groups of eight samples. All six operands
	   are modified by the loop, and PMULTH/PMADDH overwrite HI/LO. Describe
	   that contract even with noinline: input-only operands permit aliases
	   and fail to describe the stores to the compiler. */
	__asm__ __volatile__ (
		"pcpyh       %4,%4           \n"
		"pcpyld      %4,%4,%4           \n"
		"pcpyh       %5,%5           \n"
		"pcpyld      %5,%5,%5           \n"

		"pnor		 $14, $0,$0			\n"
		"psrlw		 $14,$14,17         \n" // 7FFF
		"pnor		 $15, $0,$0			\n"
		"psllw		 $15,$15,15         \n" // 8000

		".set noreorder \n"
		".align 3           \n"
		"1:         \n"
		"lq          $8,0x00(%1)     \n"    // $8 = 4x main samples
		"lq          $9,0x10(%1)     \n"    // $9 = 4x main samples
		"lq         $10,0x00(%2)     \n"    // $10  = 8x echo samples
		"psraw		 $8,$8,7		 \n"
		"psraw		 $9,$9,7		 \n"
		"pminw       $8,$8,$14       \n"
		"pminw       $9,$9,$14       \n"
		"pmaxw       $8,$8,$15       \n"
		"pmaxw       $9,$9,$15       \n"
		"ppach		 $8,$9,$8         \n"
		"pmulth		 $0,$8,%4         \n"     // lo = 5 4 1 0
		"pmaddh		 $0,$10,%5        \n"     // hi = 7 6 3 2

		"pmflo		 $8				\n"  // 8 = 5 4 1 0
		"pmfhi		 $9				\n"  // 9 = 7 6 3 2
		"psraw		 $8,$8,7		 \n"
		"psraw		 $9,$9,7		 \n"
		"pminw       $8,$8,$14       \n"
		"pminw       $9,$9,$14       \n"
		"pmaxw       $8,$8,$15       \n"
		"pmaxw       $9,$9,$15       \n"
		"pcpyld		$10,$9,$8       \n"    // 3 2 1 0
		"pcpyud		$11,$8,$9       \n"    // 7 6 5 4
		"ppach		$10,$11,$10        \n" // 76543210
		"sq			$10,0x00(%0)     \n"
		"addiu      %0,%0,0x10         \n"

		"addiu      %3,%3,-8         \n"
		"addiu      %1,%1,0x20       \n"
		"bgtz       %3,1b \n"
		"addiu      %2,%2,0x10       \n"

		".set reorder \n"

		: "+&r" (pOut), "+&r" (pMain), "+&r" (pEcho), "+&r" (nSamples), "+&r" (iMainVol), "+&r" (iEchoVol)
		:
		: "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", "hi", "lo", "memory"
		);
}
#endif

#endif

#if !SNSPCDSP_MIXASM
void _MixEcho(Int16 *out, Int32 *main, Int16 *echo,
              Int32 count, Int32 mainVol, Int32 echoVol)
{
    _MixEchoScalar(out,main,echo,count,mainVol,echoVol);
}
#endif

// Timestamped DSP writes can create arbitrary (including odd) spans.
// Never let the R5900 leaf read/write beyond its aligned eight-frame
// prefix; the scalar tail is now identical to the vector arithmetic.
static inline void _MixEchoSpan(Int16 *out, Int32 *main, Int16 *echo,
                                Int32 count, Int32 mainVol, Int32 echoVol)
{
#if SNSPCDSP_MIXASM
    const Int32 bulk=count & ~7;
    if (bulk) _MixEcho(out,main,echo,bulk,mainVol,echoVol);
    out+=bulk; main+=bulk; echo+=bulk; count-=bulk;
#endif
    _MixEchoScalar(out,main,echo,count,mainVol,echoVol);
}

/*

            FLG(ECEN) ESA EDL    C0-C7           |
                 \/  \/  \/      \/     EVOL(L) |
                 *--------*   *------*    \/    |   *--------*
>-------------X->|External|-->|FIR   |-----X--->+-->|Parallel|---> Left D/O
 L-CH ECHO   /\  |Memory  |   |Filter| \/           |Serial  |
              |  *--------*   *------*  |           *--------*
              |                         |
              --------------X------------
                           /\
                           EFB

 */

template<bool FullFIR, bool WriteEcho, bool FIRMMI = false>
static Int32 _FilterEchoStereoImpl(SNSpcEchoSampleT *pEchoLeft, SNSpcEchoSampleT *pEchoRight, Int32 nSamples, Int32 iEchoFeedback, Int16 *pEchoBuf, Uint32 uEchoAddr, Uint32 uEchoSize, const Int16 *pCoeff, SNSpcFIRFilterT *pFilter)
{
	Int32 iFilterPos;
	iFilterPos = pFilter[0].iPos;
	Int16 history[2][8] _ALIGN(16);
	Int16 rotated[8][8] _ALIGN(16);
	if (FIRMMI)
	{
		// Rotate coefficients once per block rather than loading an
		// unaligned history window for every sample. Both histories
		// stay aligned, with their physical ring order unchanged.
		memcpy(history[0], pFilter[0].Line, sizeof(history[0]));
		memcpy(history[1], pFilter[1].Line, sizeof(history[1]));
		for (Uint32 pos = 0; pos < 8; ++pos)
			for (Uint32 tap = 0; tap < 8; ++tap)
				rotated[pos][tap] = pCoeff[(tap - pos) & 7u];
	}

	while (nSamples > 0)
	{
		Int32 iSampleL, iSampleR;
		Int32 iEchoSampleL, iEchoSampleR;
		Int16 *pFilterLineL, *pFilterLineR;

		iSampleL  = pEchoLeft[0];
		iSampleR  = pEchoRight[0];

		// fetch sample from echo buffer
		iEchoSampleL = pEchoBuf[uEchoAddr+0];             // (1.15.0)
		iEchoSampleR = pEchoBuf[uEchoAddr+1];             // (1.15.0)

		if (FIRMMI)
		{
			const Uint32 pos = (Uint32)iFilterPos & 7u;
			--iFilterPos;
			history[0][pos] = (Int16)iEchoSampleL;
			history[1][pos] = (Int16)iEchoSampleR;
			Int32 filtered[2];
			SNSpcFIRDotMMIPS2(history[0], history[1], rotated[pos], filtered);
			iEchoSampleL = filtered[0];
			iEchoSampleR = filtered[1];
		}
		else
		{
		// get pointer to start of filter line
		pFilterLineL = &pFilter[0].Line[iFilterPos&7];
		pFilterLineR = &pFilter[1].Line[iFilterPos&7];
		iFilterPos--;

		// write sample twice for doubled line
		pFilterLineL[0] = iEchoSampleL;
		pFilterLineL[8] = iEchoSampleL;
		pFilterLineR[0] = iEchoSampleR;
		pFilterLineR[8] = iEchoSampleR;

		// calculate FIR filter
		iEchoSampleL = pFilterLineL[0] * pCoeff[0];
		iEchoSampleR = pFilterLineR[0] * pCoeff[0];
		if (FullFIR)
		{
			iEchoSampleL+= pFilterLineL[1] * pCoeff[1];
			iEchoSampleR+= pFilterLineR[1] * pCoeff[1];
			iEchoSampleL+= pFilterLineL[2] * pCoeff[2];
			iEchoSampleR+= pFilterLineR[2] * pCoeff[2];
			iEchoSampleL+= pFilterLineL[3] * pCoeff[3];
			iEchoSampleR+= pFilterLineR[3] * pCoeff[3];
			iEchoSampleL+= pFilterLineL[4] * pCoeff[4];
			iEchoSampleR+= pFilterLineR[4] * pCoeff[4];
			iEchoSampleL+= pFilterLineL[5] * pCoeff[5];
			iEchoSampleR+= pFilterLineR[5] * pCoeff[5];
			iEchoSampleL+= pFilterLineL[6] * pCoeff[6];
			iEchoSampleR+= pFilterLineR[6] * pCoeff[6];
			iEchoSampleL+= pFilterLineL[7] * pCoeff[7];
			iEchoSampleR+= pFilterLineR[7] * pCoeff[7];
		}
		}
		iEchoSampleL >>= 7;
		iEchoSampleR >>= 7;

		// store sample (post-filter) for use by mixing this frame
		pEchoLeft[0] = iEchoSampleL;
		pEchoRight[0] = iEchoSampleR;

		if (WriteEcho)
		{
			// apply feedback to echo sample
			iEchoSampleL *= iEchoFeedback;
			iEchoSampleR *= iEchoFeedback;
			iEchoSampleL >>= 7;
			iEchoSampleR >>= 7;

			// add echo (1.15.0)
			iEchoSampleL += iSampleL;
			iEchoSampleR += iSampleR;

			// write sample to echo buffer (1.15.0)
			#if SNESTICLE_ROMLAB
            g_RomLabDspEchoSaturations += (iEchoSampleL > 32767 || iEchoSampleL < -32768);
            g_RomLabDspEchoSaturations += (iEchoSampleR > 32767 || iEchoSampleR < -32768);
#endif
            pEchoBuf[uEchoAddr+0] = (Int16)(SNSpcDspClamp16(iEchoSampleL) & ~1);
            pEchoBuf[uEchoAddr+1] = (Int16)(SNSpcDspClamp16(iEchoSampleR) & ~1);

		}

		// wrap echo address
		uEchoAddr+=2;
		if (uEchoAddr >= uEchoSize) uEchoAddr = 0;

		pEchoLeft++;
		pEchoRight++;
		nSamples--;
	}

	if (FIRMMI)
	{
		// Restore the exact doubled history layout used by the scalar
		// path, including later one-tap blocks and register changes.
		for (int ch = 0; ch < 2; ++ch)
		{
			memcpy(pFilter[ch].Line, history[ch], sizeof(history[ch]));
			memcpy(pFilter[ch].Line + 8, history[ch], sizeof(history[ch]));
		}
	}
	pFilter[0].iPos = iFilterPos;
	pFilter[1].iPos = iFilterPos;
	return uEchoAddr;
}

/* Select once per block. Always advance the full FIR history even when the
   other seven taps are zero: a later DSP register write can enable them. */
template<bool WriteEcho>
static Int32 _FilterEchoStereo(SNSpcEchoSampleT *pEchoLeft, SNSpcEchoSampleT *pEchoRight, Int32 nSamples, Int32 iEchoFeedback, Int16 *pEchoBuf, Uint32 uEchoAddr, Uint32 uEchoSize, const Int16 *pCoeff, SNSpcFIRFilterT *pFilter)
{
	if (!(pCoeff[1] | pCoeff[2] | pCoeff[3] | pCoeff[4] | pCoeff[5] | pCoeff[6] | pCoeff[7]))
		return _FilterEchoStereoImpl<false, WriteEcho>(pEchoLeft, pEchoRight, nSamples, iEchoFeedback, pEchoBuf, uEchoAddr, uEchoSize, pCoeff, pFilter);
#if SNSPCDSP_MMI_FIR_ACTIVE
	// Avoid assuming a doubled history is consistent if an old state
	// or malformed input did not maintain its invariant.
	if (nSamples >= 16 &&
	    memcmp(pFilter[0].Line, pFilter[0].Line + 8, 16) == 0 &&
	    memcmp(pFilter[1].Line, pFilter[1].Line + 8, 16) == 0)
		return _FilterEchoStereoImpl<true, WriteEcho, true>(pEchoLeft, pEchoRight,
			nSamples, iEchoFeedback, pEchoBuf, uEchoAddr, uEchoSize, pCoeff, pFilter);
#endif
	return _FilterEchoStereoImpl<true, WriteEcho>(pEchoLeft, pEchoRight, nSamples, iEchoFeedback, pEchoBuf, uEchoAddr, uEchoSize, pCoeff, pFilter);
}

struct SNSpcDspDataT
{
	/* Gaussian interpolation happens while walking the BRR block, so the hot
	   scratchpad keeps one final sample per output point instead of a linear
	   pair plus a separate fraction array. */
	Int16 iSampleData[SNSPCDSP_BUFFERSIZE] _ALIGN(16);
	Uint8 EnvData[SNSPCDSP_BUFFERSIZE] _ALIGN(16);

	SNSpcMixSampleT  Main[2][SNSPCDSP_BUFFERSIZE] _ALIGN(16);
	SNSpcEchoSampleT Echo[2][SNSPCDSP_BUFFERSIZE] _ALIGN(16);
};

#if CODE_PLATFORM == CODE_PS2
typedef char SNSpcScratchLookupLayoutCheck[
	(sizeof(SNSpcDspDataT) <= PS2MEM_SNES_LOOKUP_OFFSET) ? 1 : -1];
#endif

// filter echo buffer into echo memory

void SNSpcDspMixFull::FilterEcho(Int16 *pLeftEcho, Int16 *pRightEcho, Int32 nSamples, Int32 nSampleRate, Bool bWriteEcho)
{
	Int16 *pEchoBuf;
	Uint32 uEchoAddr;
	Uint32 uEchoSize;
	Int16	FilterCoeff[8];

	// Private echo buffer until SPC/DSP sample scheduling shares physical ARAM.
	pEchoBuf = m_EchoBuffer;

	uEchoAddr = m_Echo.uEchoAddr;

	// calculate echo buffer size based on sample rate
	uEchoSize = (m_pDsp->GetReg(SNSPCDSP_REG_EDL)&0xF) * 512 * 2;
	uEchoSize = uEchoSize * nSampleRate / SNSPCDSP_SAMPLERATE;
	if (uEchoSize > SNSPCDSP_ECHOBUFFER_SIZE) uEchoSize = SNSPCDSP_ECHOBUFFER_SIZE;

	// set filter coefficients
	FilterCoeff[0] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR0);
	FilterCoeff[1] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR1);
	FilterCoeff[2] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR2);
	FilterCoeff[3] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR3);
	FilterCoeff[4] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR4);
	FilterCoeff[5] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR5);
	FilterCoeff[6] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR6);
	FilterCoeff[7] = (Int8)m_pDsp->GetReg(SNSPCDSP_REG_ECHOFIR7);

	// fix echo address
	if (uEchoAddr >= uEchoSize)
	{
		if (uEchoSize > 0) uEchoAddr %= uEchoSize;
		else uEchoAddr=0;
	}

	PROF_ENTER("SNSpcDspFilterEchoStereo");
	// filter echo (left)
	if (bWriteEcho)
		m_Echo.uEchoAddr = _FilterEchoStereo<true>(pLeftEcho, pRightEcho, nSamples,
		(Int8)m_pDsp->GetReg(SNSPCDSP_REG_EFB), pEchoBuf, uEchoAddr, uEchoSize, FilterCoeff, m_Echo.Filter);
	else
		m_Echo.uEchoAddr = _FilterEchoStereo<false>(pLeftEcho, pRightEcho, nSamples,
		(Int8)m_pDsp->GetReg(SNSPCDSP_REG_EFB), pEchoBuf, uEchoAddr, uEchoSize, FilterCoeff, m_Echo.Filter);

	PROF_LEAVE("SNSpcDspFilterEchoStereo");
}

void SNSpcDspMixFull::Mix(CMixBuffer *pMixBuf)
{
	static Int16 OutLeftData[SNSPCDSP_BUFFERSIZE] _ALIGN(16);
	static Int16 OutRightData[SNSPCDSP_BUFFERSIZE] _ALIGN(16);
#if !SNSPCDSP_INFOSCRATCHPAD
	SNSpcDspDataT Data;
#endif
	SNSpcDspDataT *pData;
	Int32 nTotalSamples, nSamples;
	Uint32 nSampleRate, nSampleChannels, nSampleBits;
	Uint32 uCycle=0;
    Uint32 producedSamples=0;
	Uint32 uCyclesPerSample;
	Int32 nSamplesPerUpdate;

#if SNSPCDSP_INFOSCRATCHPAD
	pData = (SNSpcDspDataT *)PS2MEM_SCRATCHPAD;
#else
	pData = (SNSpcDspDataT *)&Data;
#endif

#if CODE_PLATFORM == CODE_PS2
	if (sizeof(SNSpcDspDataT) > 16384)
	{
		printf("%d\n",sizeof(SNSpcDspDataT));
		return;
	}
#endif

	if (!pMixBuf)
	{
		return;
	}

	pMixBuf->GetFormat(&nSampleRate, &nSampleBits, &nSampleChannels);
	if (nSampleBits!=16) return;

	// get number of samples needed to mix
	nTotalSamples = pMixBuf->GetOutputSamples();
#if SNDBG_LOG
	g_DbgAudioMixCalls++;
	if (nTotalSamples <= 0)
	{
		g_DbgAudioZeroMixes++;
		SnesDbgRequestCapture(SNDBG_CAPTURE_AUDIO);
	}
	else
	{
		Uint32 uSamples = (Uint32)nTotalSamples;
		g_DbgAudioSamples += uSamples;
		if (uSamples < g_DbgAudioMinSamples) g_DbgAudioMinSamples = uSamples;
		if (uSamples > g_DbgAudioMaxSamples) g_DbgAudioMaxSamples = uSamples;
	}
#endif

	// build envelope lookup tables based on sample rate
	if (nSampleRate!=m_nSampleRate)
	{
		BuildLookupTables(nSampleRate);
		m_nSampleRate = nSampleRate;
	}

	// calculate number of cycles per sample
	uCyclesPerSample  = 32 * SNSPC_CYCLE;
	nSamplesPerUpdate = SNSPCDSP_MAXSAMPLES;

	// mix in chunks of <SNSPCDSP_MAXSAMPLES size for cache coherency
	while (nTotalSamples > 0)
	{
		Int32 iChannel;
		Uint8 uEchoEnable;
		Uint8 uFlags, uNoiseEnable;

		// dequeue write queue up to current cycle time
		m_pDsp->Sync(uCycle);

		// get echo enable bits
		uEchoEnable = m_pDsp->GetReg(SNSPCDSP_REG_EON);
		uFlags = m_pDsp->GetReg(SNSPCDSP_REG_FLG);
		uNoiseEnable = m_pDsp->GetReg(SNSPCDSP_REG_NOV);
		if (uFlags & 0x20) uEchoEnable=0;

		// dont update more than samples-per-update at a time
		nSamples = nTotalSamples;
		if (nSamples > nSamplesPerUpdate) nSamples = nSamplesPerUpdate;

        // Register writes must not wait for a 68-sample mixer chunk.
        // Sync uses strict 'cycle > writeCycle'; mix only up to the first
        // output sample strictly after the next timestamp. Native rate
        // stays on the inexpensive integer path.
        Uint32 nextCycle;
        if (m_pDsp->NextWriteCycle(nextCycle))
        {
            Uint32 nextSample;
            if (nSampleRate == SNSPCDSP_SAMPLERATE)
                nextSample = nextCycle / uCyclesPerSample + 1;
            else
                nextSample = (Uint32)((((Uint64)nextCycle + 1) * nSampleRate +
                    (Uint64)uCyclesPerSample * SNSPCDSP_SAMPLERATE - 1) /
                    ((Uint64)uCyclesPerSample * SNSPCDSP_SAMPLERATE));
            if (nextSample > producedSamples &&
                nextSample - producedSamples < (Uint32)nSamples)
            {
                nSamples = (Int32)(nextSample - producedSamples);
#if SNESTICLE_ROMLAB
                ++g_RomLabDspWriteSplits;
#endif
            }
        }


		// clear main and echo buffers
		_SNSpcDspMemset64((Uint64 *)pData->Main[0], (sizeof(Int32) * nSamples+7) / 8);
		_SNSpcDspMemset64((Uint64 *)pData->Main[1], (sizeof(Int32) * nSamples+7) / 8);
		_SNSpcDspMemset64((Uint64 *)pData->Echo[0], (sizeof(SNSpcEchoSampleT) * nSamples+7) / 8);
		_SNSpcDspMemset64((Uint64 *)pData->Echo[1], (sizeof(SNSpcEchoSampleT) * nSamples+7) / 8);

		// output niose
		if (uNoiseEnable)
		{
			PROF_ENTER("SNSpcDspOutputNoise");
			OutputNoise(m_iNoiseSample, nSamples, nSampleRate);
			PROF_LEAVE("SNSpcDspOutputNoise");
		}

        /* FLG.6 mutes only the final DAC output. Voices, envelopes,
           pitch modulation and echo RAM must continue advancing. */
        {
			/* DSP writes were synchronized above and registers stay stable for
			   this block. PMON bit 0 is ignored; only a following modulated voice
			   consumes the full preceding voice-output buffer. */
			const Uint32 uPitchModMask =
				m_pDsp->GetReg(SNSPCDSP_REG_PMON) & 0xFEu;

			for (iChannel=0; iChannel < SNSPCDSP_CHANNEL_NUM; iChannel++)
			{
				Bool bVoiceOutputReady = FALSE;
				const Bool bNextUsesPitchMod =
					(uPitchModMask & (2u << iChannel)) != 0;
				#if CODE_DEBUG
				if (_ChMask & (1<<iChannel))
				#endif

				// calculate envelope values for channel
				if (OutputEnvelope(iChannel, pData->EnvData, nSamples))
				{
					Int32 nActive;
					Int16 *pSampleData;
					const Int16 *pPitchMod = NULL;

					pSampleData = pData->iSampleData;

					/* PMON bit 0 is ignored by hardware. For voices 1-7, the
					   previous voice output already lives in VoiceOutput. */
					if (uPitchModMask & (1u << iChannel))
						pPitchMod = m_iVoiceOutput;

					nActive = OutputSample(iChannel, pSampleData,
						nSamples, nSampleRate, pPitchMod);

					if (nActive)
                    {
                        if (nActive < nSamples)
                            memset(pData->EnvData + nActive, 0, nSamples - nActive);
						const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);

						// is noise enabled for this channel?
						if (uNoiseEnable & (1<<iChannel))
						{
							// use pre-generated noise channel data instead of pcm data
							pSampleData = m_iNoiseSample;
						}

						/* OUTX observes the last sample of this block. Build all
						   samples only when the next voice uses PMON; main/echo
						   retain their separate, unchanged raw envelope math. */
						if (bNextUsesPitchMod)
						{
							_SNSpcDspBuildVoiceOutput(
								m_iVoiceOutput, pSampleData,
								pData->EnvData, nSamples);
							GetChannel(iChannel)->outx =
								(Uint8)(m_iVoiceOutput[nSamples - 1] >> 8);
						}
						else
						{
							GetChannel(iChannel)->outx = (Uint8)(
								SNSpcDspVoiceOutput(pSampleData[nSamples - 1],
									pData->EnvData[nSamples - 1]) >> 8);
						}
						bVoiceOutputReady = TRUE;

						// mix channel into main and echo buffers
						PROF_ENTER("SNSpcDspMixStereo");
						if (!pRegs->vol_l && !pRegs->vol_r)
						{
							/* Voice state/PMON/OUTX above still ran. Both accumulators
							   receive exactly zero, including echo. */
						} else if ( uEchoEnable & (1<<iChannel) )
						{
							_MixChannelEcho(
								pData->Main[0], pData->Main[1],
								pData->Echo[0], pData->Echo[1],
								pSampleData, pData->EnvData, nSamples,
								pRegs->vol_l, pRegs->vol_r
								);
						} else
						{
							_MixChannel(
								pData->Main[0], pData->Main[1],
								pSampleData, pData->EnvData, nSamples,
								pRegs->vol_l, pRegs->vol_r
								);
						}
						PROF_LEAVE("SNSpcDspMixStereo");
					}
				}

				/* A silent/ended voice modulates the next voice with zero, not
				   stale output from the previous channel. */
				if (bNextUsesPitchMod && !bVoiceOutputReady)
					_SNSpcDspMemset64((Uint64 *)m_iVoiceOutput,
						(sizeof(Int16) * nSamples + 7) / 8);
			}

			// FLG.5 gates writes, not echo reads, FIR or the address counter.
			FilterEcho(pData->Echo[0], pData->Echo[1], nSamples, nSampleRate,
				(uFlags & 0x20) == 0);
		}

        // FLG.6 gates the DAC, not voice/echo state. Those paths have
        // already advanced above; computing a muted output is redundant.
        // There is likewise no need for the right DAC in mono mode.
        PROF_ENTER("SNSpcDspMixEcho");
        if (uFlags & 0x40)
        {
            memset(OutLeftData, 0, sizeof(Int16) * nSamples);
            if (nSampleChannels == 2)
                memset(OutRightData, 0, sizeof(Int16) * nSamples);
        }
        else
        {
            _MixEchoSpan(OutLeftData, pData->Main[0], pData->Echo[0], nSamples,
                (Int8)m_pDsp->GetReg(SNSPCDSP_REG_MVOLL),
                (Int8)m_pDsp->GetReg(SNSPCDSP_REG_EVOLL));
            if (nSampleChannels == 2)
                _MixEchoSpan(OutRightData, pData->Main[1], pData->Echo[1], nSamples,
                    (Int8)m_pDsp->GetReg(SNSPCDSP_REG_MVOLR),
                    (Int8)m_pDsp->GetReg(SNSPCDSP_REG_EVOLR));
        }
        PROF_LEAVE("SNSpcDspMixEcho");

		// output buffer to sound hardware
		if (nSampleChannels == 2)
			pMixBuf->OutputSamplesStereo(OutLeftData, OutRightData, nSamples);
		else
			pMixBuf->OutputSamplesMono(OutLeftData, nSamples);

		// decrement total sample count
		nTotalSamples -= nSamples;

		// increment cycle count
		producedSamples += nSamples;
        uCycle = nSampleRate == SNSPCDSP_SAMPLERATE
            ? producedSamples * uCyclesPerSample
            : (Uint32)((Uint64)producedSamples * uCyclesPerSample *
                        SNSPCDSP_SAMPLERATE / nSampleRate);
	}

	// flush sample data to output
	pMixBuf->Flush();
}

// silent (deterministic) mixer

void SNSpcDspMixSilent::FetchBlock(Int32 iChannel)
{
	SNSpcChannelT *pChannel = GetChannel(iChannel);

	// decode next block
	if (pChannel->HasBlock())
	{
		Uint8 uFlags = 0;

		uFlags = m_pDsp->ReadSampleByte(pChannel->uBlockAddr);
		pChannel->SetBlockAddress((Uint16)(pChannel->uBlockAddr + 9));

		// end of sample reached?
		if (uFlags&1)
		{
			const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);

			// set ENDX
			pChannel->endx = TRUE;
			if (uFlags & 2 )
			{
				// do looping here?
				pChannel->SetBlockAddress(m_pDsp->GetSampleDir(pRegs->srcn, 2));
			} else
			{
				pChannel->BeginDecodedTail();
			}
		}

	}
}

Int32 SNSpcDspMixSilent::OutputSample(Int32 iChannel, Int32 nSamples, Int32 nSampleRate)
{
	SNSpcChannelT *pChannel = GetChannel(iChannel);
	const SNSpcVoiceRegsT *pRegs = m_pDsp->GetVoiceRegs(iChannel);
	Int32 iPhase;
	Int32 iPhaseInc;
	Uint32 uPitch;

	if (!pChannel->HasPlayback())
	{
		pChannel->uOldBlockAddr = pChannel->uBlockAddr;
		// silent sample data
		return 0;
	}

	PROF_ENTER("SNSpcDspOutputSampleSilent");

	// get pitch
	uPitch = pRegs->pitch_lo | (pRegs->pitch_hi<<8);
	uPitch&= 0x3FFF;

	iPhase = pChannel->iPhase;

	// output at correct pitch based on sample rate
	iPhaseInc = uPitch * SNSPCDSP_SAMPLERATE / nSampleRate;
	iPhaseInc <<= 4;

	while (nSamples > 0)
	{
		if (iPhase >= (14 << 16))
		{
			// fetch next block only after the decoded final block has played
            if (!pChannel->HasBlock()) {
                pChannel->EndBlock();
                break;
            }
            FetchBlock(iChannel);
			iPhase -= (16<<16);
		}

		// next sample
		iPhase+= iPhaseInc;

		nSamples--;
	}

	// voice ended?
	if (!pChannel->HasPlayback())
	{
		pChannel->eEnvState = SNSPCDSP_ENVSTATE_SILENCE;
		pChannel->endx = TRUE;      // this is what we came here for
	}

	// set outx to be envx for now
	pChannel->outx = pChannel->envx;

	pChannel->uOldBlockAddr = pChannel->uBlockAddr;
	pChannel->iPhase = iPhase;
	PROF_LEAVE("SNSpcDspOutputSampleSilent");
	return 1;
}

void SNSpcDspMixSilent::Mix(CMixBuffer *pMixBuf)
{
	Int32 nTotalSamples;
	Uint32 nSampleRate, nSampleChannels, nSampleBits;
	(void)nSampleChannels;
	(void)nSampleBits;
	Uint8 Envelope[SNSPCDSP_SAMPLERATE / 60];
	Int32 iChannel;

	nSampleRate = SNSPCDSP_SAMPLERATE;
	nSampleBits = 16;
	nSampleChannels = 0;
	nTotalSamples = SNSPCDSP_SAMPLERATE / 60;

	// build envelope lookup tables based on sample rate
	if (nSampleRate!=m_nSampleRate)
	{
		BuildLookupTables(nSampleRate);
		m_nSampleRate = nSampleRate;
	}

    /* Even with DAC mute enabled, the voice timeline keeps running. */
    {
		for (iChannel=0; iChannel < SNSPCDSP_CHANNEL_NUM; iChannel++)
		{
			// calculate envelope values for channel
			if (OutputEnvelope(iChannel, Envelope, nTotalSamples))
			{
					// output sample data
				OutputSample(iChannel, nTotalSamples, nSampleRate);
			}
		}
	}
}
