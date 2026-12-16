/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Ai, ChatGPT
 *
 * Description:
 *   Exercises CPU-to-SPC port publication ordering.
 */

#include <cstdio>
#include <initializer_list>

#include "types.h"
#include "snspcio.h"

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
	SNSpcIO io;

	io.Reset();
	Check("reset port 2", io.m_Regs.apu_w[2], 0);

    // CPU writes can be ahead of a partially executable SPC instruction.
    io.WriteCpuPort(20, 0, 2, 0x7F);
    Check("future write stays hidden", io.m_Regs.apu_w[2], 0);
    io.SyncCpuPorts(19);
    Check("before edge", io.m_Regs.apu_w[2], 0);
    io.SyncCpuPorts(20);
    Check("inclusive edge", io.m_Regs.apu_w[2], 0x7F);

    io.WriteCpuPort(41, 21, 2, 0x11);
    io.WriteCpuPort(42, 21, 2, 0x22);
    io.WriteCpuPort(43, 21, 3, 0x33);
    // Same-cycle repeated writes coalesce without overflowing the queue.
    for (unsigned i=0;i<1024;++i) io.WriteCpuPort(43,21,3,(Uint8)i);
    SNSpcPortStateT saved;
    io.SavePortState(&saved);
    Check("saved queue length",saved.count,3);
    Check("saved queue valid",SNSpcIO::ValidatePortState(&saved,21),TRUE);
    SNSpcIO resumed; resumed.Reset(); resumed.m_Regs=io.m_Regs;
    resumed.RestorePortState(&saved);
    for (SNSpcIO *p : {&io,&resumed}) {
        p->SyncCpuPorts(41);
        Check("first of two latch writes",p->m_Regs.apu_w[2],0x11);
        p->ClearCpuPorts(0x0c);
        Check("clear live latch",p->m_Regs.apu_w[2],0);
        p->SyncCpuPorts(42);
        Check("future write survived clear",p->m_Regs.apu_w[2],0x22);
        p->SyncCpuPorts(43);
        Check("same tick final write",p->m_Regs.apu_w[3],255);
    }
    saved.entries[0].uAddr=4;
    Check("reject invalid port state",SNSpcIO::ValidatePortState(&saved,21),FALSE);
    io.Reset();
    io.WriteCpuPort(0xfffffffeu,0xfffffff0u,0,0x10);
    io.WriteCpuPort(3,0xfffffff0u,1,0x20);
    io.SyncCpuPorts(0xfffffffdu);
    Check("wrap before first",io.m_Regs.apu_w[0],0);
    io.SyncCpuPorts(0xfffffffeu);
    Check("wrap first",io.m_Regs.apu_w[0],0x10);
    Check("wrap future hidden",io.m_Regs.apu_w[1],0);
    io.SyncCpuPorts(3);
    Check("wrap after rollover",io.m_Regs.apu_w[1],0x20);

	/* The high half of DSPADDR is readable as a mirror, but writes to
	   DSPDATA ($F3) must be suppressed when DSPADDR.7 is set. */
	Check("DSPADDR $00 writable", SNSpcIO::CanWriteDspPort(0x00), TRUE);
	Check("DSPADDR $7F writable", SNSpcIO::CanWriteDspPort(0x7F), TRUE);
	Check("DSPADDR $80 write ignored", SNSpcIO::CanWriteDspPort(0x80), FALSE);
	Check("DSPADDR $FF write ignored", SNSpcIO::CanWriteDspPort(0xFF), FALSE);

	std::printf(g_Failures ? "FAIL (%d)\n" : "PASS\n", g_Failures);
	return g_Failures ? 1 : 0;
}
