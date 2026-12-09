/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the audmixbuffer interface for shared rendering and audio buffers.
 */

#ifndef _AUDMIXBUFFER_H
#define _AUDMIXBUFFER_H

#include "mixbuffer.h"

#define AUDMIXBUFFER_MAXENQUEUE (800*5)

class AudMixBuffer : public CMixBuffer
{
    Int16   m_OutData[2][AUDMIXBUFFER_MAXENQUEUE + 32] _ALIGN(16);
    Int32   m_nOutSamples;

    Int32   m_iPrevSample[2];
    Int16   m_ResamplePending[2][4];
    Int32   m_nResamplePending;
    Uint32  m_uSampleRate;
    Uint32  m_uFrameRate;
    Bool    m_bAsync;
    Uint32  m_uFrameSamplePhase;
    Int32   m_nOutputClockPhase;
    Int32   m_nOutputClockFrames, m_nOutputClockPpm;
    Bool    m_bOutputClockCorrection;

	Uint32	m_uLastOutput;

    Int32   ConvertSamples2to3(Int16 *pOut, Int16 *pIn, Int32 nSamples,
                              Int32 *pPrevSample, Int16 *pPending,
                              Int32 *pPendingCount);
    Int32   ConvertSamplesStereo_32000(Int16 *pLeftSamples, Int16 *pRightSamples, Int16 *pOutLeft, Int16 *pOutRight, Int32 nInSamples);

public:
    AudMixBuffer(Uint32 uSampleRate = 48000, Bool bAsync = FALSE);

    void SetSampleRate(Uint32 uSampleRate)
    {
        if (m_uSampleRate != uSampleRate)
            Reset();
        m_uSampleRate = uSampleRate;
        m_uFrameSamplePhase = 0;
    }
    void SetFrameRate(Uint32 uFrameRate)
    {
        if (uFrameRate == 0)
            uFrameRate = 60;
        if (m_uFrameRate != uFrameRate)
        {
            m_uFrameRate = uFrameRate;
            m_uFrameSamplePhase = 0;
        }
    }
    // Output transport only; never changes the source sample schedule.
    void SetOutputClockCorrection(Bool enabled)
    {
        if (m_bOutputClockCorrection != enabled) m_nOutputClockPhase = 0;
        m_bOutputClockCorrection = enabled;
    }
    Int32 GetOutputClockFrames() const { return m_nOutputClockFrames; }
    Int32 GetOutputClockPpm() const { return m_nOutputClockPpm; }
    Uint32 GetFrameRate() const { return m_uFrameRate; }
	Uint32 GetLastOutput() {return m_uLastOutput;}
    void Reset();

    virtual void GetFormat(Uint32 *puSampleRate, Uint32 *pnSampleBits, Uint32 *pnChannels);
    virtual Int32 GetOutputSamples();
    virtual void OutputSamplesStereo(Int16 *pLeftSamples, Int16 *pRightSamples, Int32 nSamples);
    virtual void OutputSamplesMono(Int16 *pSamples, Int32 nSamples);
    virtual void Flush();
    virtual void ServicePending();
};

/* Game (emulator) audio volume: 0..100, where 100 = the build's base gain.
   Shared by SNES and NES (single _AudMix).  Exposed for the Video Config. */
#ifdef __cplusplus
extern "C" {
#endif
void AudMixGameSetVolume(int vol);
int  AudMixGameGetVolume(void);
#ifdef __cplusplus
}
#endif

#endif
