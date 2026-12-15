/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises safe frameskip test behavior in the pputest regression suite.
 */

#include <cstdio>

#include "types.h"
#include "mainloop_safe_frameskip.h"

static int g_Failures;

static void Check(const char *pName, int nGot, int nExpected)
{
	if (nGot != nExpected)
	{
		std::printf("FAIL %s: %d != %d\n", pName, nGot, nExpected);
		g_Failures++;
	}
}

int main()
{
	MainLoopSafeFrameskipScheduler scheduler;

	// Four menu flips calibrate a stable 1000-cycle host period.
	scheduler.AfterFlip(1000, FALSE, 0);
	scheduler.AfterFlip(2000, FALSE, 0);
	scheduler.AfterFlip(3000, FALSE, 0);
	scheduler.AfterFlip(4000, FALSE, 0);
	Check("calibrated period", scheduler.GetPeriod(), 1000);

	// The first gameplay flip establishes continuity.
	scheduler.AfterFlip(5000, TRUE, 1);
	Check("healthy frame needs no catchup", scheduler.TakeCatchupFrames(), 0);
	scheduler.AfterFlip(7000, TRUE, 2);
	Check("two VBlanks request one hidden frame",
	      scheduler.TakeCatchupFrames(), 1);
	scheduler.AfterFlip(9000, TRUE, 4);
	Check("a visible and hidden frame cover two VBlanks",
	      scheduler.TakeCatchupFrames(), 0);
	scheduler.AfterFlip(12000, TRUE, 5);
	Check("three VBlanks request two hidden frames",
	      scheduler.TakeCatchupFrames(), 2);
	scheduler.AfterFlip(16000, TRUE, 8);
	Check("two hidden frames leave only one of four VBlanks uncovered",
	      scheduler.TakeCatchupFrames(), 1);

	// One healthy presentation immediately stops catch-up work.
	scheduler.AfterFlip(17000, TRUE, 10);
	Check("healthy cadence clears catchup", scheduler.TakeCatchupFrames(), 0);

	// A debugger/I/O-sized discontinuity is not treated as video debt.
	scheduler.AfterFlip(23000, TRUE, 11);
	Check("long discontinuity is ignored", scheduler.TakeCatchupFrames(), 0);

	scheduler.CancelRecovery();
	Check("cancel leaves renderer enabled", scheduler.TakeCatchupFrames(), 0);

	// Enabling recovery during a slow scene must not calibrate at half rate.
	scheduler.SetHostPeriod(1000);
	scheduler.AfterFlip(1000, TRUE, 1);
	scheduler.AfterFlip(3000, TRUE, 2);
	Check("known host period catches slow startup", scheduler.TakeCatchupFrames(), 1);
	scheduler.SetHostPeriod(1000);
	scheduler.AfterFlip(6000, TRUE, 4);
	Check("three VBlanks and two source frames leave one hidden frame",
	      scheduler.TakeCatchupFrames(), 1);
	scheduler.AfterFlip(10000, TRUE, 5);
	Check("four VBlanks with one source frame reach catchup cap",
	      scheduler.TakeCatchupFrames(), 3);
	scheduler.AfterFlip(12000, TRUE, 5);
	Check("a flip without source progress does not create debt",
	      scheduler.TakeCatchupFrames(), 0);
	scheduler.SetHostPeriod(1200);
	Check("mode change resets period", scheduler.GetPeriod(), 1200);
	scheduler.AfterFlip(13200, TRUE, 6);
	Check("mode change clears stale debt", scheduler.TakeCatchupFrames(), 0);

	std::printf(g_Failures ? "FAIL (%d)\n" : "PASS\n", g_Failures);
	return g_Failures ? 1 : 0;
}
