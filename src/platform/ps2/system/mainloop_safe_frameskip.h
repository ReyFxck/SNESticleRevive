/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the mainloop safe frameskip interface for the PlayStation 2 application runtime.
 */

#pragma once

#include "types.h"

#ifndef SNESTICLE_MAX_CATCHUP_FRAMES
#define SNESTICLE_MAX_CATCHUP_FRAMES 3
#endif

/* Host-only recovery scheduler.  It observes completed GS flips and requests
   hidden catch-up frames after missed VBlanks.  The caller executes those
   complete emulated frames with a null render surface, then renders one visible
   frame before the next flip.  Unlike presenting the old texture for another
   VBlank, hidden frames do not wait for the GS, so emulated time can catch up. */
class MainLoopSafeFrameskipScheduler
{
public:
	MainLoopSafeFrameskipScheduler()
	{
		Reset();
	}

	void Reset()
	{
		m_bWasGameplay = FALSE;
		m_uPendingCatchup = 0;
		m_uLastFlip = 0;
		m_uLastSourceFrame = 0;
		m_uPeriod = 0;
		m_uHostPeriod = 0;
		m_uSampleCount = 0;
		m_uSamplePos = 0;
		m_uSamples[0] = m_uSamples[1] = m_uSamples[2] = 0;
	}

	// Seed from the configured video mode; a slow first gameplay frame
	// must not teach the scheduler that two VBlanks are one period.
	void SetHostPeriod(Uint32 period)
	{
		if (!period || period == m_uHostPeriod) return;
		Reset();
		m_uHostPeriod = m_uPeriod = period;
		m_uSamples[0] = m_uSamples[1] = m_uSamples[2] = period;
		m_uSampleCount = 3;
	}

	void CancelRecovery()
	{
		m_uPendingCatchup = 0;
	}

	Uint32 TakeCatchupFrames()
	{
		Uint32 uFrames = m_uPendingCatchup;
		m_uPendingCatchup = 0;
		return uFrames;
	}

	void AfterFlip(Uint32 uNow, Bool bGameplay, Uint32 uSourceFrame)
	{
		if (m_uLastFlip != 0)
		{
			Uint32 uDelta = uNow - m_uLastFlip;
			if (uDelta != 0)
			{
				Bool bDiscontinuity =
					(m_uPeriod != 0 &&
					 (Uint64)uDelta > (Uint64)m_uPeriod * 4u)
					? TRUE : FALSE;

				if (bDiscontinuity)
				{
					CancelRecovery();
				}
				else
				{
					Learn(uDelta, bGameplay);

				const Uint32 uSourceFrames = uSourceFrame - m_uLastSourceFrame;
				if (bGameplay && m_bWasGameplay && uSourceFrames != 0 &&
					    m_uSampleCount >= 3u && m_uPeriod != 0 &&
					    (Uint64)uDelta * 2u >
					    (Uint64)m_uPeriod * 3u)
					{
					/* Count the frames already run between these flips,
					   including hidden frames. Charging them again makes a
					   sustained slow scene request larger and larger batches. */
						Uint32 uPeriods = (uDelta + m_uPeriod / 2u) / m_uPeriod;
					Uint32 uCatchup = uPeriods > uSourceFrames ?
					                  uPeriods - uSourceFrames : 0u;
						if (uCatchup > SNESTICLE_MAX_CATCHUP_FRAMES)
							uCatchup = SNESTICLE_MAX_CATCHUP_FRAMES;
						m_uPendingCatchup = uCatchup;
					}
				else if (bGameplay)
					{
						m_uPendingCatchup = 0;
					}
				}
			}
		}

		m_uLastFlip = uNow;
		m_uLastSourceFrame = uSourceFrame;
		m_bWasGameplay = bGameplay;
		if (!bGameplay)
			CancelRecovery();
	}

	Uint32 GetPeriod() const { return m_uPeriod; }

private:
	static Uint32 Median3(Uint32 a, Uint32 b, Uint32 c)
	{
		if (a > b) { Uint32 x = a; a = b; b = x; }
		if (b > c) { Uint32 x = b; b = c; c = x; }
		if (a > b) { Uint32 x = a; a = b; b = x; }
		return b;
	}

	void Learn(Uint32 uDelta, Bool bGameplay)
	{
		if (m_uPeriod != 0)
		{
			if (bGameplay)
			{
				/* Gameplay refines only healthy single-VBlank samples. */
				if ((Uint64)uDelta * 4u < (Uint64)m_uPeriod * 3u ||
				    (Uint64)uDelta * 4u > (Uint64)m_uPeriod * 5u)
					return;
			}
			else
			{
				/* Menus may follow PAL/NTSC drift but not half/double noise. */
				if ((Uint64)uDelta * 3u < (Uint64)m_uPeriod * 2u ||
				    (Uint64)uDelta * 2u > (Uint64)m_uPeriod * 3u)
					return;
			}
		}

		m_uSamples[m_uSamplePos] = uDelta;
		m_uSamplePos = (m_uSamplePos + 1u) % 3u;
		if (m_uSampleCount < 3u)
			m_uSampleCount++;

		if (m_uSampleCount == 1u)
			m_uPeriod = m_uSamples[0];
		else if (m_uSampleCount == 2u)
			m_uPeriod = (Uint32)(((Uint64)m_uSamples[0] +
			                            (Uint64)m_uSamples[1]) / 2u);
		else
			m_uPeriod = Median3(m_uSamples[0], m_uSamples[1],
			                    m_uSamples[2]);
	}

	Bool m_bWasGameplay;
	Uint32 m_uPendingCatchup;
	Uint32 m_uLastFlip;
	Uint32 m_uLastSourceFrame;
	Uint32 m_uPeriod;
	Uint32 m_uHostPeriod;
	Uint32 m_uSamples[3];
	Uint32 m_uSampleCount;
	Uint32 m_uSamplePos;
};

Uint32 MainLoopSafeFrameskipTake(Bool bAllowed);
void MainLoopSafeFrameskipAfterFlip(void);
Bool MainLoopSafeFrameskipIsEnabled(void);
void MainLoopSafeFrameskipSetEnabled(Bool bEnabled);
