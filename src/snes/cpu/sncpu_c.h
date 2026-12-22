/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the sncpu c interface for SNES CPU emulation.
 */

#ifndef _SNCPU_C_H
#define _SNCPU_C_H

#include "sncpu.h"

Int32 SNCPUExecute_C(SNCpuT *pCpu);

/* Ordinary-cartridge 16-bit trapped bus operations. The R5900 plain core
   spills/restores its live state once, but both byte transactions retain
   independent timings, open bus and map lookup. Write returns the high byte. */
Uint32 SNCPURead16PlainTimed(SNCpuT *pCpu, Uint32 Addr);
Uint32 SNCPUWrite16PlainTimed(SNCpuT *pCpu, Uint32 Addr, Uint32 Data);
Uint32 SNCPURead16HostTimed(SNCpuT *pCpu, Uint32 Addr);
Uint32 SNCPUWrite16HostTimed(SNCpuT *pCpu, Uint32 Addr, Uint32 Data);
#if SNDBG_LOG
extern Uint32 g_SNCPUPlainWordReads, g_SNCPUPlainWordWrites;
#endif
#if SNESTICLE_ROMLAB
extern Bool g_RomLabPlainWords;
extern Uint64 g_RomLabPlainWordReads, g_RomLabPlainWordWrites;
#endif


/* Enable SA-1-only 65C816 timing quirks for one independent C-interpreter
   context. This deliberately lives outside SNCpuT so the PS2 R5900 assembly
   layout and the main S-CPU backend remain unchanged. */
void SNCPUSetSA1TimingCPU(SNCpuT *pCpu);

/* Shared with the PS2 interpreter so decimal mode has exactly the same
   behavior for valid and invalid BCD digits in both execution cores. */
Uint32 _SNCpuDecimalADC8(Uint32 uCarry, Uint32 uTarget, Uint32 uSrc);
Uint32 _SNCpuDecimalADC16(Uint32 uCarry, Uint32 uTarget, Uint32 uSrc);
Uint32 _SNCpuDecimalSBC8(Uint32 uCarry, Uint32 uTarget, Uint32 uSrc);
Uint32 _SNCpuDecimalSBC16(Uint32 uCarry, Uint32 uTarget, Uint32 uSrc);

#endif
