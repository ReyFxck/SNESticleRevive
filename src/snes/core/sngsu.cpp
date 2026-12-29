/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * GSU timing and bus reference contributed by @yan00png.
 *
 * Description:
 *   Implements sngsu behavior for the SNES emulation core.
 */

/*
 * sngsu.cpp - SuperFX / GSU core
 *
 * Clean-room a partir da documentacao publica (fullsnes/sneslab/nesdev).
 * Nenhum codigo de emulador foi copiado. GPLv3-or-later (veja LICENSE).
 *
 * Implementacao funcional do conjunto de opcodes, MMIO, code-cache,
 * prefetch de ROM, write buffer de RAM e PLOT/RPIX. O scheduler usa clocks
 * GSU em lotes por scanline; a sincronizacao fina com o S-CPU e a arbitragem
 * completa de barramento continuam como etapas posteriores.
 */

#include "types.h"
#include "sngsu.h"
#include "sngsuplanes.h"
#include "sngsustore.h"
#ifndef SNESTICLE_ROMLAB
#define SNESTICLE_ROMLAB 0
#endif
#ifndef SNGSU_PLOT_HOIST
#define SNGSU_PLOT_HOIST 1
#endif
#ifndef SNGSU_ADMISSION_PROOF
#define SNGSU_ADMISSION_PROOF 1
#endif
// Layout: one hot section for the per-slice path (interpreter loop,
// exact kernels, native dispatcher/executor) and one far cold section
// for admission/compilation/selftest/legacy Run. Section names sort so
// the hot cluster lands first among the orphan .text.* sections. This
// applies to the interpreter too: without it the ~27 KB hot cluster is
// interleaved with cold code and the duplicate StepOnce decoder.
#ifndef SNGSU_JIT_LAYOUT
#define SNGSU_JIT_LAYOUT 0
#endif
#if SNGSU_JIT_LAYOUT && defined(__GNUC__)
#define SNGSU_HOT_TEXT_N(group) __attribute__((section(".text.hot.sngsu" #group),hot))
#define SNGSU_COLD_TEXT __attribute__((section(".text.unlikely.sngsu"),cold,noinline))
#else
#define SNGSU_HOT_TEXT_N(group)
#define SNGSU_COLD_TEXT
#endif
#if SNGSU_JIT_ACTIVE
#include "sngsujit.h"
#ifndef SNGSU_JIT_SMALL_TABLES
#define SNGSU_JIT_SMALL_TABLES 0
#endif
#ifndef SNGSU_JIT_AGG
#define SNGSU_JIT_AGG 0
#endif
#ifndef SNGSU_JIT_AGG_MIN_COMPILE
#define SNGSU_JIT_AGG_MIN_COMPILE 7
#endif
#ifndef SNGSU_JIT_AGG_MIN_EXEC
#define SNGSU_JIT_AGG_MIN_EXEC 6
#endif
#ifndef SNGSU_JIT_AGG_PROBE_SHIFT
#define SNGSU_JIT_AGG_PROBE_SHIFT 6
#endif
#ifndef SNGSU_JIT_AGG_REPEAT_OVERSHOOT
#define SNGSU_JIT_AGG_REPEAT_OVERSHOOT 4096
#endif
#ifndef SNGSU_JIT_AGG_INLINE_EXEC
#define SNGSU_JIT_AGG_INLINE_EXEC 0
#endif
#ifndef SNGSU_JIT_AGG_UNHINT_SHORT
#define SNGSU_JIT_AGG_UNHINT_SHORT 1
#endif
#ifndef SNGSU_JIT_AGG_KERNEL_FIRST
#define SNGSU_JIT_AGG_KERNEL_FIRST 1
#endif
#ifndef SNGSU_JIT_AGG_GUARD_PARK
#define SNGSU_JIT_AGG_GUARD_PARK 1
#endif
#ifndef SNGSU_JIT_AGG_EXPENSIVE_SHORT
#define SNGSU_JIT_AGG_EXPENSIVE_SHORT 1
#endif
#ifndef SNGSU_JIT_AGG_FULL
#define SNGSU_JIT_AGG_FULL 0
#endif
#ifndef SNGSU_JIT_AGG_FULL_COOLDOWN
#define SNGSU_JIT_AGG_FULL_COOLDOWN 0
#endif
#ifndef SNGSU_JIT_AGG_FULL_PROTECT
#define SNGSU_JIT_AGG_FULL_PROTECT 0
#endif
#ifndef SNGSU_JIT_AGG_FULL_FASTNEG
#define SNGSU_JIT_AGG_FULL_FASTNEG 0
#endif
#ifndef SNGSU_JIT_AGG_FULL_WARM
#define SNGSU_JIT_AGG_FULL_WARM 0
#endif
#ifndef SNGSU_JIT_AGG_FULL_SAMPLE
#define SNGSU_JIT_AGG_FULL_SAMPLE 0
#endif
#ifndef SNGSU_JIT_FULL
#define SNGSU_JIT_FULL 0
#endif
// Small-table round: hint/cooldown/hotness were direct-indexed by the
// 16-bit guest PC (256+64+64 KiB of mostly-cold BSS). Hashing the PC
// into 8K slots keeps the touched lines resident; collisions only
// lose a hint (the hot path re-checks the entry PC) or share a
// cooldown/hotness counter, never guest state.
#if SNGSU_JIT_SMALL_TABLES
enum { JitHintEntries=8192, JitAltEntries=1024, JitPcEntries=8192 };
static inline unsigned JitPcSlot(Uint16 pc) {
    return ((Uint32)pc*2654435761u>>19)&(JitPcEntries-1);
}
#else
enum { JitHintEntries=65536, JitAltEntries=4096, JitPcEntries=65536 };
static inline unsigned JitPcSlot(Uint16 pc) { return pc; }
#endif
// Packed hot-site token: 13-bit slot+1, 8-bit opcode, 8-bit budget,
// and three readiness bits. Interpreter can reject unsuitable exits
// before returning to the native dispatcher.
static Uint32 jitHint[JitHintEntries];
static inline bool JitHintMatches(Uint32 h,Uint8 op,Int32 remaining) {
    return remaining>0 && h && ((h>>13)&255)==op &&
        (SNGSU_JIT_AGG || ((h>>21)&255)<=(Uint32)remaining);
}
#if SNGSU_JIT_WIDE
// An alternate leaf is useful when a smaller scheduler budget cannot
// enter the last successful translation. Keep the second level bounded
// (32 KiB), and never consult it on a direct primary hit or cold PC.
struct JitAlternate { Uint32 pc, token; };
static JitAlternate jitAlternate[JitAltEntries];
#endif
static inline Uint32 LookupJitHint(Uint16 pc, Uint8 op, Int32 remaining)
{
    const Uint32 primary=jitHint[JitPcSlot(pc)];
    if(JitHintMatches(primary,op,remaining))return primary;
#if SNGSU_JIT_WIDE
    if(primary) {
        const JitAlternate &alt=jitAlternate[pc&(JitAltEntries-1)];
        if(alt.pc==pc && JitHintMatches(alt.token,op,remaining))return alt.token;
    }
#endif
    return 0;
}
static inline void RememberJitHint(Uint16 pc,Uint32 token,bool preferOld=false)
{
#if SNGSU_JIT_WIDE
    const Uint32 old=jitHint[JitPcSlot(pc)];
    if(old && old!=token) {
        if(preferOld) {jitAlternate[pc&(JitAltEntries-1)]={pc,token};return;}
        jitAlternate[pc&(JitAltEntries-1)]={pc,old};
    }
#endif
    jitHint[JitPcSlot(pc)]=token;
}
static Uint8 jitCooldown[JitPcEntries];
// Saturating per-PC branch-target hotness. Only a demonstrably hot PC may
// use the smaller admission gates (probe budget / minimum leaf size);
// cold PCs keep the conservative gates that measured better before.
static Uint8 jitBranchHot[JitPcEntries];
static Uint8 jitSelfState;
// A cached-byte proof is tied to the current chip instance and its
// actual instruction-cache contents, not the scheduler's slice length.
// Every cache mutation, CBR relocation and Reset invalidates the proof.
// Uncached program bytes (including writable cartridge RAM) still compare
// their contents on every native entry.
static Uint32 jitValidationEpoch;
static const SNGSU *jitValidationOwner;
static bool jitValidationActive;
#if SNGSU_JIT_WIDE
static bool jitBranchAdmission;
#endif
// Token already resolved by Step at a flow boundary; RunActiveCycles
// consumes it instead of repeating the hint-table lookup.
static Uint32 jitPendingToken;
// Cold-admission bookkeeping is sampled: paying hint+hotness+cooldown
// table traffic at every flow boundary taxes the interpreter path that
// covers most ops. One boundary in 64 may nominate a cold probe.
static Uint32 jitFlowProbeTick;
#ifndef SNGSU_JIT_AGG_MISS_PROBE_SHIFT
#define SNGSU_JIT_AGG_MISS_PROBE_SHIFT 4
#endif
static Uint32 jitMissProbeTick;
SNGSU_COLD_TEXT static void AdvanceJitValidationEpoch();
static inline void InvalidateJitCacheProof(const SNGSU *chip)
{
    if (jitValidationOwner == chip) AdvanceJitValidationEpoch();
}
#if SNDBG_LOG && !SNGSU_JIT_TEST
#include "../../common/debug/profctr.h"
#endif
#if !SNGSU_JIT_TEST
#include <kernel.h>
#endif
#endif

#include <string.h>

// Within a single Step decode loop, mapped code lines remain stable
// until CACHE/LJMP changes the mapping. The byte itself is always read
// live, including uncached program RAM; no instruction bytes are cached
// in host metadata. The reference path remains available for A/B.
#ifndef SNGSU_STRUCTURAL
#define SNGSU_STRUCTURAL 1
#endif
#ifndef SNGSU_PLOT_SPANS
#define SNGSU_PLOT_SPANS 1
#endif
#ifndef SNGSU_JIT_SLICE_ONLY
#define SNGSU_JIT_SLICE_ONLY 0
#endif
#ifndef SNGSU_JIT_COMPACT_DISPATCH
#define SNGSU_JIT_COMPACT_DISPATCH 0
#endif
#ifndef SNGSU_LOCAL_PC
#define SNGSU_LOCAL_PC 0
#endif
#ifndef SNGSU_LOCAL_ALU
#define SNGSU_LOCAL_ALU 0
#endif
#ifndef SNGSU_LOCAL_PREFIX
#define SNGSU_LOCAL_PREFIX 0
#endif
#ifndef SNGSU_LOCAL_PIPELINE
#define SNGSU_LOCAL_PIPELINE 0
#endif
#ifndef SNGSU_FETCH_RANGE
#define SNGSU_FETCH_RANGE 0
#endif
#ifndef SNGSU_MOVE_PAIR
#define SNGSU_MOVE_PAIR 1
#endif
#ifndef SNGSU_HOT_FETCH
#define SNGSU_HOT_FETCH SNGSU_STRUCTURAL
#endif

extern "C" void DLog(const char *fmt, ...);
#if SNDBG_DEEP
#include "../../common/debug/profctr.h"

// Stagger one sample per 128 calls within each stage. No Count reads in
// diag0/1, and no per-opcode timer reads for the other 127 calls in diag2.
class GSUProfileScope
{
    SNGSUProfileBucket &m;
    Uint32 start;
    bool sampled;
public:
    explicit GSUProfileScope(SNGSUProfileBucket &b) : m(b), start(0)
    {
        const Uint32 count = ++m.calls;
        sampled = (count & 127u) == ((count >> 7) & 127u);
        if (sampled) start = ProfCtrGetCycle();
    }
    ~GSUProfileScope()
    {
        if (sampled)
        {
            m.ticks += (Uint32)(ProfCtrGetCycle() - start);
            ++m.samples;
        }
    }
};
static inline SNGSUProfileStage GSUOpStage(Uint8 op)
{
    if (op == 0x4c) return GSU_PROF_PIXEL_OP;
    if ((op >= 0x30 && op <= 0x3b) || (op >= 0x40 && op <= 0x4b) ||
        op == 0x90 || (op >= 0xa0 && op <= 0xaf) || op >= 0xf0)
        return GSU_PROF_RAM_OP; // may include alternate immediate forms
    if (op == 0xef || op == 0xdf || op == 0xde) return GSU_PROF_ROM_OP;
    if ((op >= 0x05 && op <= 0x0f) || op == 0x3c ||
        (op >= 0x98 && op <= 0x9d) || op == 0x00)
        return GSU_PROF_FLOW;
    if ((op >= 0x50 && op <= 0x8f) || (op >= 0xc0 && op <= 0xee) ||
        op == 0x03 || op == 0x04 || op == 0x95 || op == 0x96 ||
        op == 0x97 || op == 0x4d || op == 0x4f || op == 0x9e || op == 0x9f)
        return GSU_PROF_ALU;
    return GSU_PROF_OTHER_OP;
}
#define GSU_PROFILE(id) GSUProfileScope profileScope(m_Profile.stage[id])
#else
#define GSU_PROFILE(stage) ((void)0)
#endif


SNGSU::SNGSU()
{
    m_pRom = NULL; m_uRomSize = 0; m_uRomMask = 0;
    m_pRam = NULL; m_uRamSize = 0; m_uRamMask = 0;
    m_pRamFast = NULL;
    m_pRomFast = NULL;
    memset(m_FastRomBank, 0, sizeof(m_FastRomBank));
    m_ConfigVCR = 0x04;
    Reset();
}

#if SNGSU_JIT_ACTIVE && !SNGSU_JIT_TEST
SNGSU_COLD_TEXT static void ResetNativeCache();
#endif
void SNGSU::SetMemory(Uint8 *pRom, Uint32 uRomSize, Uint8 *pRam, Uint32 uRamSize)
{
#if SNGSU_JIT_ACTIVE && !SNGSU_JIT_TEST
    if(pRom!=m_pRom || uRomSize!=m_uRomSize)ResetNativeCache();
#endif
    m_pRom = pRom; m_uRomSize = uRomSize; m_uRomMask = uRomSize ? uRomSize - 1 : 0;
    m_pRam = pRam; m_uRamSize = uRamSize; m_uRamMask = uRamSize ? uRamSize - 1 : 0;
    m_pRamFast = pRam && uRamSize && !(uRamSize & m_uRamMask) ? pRam : NULL;
    m_pRomFast = pRom && uRomSize && !(uRomSize & m_uRomMask) ? pRom : NULL;
    if (m_pRomFast)
        for (Uint32 bank = 0; bank < 96; ++bank)
        {
            const Uint32 base = bank < 0x40 ? bank << 15 : (bank & 0x3f) << 16;
            m_FastRomBank[bank].base = m_pRomFast + (base & m_uRomMask);
            m_FastRomBank[bank].mask = m_uRomMask & (bank < 0x40 ? 0x7fffu : 0xffffu);
        }
    else
        memset(m_FastRomBank, 0, sizeof(m_FastRomBank));
    BindProgramBank();
    UpdateRomBuffer();
}

void SNGSU::SetVersion(Uint8 uVersion)
{
    m_ConfigVCR = (uVersion == 0x01) ? 0x01 : 0x04;
    m_VCR = m_ConfigVCR;
    BindProgramBank();
}

void SNGSU::Reset()
{
#if SNGSU_JIT_ACTIVE
    // Includes construction at a reused address and explicit reset.
    InvalidateJitCacheProof(this);
#endif
    memset(m_R, 0, sizeof(m_R));
    m_ZS = 1; m_bCY = m_bOV = FALSE;
    m_bGo = FALSE;
    m_bRomRead = FALSE;
    m_bAlt1 = m_bAlt2 = FALSE;
    m_bIL = m_bIH = FALSE;
    m_bB = FALSE;
    m_bIrq = FALSE;
    m_Sreg = 0; m_Dreg = 0;
    m_PBR = 0; m_ROMBR = 0; m_RAMBR = 0;
    m_CFGR = 0; m_SCBR = 0; m_CLSR = 0; m_SCMR = 0;
    m_VCR = m_ConfigVCR;
    BindProgramBank();
    m_CBR = 0;
    m_RomBuffer = 0; m_RomBufValid = FALSE;
    m_RomPendingBank = 0; m_RomPendingAddr = 0; m_RomDelay = 0;
    m_RamBufValid = FALSE; m_RamPendingAddr = 0;
    m_RamPendingData = 0; m_RamDelay = 0;
    m_LastStepClocks = 0;
    m_nCycleBudget = 0;
    m_LastClockSelect = m_CLSR & 1;
    m_MasterClockRemainder = 0;
    m_Runaway = 0;
    m_WatchdogReported = FALSE;
#if SNDBG_LOG
    memset(&m_Diag, 0, sizeof(m_Diag));
    m_DiagRetiredBase = 0;
    m_BlockInstructions = m_BlockRuns = 0;
    m_WideBlockInstructions = m_WideBlockRuns = 0;
    m_StoreBlockInstructions = m_StoreBlockRuns = 0;
    m_ExactStoreInstructions = m_ExactStoreRuns = 0;
#if SNGSU_TEXTURE_KERNEL
    m_TextureRuns = m_TextureRetired = 0;
#endif
#if SNGSU_ISLAND_KERNEL
    m_IslandRuns = m_IslandRetired = 0;
    m_IslandEntryRuns = m_IslandEntryRetired = 0;
#endif
#if SNGSU_LDW_KERNEL
    m_LdwRuns = m_LdwRetired = 0;
#endif
#if SNGSU_DOOM_PLOT_KERNEL
    m_DoomPlotRuns = m_DoomPlotRetired = 0;
#endif
#if SNGSU_FILL_EDGE_KERNEL
    m_FillEdgeRuns = m_FillEdgeRetired = 0;
#endif
#if SNGSU_ROM_COPY_KERNEL
    m_RomCopyRuns = m_RomCopyRetired = 0;
#endif
#if SNGSU_EDGE_KERNEL
    m_EdgeRuns=m_EdgeRetired=0;
#endif
    m_PlotBlockInstructions = m_PlotBlockRuns = 0;
#if SNGSU_PLOT_SPAN_KERNEL
    m_PlotSpanRuns = m_PlotSpanRetired = 0;
#endif
    m_FusedInstructions = m_FusedSlowFetches = 0;
    m_StepCalls = m_RunActiveCalls = 0;
    memset(m_StepOpcode, 0, sizeof(m_StepOpcode));
    memset(m_StepPrefix, 0, sizeof(m_StepPrefix));
#if SNESTICLE_ROMLAB
    memset(m_AuditTrans, 0, sizeof(m_AuditTrans));
    memset(m_AuditPc, 0, sizeof(m_AuditPc));
    memset(m_AuditPcOp, 0, sizeof(m_AuditPcOp));
    memset(m_Audit, 0, sizeof(m_Audit));
    m_AuditPrev = 0xFF;
    memset(m_Pat, 0, sizeof(m_Pat));
    m_PatPrev = m_PatPrev2 = 0xFF;
#endif
    m_RegisterSpanInstructions = m_RegisterSpanRuns = 0;
    m_JitRuns = m_JitRetired = m_JitCompiles = m_JitMisses = m_JitRejected = m_JitWords = 0;
    m_JitProbes = m_JitSamples = m_JitHitSamples = m_JitCompileTicks = 0;
    m_JitSampleTicks = m_JitHitTicks = 0;
    m_JitHotHits=m_JitColdProbes=m_JitThrottled=m_JitRepeatRuns=m_JitRepeatOps=0;
#if SNGSU_JIT_ROM_REGION
    m_JitRomRegionRuns=m_JitRomRegionRetired=0;
#endif
    m_JitRamRuns=m_JitPendingRuns=m_JitPlotRuns=m_JitPlotRefused=m_JitValidatedHits=0;
    m_JitChainRuns=m_JitChainRetired=m_JitChainCompiles=0;
#if SNGSU_JIT_ACTIVE
    m_JitChainSideExits=m_JitDirectRuns=m_JitDirectSideExits=0;
#endif
    m_JitShortParks=m_JitGuardParks=m_JitTerminalRuns=0;
    memset(m_JitRunBuckets,0,sizeof(m_JitRunBuckets));
    m_JitShortParks=m_JitGuardParks=m_JitTerminalRuns=0;
    memset(m_JitRunBuckets,0,sizeof(m_JitRunBuckets));
    m_OutsideFetches = m_LineFills = 0;
#if SNDBG_DEEP
    memset(&m_Profile, 0, sizeof(m_Profile));
#endif
#endif
    m_Pipeline = 0x01;                 // o primeiro byte executado e' um NOP
    m_PipelineFetchClocks = (m_CLSR & 1) ? 1 : 2;
    m_PCModified = FALSE;
    m_LastRamAddr = 0;
    m_Color = 0; m_POR = 0;
    memset(m_PixColor, 0, sizeof(m_PixColor));
    m_PixFlags[0] = m_PixFlags[1] = 0;
    m_PixOffset[0] = m_PixOffset[1] = 0xFFFF;
    memset(m_Cache, 0, sizeof(m_Cache));
    m_CacheValid = 0;
    ++m_CacheEpoch;
#if SNGSU_CACHED_BLOCKS
    memset(m_TraceDecode, 0, sizeof(m_TraceDecode));
#endif
}

//  SFR (Status/Flag Register)
Uint8 SNGSU::SfrLow() const
{
    return ReadStatusLow();
}

Uint8 SNGSU::SfrHigh() const
{
    Uint8 v = 0;
    if (m_bAlt1) v |= 0x01;
    if (m_bAlt2) v |= 0x02;
    if (m_bIL)   v |= 0x04;
    if (m_bIH)   v |= 0x08;
    if (m_bB)    v |= 0x10;
    if (m_bIrq)  v |= 0x80;
    return v;
}

// Keep the same little-endian fixed-width layout on the EE and host lab.
// Versioned separately from SnesStateT; no native pointers or code addresses.
namespace {
struct GsuStateImage {
    Uint32 magic, version, cacheValid, ramPendingAddr;
    Int32 zs, romDelay, ramDelay, fetchClocks, stepClocks, budget;
    Uint16 r[16], cbr, romPendingAddr, lastRamAddr, pixOffset[2];
    Uint8 sfrLow, sfrHigh, sreg, dreg, pbr, rombr, rambr, cfgr, scbr, clsr, scmr, vcr;
    Uint8 romBuffer, romValid, romPendingBank, ramValid, ramPendingData;
    Uint8 pipeline, lastClockSelect, masterClockRemainder, color, por;
    Uint8 pixColor[2][8], pixFlags[2], cache[512];
};
constexpr Uint32 GsuStateMagic=0x31555347u; // GSU1
static_assert(sizeof(GsuStateImage)==636,"stable SuperFX snapshot layout");
static_assert(sizeof(GsuStateImage)<=SNGSU::StateBytes,"GSU snapshot capacity");
}

void SNGSU::SaveState(Uint8 *out) const
{
    GsuStateImage s;
    memset(&s,0,sizeof(s));
    s.magic=GsuStateMagic;s.version=1;
    s.cacheValid=m_CacheValid;s.ramPendingAddr=m_RamPendingAddr;
    s.zs=m_ZS;s.romDelay=m_RomDelay;s.ramDelay=m_RamDelay;
    s.fetchClocks=m_PipelineFetchClocks;s.stepClocks=m_LastStepClocks;s.budget=m_nCycleBudget;
    memcpy(s.r,m_R,sizeof(s.r));s.cbr=m_CBR;s.romPendingAddr=m_RomPendingAddr;
    s.lastRamAddr=m_LastRamAddr;memcpy(s.pixOffset,m_PixOffset,sizeof(s.pixOffset));
    s.sfrLow=ReadStatusLow();s.sfrHigh=SfrHigh();s.sreg=m_Sreg;s.dreg=m_Dreg;
    s.pbr=m_PBR;s.rombr=m_ROMBR;s.rambr=m_RAMBR;s.cfgr=m_CFGR;
    s.scbr=m_SCBR;s.clsr=m_CLSR;s.scmr=m_SCMR;s.vcr=m_VCR;
    s.romBuffer=m_RomBuffer;s.romValid=m_RomBufValid;s.romPendingBank=m_RomPendingBank;
    s.ramValid=m_RamBufValid;s.ramPendingData=m_RamPendingData;s.pipeline=m_Pipeline;
    s.lastClockSelect=m_LastClockSelect;s.masterClockRemainder=m_MasterClockRemainder;
    s.color=m_Color;s.por=m_POR;
    memcpy(s.pixColor,m_PixColor,sizeof(s.pixColor));memcpy(s.pixFlags,m_PixFlags,sizeof(s.pixFlags));
    memcpy(s.cache,m_Cache,sizeof(s.cache));
    memset(out,0,StateBytes);memcpy(out,&s,sizeof(s));
}

Bool SNGSU::ValidateState(const Uint8 *in) const
{
    if(!in)return FALSE;
    GsuStateImage s;memcpy(&s,in,sizeof(s));
    if(s.magic!=GsuStateMagic || s.version!=1 || s.vcr!=m_ConfigVCR ||
        s.sreg>15 || s.dreg>15 || s.pbr>127 || s.rombr>127 || s.rambr>1 ||
        s.romPendingBank>127 || s.clsr>1 || s.romValid>1 || s.ramValid>1 ||
        s.romDelay<0 || s.romDelay>6 || s.ramDelay<0 || s.ramDelay>6 ||
        s.fetchClocks<=0 || s.fetchClocks>96 || s.budget>0 || s.budget<-4096 ||
        s.por>31 || (s.cbr&15))return FALSE;
    for(unsigned i=0;i<2;++i)if(s.pixFlags[i] && s.pixOffset[i]>=8192)return FALSE;
    return TRUE;
}

Bool SNGSU::RestoreState(const Uint8 *in)
{
    if(!ValidateState(in))return FALSE;
    GsuStateImage s;memcpy(&s,in,sizeof(s));
    Reset(); // discard derived trace metadata and invalidate native cache proofs
    memcpy(m_R,s.r,sizeof(m_R));m_CBR=s.cbr;
    SfrWriteLow(s.sfrLow);m_ZS=s.zs;m_bRomRead=(s.sfrLow&0x40)!=0;
    m_bAlt1=(s.sfrHigh&1)!=0;m_bAlt2=(s.sfrHigh&2)!=0;
    m_bIL=(s.sfrHigh&4)!=0;m_bIH=(s.sfrHigh&8)!=0;m_bB=(s.sfrHigh&16)!=0;
    m_bIrq=(s.sfrHigh&128)!=0;m_Sreg=s.sreg;m_Dreg=s.dreg;
    m_PBR=s.pbr;m_ROMBR=s.rombr;m_RAMBR=s.rambr;m_CFGR=s.cfgr;
    m_SCBR=s.scbr;m_CLSR=s.clsr;m_SCMR=s.scmr;m_VCR=s.vcr;
    m_RomBuffer=s.romBuffer;m_RomBufValid=s.romValid;
    m_RomPendingBank=s.romPendingBank;m_RomPendingAddr=s.romPendingAddr;m_RomDelay=s.romDelay;
    m_RamBufValid=s.ramValid;m_RamPendingAddr=s.ramPendingAddr;
    m_RamPendingData=s.ramPendingData;m_RamDelay=s.ramDelay;
    m_Pipeline=s.pipeline;m_PipelineFetchClocks=s.fetchClocks;m_LastStepClocks=s.stepClocks;
    m_nCycleBudget=s.budget;m_LastClockSelect=s.lastClockSelect;m_MasterClockRemainder=s.masterClockRemainder;
    m_LastRamAddr=s.lastRamAddr;m_Color=s.color;m_POR=s.por;
    memcpy(m_PixColor,s.pixColor,sizeof(m_PixColor));memcpy(m_PixFlags,s.pixFlags,sizeof(m_PixFlags));
    memcpy(m_PixOffset,s.pixOffset,sizeof(m_PixOffset));
    memcpy(m_Cache,s.cache,sizeof(m_Cache));m_CacheValid=s.cacheValid;++m_CacheEpoch;
    BindProgramBank();
    return TRUE;
}

void SNGSU::SfrWriteLow(Uint8 v)
{
    // bits 1-5 sao escrevveis; escrever pode limpar GO (aborta o programa)
    WriteZS((v & 0x02) != 0, (v & 0x08) != 0);
    m_bCY = (v & 0x04) != 0;
    m_bOV = (v & 0x10) != 0;
    m_bGo = (v & 0x20) != 0;
}

//  Memoria do cartucho (visao do GSU)
Uint32 SNGSU::RomOffset(Uint8 uBank, Uint16 uAddr) const
{
    if (uBank < 0x40)
        return ((Uint32)uBank << 15) | (uAddr & 0x7FFF);   // LoROM ($8000-$FFFF)
    // $40-$5F: HiROM contiguo (espelho do mesmo ROM)
    return ((Uint32)(uBank & 0x3F) << 16) | uAddr;
}

Uint8 SNGSU::RomReadByte(Uint8 uBank, Uint16 uAddr) const
{
    // ROMBR e' ligado ao barramento de Game Pak ROM: bancos validos $00-$5F.
    // Nao reutilizar aqui a decodificacao de RAM do PBR; ROMB fora desse
    // intervalo nao transforma um banco RAM em ROM de dados.
    if (uBank > 0x5F) return 0xFF;
    // Nos bancos $00-$3F a metade inferior ($0000-$7FFF) espelha a superior
    // ($8000-$FFFF) na visao do GSU (ver RomOffset). Star Fox depende disso: a
    // tabela de saltos em $8000 e' acessada com R15=$0004 etc.
    if (m_pRomFast) return FastRomRead(uBank, uAddr);
    Uint32 off = RomOffset(uBank, uAddr);
    // Todos os cartuchos SuperFX comerciais tem ROM com tamanho potencia de
    // dois. Evitar a divisao de 32 bits aqui reduz bastante o custo na EE do
    // PS2; imagens homebrew de tamanho irregular conservam o fallback.
    if (!m_pRom || !m_uRomSize) return 0xFF;
    return m_pRom[off % m_uRomSize];
}

// Resolve the current program bank only when its mapping changes.
// Cached instruction bytes remain independent of the underlying RAM contents.
void SNGSU::BindProgramBank()
{
    m_FetchProofLine = 0x10000u;
    m_CodeFast.base = NULL;
    m_CodeFast.mask = 0;
    if (m_PBR < 0x60 && m_pRomFast)
        m_CodeFast = m_FastRomBank[m_PBR];
    else if (m_pRamFast && IsProgramRamBank())
    {
        m_CodeFast.base = m_pRamFast + ((((Uint32)m_PBR & 1) << 16) & m_uRamMask);
        m_CodeFast.mask = m_uRamMask & 0xffffu;
    }
}

Uint8 SNGSU::ProgramReadByte(Uint16 uAddr) const
{
    // O PBR possui decodificacao de RAM diferente conforme a revisao:
    // Mario Chip 1 (VCR=01) usa $60-$7D; GSU-1/GSU-2 usam $70-$71.
    // Os demais bancos $60-$7F nao sao aliases universais de Game Pak RAM.
    if (m_PBR >= 0x60)
    {
        if (IsProgramRamBank())
            return RamReadByte(((Uint32)(m_PBR & 1) << 16) | uAddr);
        return 0xFF;
    }
    return RomReadByte(m_PBR, uAddr);
}

Uint8 SNGSU::RawCodeRead(Uint16 uAddr) const
{
    return ProgramReadByte(uAddr);
}

SNGSU_HOT_TEXT_N(1) void SNGSU::UpdateRomBuffer()
{
    if (!m_pRom || !m_uRomSize)
    {
        m_RomBuffer = 0xFF; m_RomBufValid = FALSE;
        m_RomDelay = 0; m_bRomRead = FALSE;
        return;
    }
    // Escrever R14 inicia uma leitura assíncrona. O byte anterior permanece
    // no latch ate a latencia terminar; SFR.R fica ativo durante esse periodo.
    m_RomPendingBank = m_ROMBR;
    m_RomPendingAddr = m_R[14];
    m_RomDelay = (m_CLSR & 1) ? 5 : 6;
    m_bRomRead = TRUE;
}

#if defined(__GNUC__)
#define SNGSU_ALWAYS_INLINE inline __attribute__((always_inline))
#else
#define SNGSU_ALWAYS_INLINE inline
#endif

SNGSU_ALWAYS_INLINE void SNGSU::AdvanceFetchEvents(Int32 clocks)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    // Reuse the aligned delay word, rather than reloading the two
    // halfwords after the overwhelmingly common no-event test.
    const Uint32 pending = BusDelayWord();
    if (__builtin_expect(!pending, 1)) return;
    const Int32 romDelay = (Int16)(pending & 0xffffu);
    const Int32 ramDelay = (Int16)(pending >> 16);
#else
    const Int32 romDelay = m_RomDelay, ramDelay = m_RamDelay;
    if (__builtin_expect(!(romDelay | ramDelay), 1)) return;
#endif
    // A ROM-only event never needs to inspect or update the RAM latch.
    // Most completions use the power-of-two cartridge map; keep the
    // uncommon irregular/missing ROM and simultaneous events ordered by
    // AdvancePendingClocks. The latch is still read at completion time.
    if (!ramDelay)
    {
        const Int32 delay = romDelay - clocks;
        if (delay > 0) { m_RomDelay = (Int16)delay; return; }
#if !SNDBG_DEEP
        if (m_pRomFast && m_RomPendingBank <= 0x5f)
        {
            m_RomBuffer = FastRomRead(m_RomPendingBank, m_RomPendingAddr);
            m_RomDelay = 0;
            m_RomBufValid = TRUE;
            m_bRomRead = FALSE;
            return;
        }
#endif
    }
    else if (!romDelay)
    {
        const Int32 delay = ramDelay - clocks;
        if (delay > 0) { m_RamDelay = delay; return; }
        // The common SRAM mapping is already validated in SetMemory.
        if (m_pRamFast)
        {
            m_RamDelay = 0;
            if (m_RamBufValid)
            {
                m_pRamFast[m_RamPendingAddr & m_uRamMask] = m_RamPendingData;
#if SNDBG_DEEP
                ++m_Diag.RamWrites;
#endif
            }
            m_RamBufValid = FALSE;
            return;
        }
    }
    AdvancePendingClocks(clocks);
}

inline void SNGSU::AdvanceClocks(Int32 nClocks)
{
    if (nClocks <= 0) return;
    m_LastStepClocks += nClocks;
    // Both event delays are nonnegative (zero means no pending event).
    AdvanceFetchEvents(nClocks);
}

SNGSU_HOT_TEXT_N(1) void SNGSU::AdvancePendingClocks(Int32 nClocks)
{
    GSU_PROFILE(GSU_PROF_EVENT);
    if (m_RomDelay > 0)
    {
        const Int32 remaining = m_RomDelay - nClocks;
        if (remaining <= 0)
        {
            m_RomDelay = 0;
            m_RomBuffer = RomReadByte(m_RomPendingBank, m_RomPendingAddr);
            m_RomBufValid = TRUE;
            m_bRomRead = FALSE;
        }
        else m_RomDelay = remaining;
    }

    // O write buffer continua ativo mesmo quando GO=0. Isso permite que a
    // ultima escrita de um job termine depois da instrucao STOP.
    if (m_RamDelay > 0)
    {
        const Int32 remaining = m_RamDelay - nClocks;
        if (remaining <= 0)
        {
            m_RamDelay = 0;
            if (m_RamBufValid)
                RamWriteByte(m_RamPendingAddr, m_RamPendingData);
            m_RamBufValid = FALSE;
        }
        else m_RamDelay = remaining;
    }
}

SNGSU_HOT_TEXT_N(1) void SNGSU::SyncRomBuffer()
{
    if (m_RomDelay > 0) AdvanceClocks(m_RomDelay);
}

SNGSU_HOT_TEXT_N(1) void SNGSU::SyncRamBuffer()
{
    if (m_RamDelay > 0) AdvanceClocks(m_RamDelay);
}

inline Uint8 SNGSU::RamBufferRead(Uint32 uAddr)
{
    // Leituras nao usam buffer, mas nao podem ultrapassar uma escrita anterior.
    SyncRamBuffer();
    return RamReadByte(uAddr);
}

inline void SNGSU::RamBufferWrite(Uint32 uAddr, Uint8 v)
{
    // Existe uma entrada de escrita. Uma nova escrita espera a anterior;
    // depois fica pendente por 5/6 clocks enquanto o core prossegue.
    SyncRamBuffer();
    m_RamPendingAddr = uAddr;
    m_RamPendingData = v;
    m_RamDelay = (m_CLSR & 1) ? 5 : 6;
    m_RamBufValid = TRUE;
}

void SNGSU::FlushCodeCache()
{
#if SNGSU_JIT_ACTIVE
    if (m_CacheValid) InvalidateJitCacheProof(this);
#endif
    m_CacheValid = 0;
    ++m_CacheEpoch;
    m_FetchProofLine = 0x10000u;
}

#if SNDBG_LOG
void SNGSU::ClearDiagWindow()
{
    // Um comando pode atravessar a fronteira da janela de diagnostico. Mantem
    // seu tamanho corrente para que o maximo continue significativo.
    Uint32 current = m_Diag.CurrentJobInstructions;
    m_DiagRetiredBase = 0u - m_Runaway;
    m_BlockInstructions = m_BlockRuns = 0;
    m_WideBlockInstructions = m_WideBlockRuns = 0;
    m_StoreBlockInstructions = m_StoreBlockRuns = 0;
    m_ExactStoreInstructions = m_ExactStoreRuns = 0;
#if SNGSU_TEXTURE_KERNEL
    m_TextureRuns = m_TextureRetired = 0;
#endif
#if SNGSU_ISLAND_KERNEL
    m_IslandRuns = m_IslandRetired = 0;
    m_IslandEntryRuns = m_IslandEntryRetired = 0;
#endif
#if SNGSU_LDW_KERNEL
    m_LdwRuns = m_LdwRetired = 0;
#endif
#if SNGSU_DOOM_PLOT_KERNEL
    m_DoomPlotRuns = m_DoomPlotRetired = 0;
#endif
#if SNGSU_FILL_EDGE_KERNEL
    m_FillEdgeRuns = m_FillEdgeRetired = 0;
#endif
#if SNGSU_ROM_COPY_KERNEL
    m_RomCopyRuns = m_RomCopyRetired = 0;
#endif
#if SNGSU_EDGE_KERNEL
    m_EdgeRuns=m_EdgeRetired=0;
#endif
    m_PlotBlockInstructions = m_PlotBlockRuns = 0;
#if SNGSU_PLOT_SPAN_KERNEL
    m_PlotSpanRuns = m_PlotSpanRetired = 0;
#endif
    m_FusedInstructions = m_FusedSlowFetches = 0;
    m_StepCalls = m_RunActiveCalls = 0;
    memset(m_StepOpcode, 0, sizeof(m_StepOpcode));
    memset(m_StepPrefix, 0, sizeof(m_StepPrefix));
#if SNESTICLE_ROMLAB
    memset(m_AuditTrans, 0, sizeof(m_AuditTrans));
    memset(m_AuditPc, 0, sizeof(m_AuditPc));
    memset(m_AuditPcOp, 0, sizeof(m_AuditPcOp));
    memset(m_Audit, 0, sizeof(m_Audit));
    m_AuditPrev = 0xFF;
    memset(m_Pat, 0, sizeof(m_Pat));
    m_PatPrev = m_PatPrev2 = 0xFF;
#endif
    m_RegisterSpanInstructions = m_RegisterSpanRuns = 0;
    m_JitRuns = m_JitRetired = m_JitCompiles = m_JitMisses = m_JitRejected = m_JitWords = 0;
    m_JitProbes = m_JitSamples = m_JitHitSamples = m_JitCompileTicks = 0;
    m_JitSampleTicks = m_JitHitTicks = 0;
    m_JitHotHits=m_JitColdProbes=m_JitThrottled=m_JitRepeatRuns=m_JitRepeatOps=0;
#if SNGSU_JIT_ROM_REGION
    m_JitRomRegionRuns=m_JitRomRegionRetired=0;
#endif
    m_JitRamRuns=m_JitPendingRuns=m_JitPlotRuns=m_JitPlotRefused=m_JitValidatedHits=0;
    m_JitChainRuns=m_JitChainRetired=m_JitChainCompiles=0;
#if SNGSU_JIT_ACTIVE
    m_JitChainSideExits=m_JitDirectRuns=m_JitDirectSideExits=0;
#endif
    m_JitShortParks=m_JitGuardParks=m_JitTerminalRuns=0;
    memset(m_JitRunBuckets,0,sizeof(m_JitRunBuckets));
    m_OutsideFetches = m_LineFills = 0;
#if SNDBG_DEEP
    memset(&m_Profile, 0, sizeof(m_Profile));
#endif
    memset(&m_Diag, 0, sizeof(m_Diag));
    m_Diag.CurrentJobInstructions = current;
    m_Diag.MaxJobInstructions = current;
}
#endif

inline Uint8 SNGSU::RamReadByte(Uint32 uAddr) const
{
    if (m_pRamFast) return m_pRamFast[uAddr & m_uRamMask];
    if (!m_pRam || !m_uRamSize) return 0xFF;
    return m_pRam[uAddr % m_uRamSize];
}

inline void SNGSU::RamWriteByte(Uint32 uAddr, Uint8 v)
{
    if (m_pRamFast)
    {
        m_pRamFast[uAddr & m_uRamMask] = v;
#if SNDBG_DEEP
        ++m_Diag.RamWrites;
#endif
        return;
    }
    if (!m_pRam || !m_uRamSize) return;
#if SNDBG_DEEP
    ++m_Diag.RamWrites;
#endif
    m_pRam[uAddr % m_uRamSize] = v;
}

// RAMBR(0x70/0x71):addr -> offset linear na Game Pak RAM
inline Uint32 SNGSU::RamLinear(Uint16 uAddr) const
{
    return (((Uint32)(m_RAMBR & 1)) << 16) | uAddr;
}

// Leitura de word.  Em endereco impar o GSU acessa [addr AND NOT 1] com os
// bytes LSB/MSB trocados (quirk documentado).
inline Uint16 SNGSU::RamReadWordReady(Uint16 uAddr)
{
    const Uint32 linear = RamLinear((Uint16)(uAddr & ~1));
    Uint8 b0, b1;
    // A single size/mirroring check for both bytes. Preserve the
    // size-one mirror and irregular homebrew RAM fallback.
    if (m_pRamFast && m_uRamMask)
    {
        const Uint8 *p = m_pRamFast + (linear & m_uRamMask);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        Uint16 word;
        memcpy(&word, p, sizeof(word));
        return (uAddr & 1) ? (Uint16)((word >> 8) | (word << 8)) : word;
#else
        b0 = p[0]; b1 = p[1];
#endif
    }
    else
    {
        b0 = RamReadByte(linear);
        b1 = RamReadByte(linear + 1);
    }
    if (uAddr & 1) return (Uint16)((b0 << 8) | b1);   // swapped
    return (Uint16)(b0 | (b1 << 8));                  // normal (LE)
}

SNGSU_HOT_TEXT_N(1) Uint16 SNGSU::RamReadWord(Uint16 uAddr)
{
    // A GSU load must observe all earlier buffered stores, including a
    // store to the same byte. The buffer delays writes, not read ordering.
    SyncRamBuffer();
    return RamReadWordReady(uAddr);
}

// Timed LMS/LM/LDW/LDB. A mapped RAM-only load drains the old
// pending byte and accounts for the read latency in a single operation.
// A ROM event must still use the original event ordering.
template<bool Byte>
SNGSU_ALWAYS_INLINE Uint16 SNGSU::RamLoadTimed(Uint16 addr, Int32 latency)
{
    if (!m_RomDelay && m_pRamFast)
    {
        const Int32 pending = m_RamDelay;
        m_LastStepClocks += pending + latency;
        if (pending > 0)
        {
            if (m_RamBufValid)
            {
                m_pRamFast[m_RamPendingAddr & m_uRamMask] = m_RamPendingData;
#if SNDBG_DEEP
                ++m_Diag.RamWrites;
#endif
            }
            m_RamDelay = 0;
            m_RamBufValid = FALSE;
        }
        if (Byte) return m_pRamFast[RamLinear(addr) & m_uRamMask];
        return RamReadWordReady(addr);
    }
    SyncRamBuffer();
    AdvanceClocks(latency);
    if (Byte) return RamReadByte(RamLinear(addr));
    return RamReadWordReady(addr);
}

SNGSU_HOT_TEXT_N(1) void SNGSU::RamWriteWord(Uint16 uAddr, Uint16 v)
{
    GSU_PROFILE(GSU_PROF_WORD_STORE);
    const Uint32 addr = RamLinear((Uint16)(uAddr & ~1));
    const Int32 latency = (m_CLSR & 1) ? 5 : 6;
    if (uAddr & 1) v = (Uint16)((v >> 8) | (v << 8));
    // A word store drains the previous pending byte, queues its first
    // byte and immediately waits for it before queuing the second.
    // The first byte need not be materialized as a temporary buffer:
    // advance the exact latency (including ROM prefetch) then commit it.
    if (!m_RomDelay && m_pRamFast)
    {
        // No ROM event can interleave with the write-buffer drain. Commit
        // the old pending byte before the new low byte, including aliases.
        const Int32 delay = m_RamDelay;
        m_LastStepClocks += delay + latency;
        if (delay > 0 && m_RamBufValid)
        {
            m_pRamFast[m_RamPendingAddr & m_uRamMask] = m_RamPendingData;
#if SNDBG_DEEP
            ++m_Diag.RamWrites;
#endif
        }
        m_pRamFast[addr & m_uRamMask] = (Uint8)v;
#if SNDBG_DEEP
        ++m_Diag.RamWrites;
#endif
    }
    else
    {
        SyncRamBuffer();
        AdvanceClocks(latency);
        RamWriteByte(addr, (Uint8)v);
    }
    m_RamPendingAddr = addr + 1;
    m_RamPendingData = (Uint8)(v >> 8);
    m_RamDelay = latency;
    m_RamBufValid = TRUE;
}

template <bool fused>
#if SNGSU_LOCAL_PIPELINE
SNGSU_ALWAYS_INLINE
#else
inline
#endif
Uint8 SNGSU::CodeRead(Uint16 pc, Int32 &nFetchClocks, Int32 cacheClocks)
{
    const Uint16 offset = (Uint16)(pc - m_CBR);
    if (offset < 512 && (m_CacheValid & ((Uint32)1 << (offset >> 4))))
    {
#if SNDBG_DEEP
        m_Diag.CacheHits++;
#endif
        nFetchClocks = cacheClocks;
        return m_Cache[offset];
    }
#if SNDBG_LOG
    if (fused) ++m_FusedSlowFetches;
#endif
    if (offset >= 512)
    {
        GSU_PROFILE(GSU_PROF_CACHE_SLOW);
        // Uncached execution is not a 16-byte cache refill. The common
        // ROM mirror can be resolved without a helper call or division.
#if SNDBG_LOG
        ++m_OutsideFetches;
#endif
        nFetchClocks = cacheClocks + 4;
        if (m_CodeFast.base) return m_CodeFast.base[pc & m_CodeFast.mask];
        return RawCodeRead(pc);
    }
#if SNGSU_LOCAL_PIPELINE
    nFetchClocks = 16 * (2 - (m_CLSR & 1) + 4);
    return CodeReadSlow(pc, offset);
#else
    return CodeReadSlow(pc, offset, nFetchClocks);
#endif
}

#if SNGSU_LOCAL_PIPELINE
Uint8 SNGSU::CodeReadSlow(Uint16 pc, Uint16 offset)
#else
Uint8 SNGSU::CodeReadSlow(Uint16 pc, Uint16 offset, Int32 &nFetchClocks)
#endif
{
    GSU_PROFILE(GSU_PROF_CACHE_SLOW);
#if !SNGSU_LOCAL_PIPELINE
    const Int32 nMemClocks = (m_CLSR & 1) ? 5 : 6;
#endif
    // Caller has already handled outside-cache execution.
#if SNDBG_LOG
    ++m_LineFills;
#endif
#if SNDBG_DEEP
    m_Diag.CacheMisses++;
#endif
    const Uint32 line = offset >> 4;
    Uint16 base = (Uint16)(m_CBR + (line << 4));
    // CBR and cache lines are 16-byte aligned, so the logical
    // range cannot cross the 16-bit PC or LoROM half-bank boundary.
    Uint8 *dst = m_Cache + (line << 4);
#if SNGSU_JIT_ACTIVE
    Uint8 previousLine[16];
    memcpy(previousLine, dst, 16);
    const bool lineWasValid = (m_CacheValid & ((Uint32)1 << line)) != 0;
#endif
    if (m_CodeFast.base && m_CodeFast.mask >= 15)
        SNGSUCopyCodeLine(dst, m_CodeFast.base + (base & m_CodeFast.mask));
    else
    {
        // Resolve irregular cartridge mirrors once. Keep byte reads when
        // the physical image wraps inside the cache line.
        const Bool ram = IsProgramRamBank();
        const Uint8 *src = ram ? m_pRam : m_pRom;
        const Uint32 size = ram ? m_uRamSize : m_uRomSize;
        const Uint32 off = ram ? (((Uint32)(m_PBR & 1) << 16) | base)
                              : RomOffset(m_PBR, base);
        if ((ram || m_PBR < 0x60) && src && size >= 16)
        {
            const Uint32 mapped = off % size;
            if (mapped <= size - 16)
                SNGSUCopyCodeLine(dst, src + mapped);
            else
                for (Uint32 i = 0; i < 16; ++i)
                    dst[i] = RawCodeRead((Uint16)(base + i));
        }
        else
            for (Uint32 i = 0; i < 16; ++i)
                dst[i] = RawCodeRead((Uint16)(base + i));
    }
#if SNGSU_JIT_ACTIVE
    // Refilling identical bytes into an already-valid line cannot stale a
    // byte proof; only an actual byte or validity change advances epoch.
    if (!lineWasValid || memcmp(previousLine, dst, 16) != 0)
        InvalidateJitCacheProof(this);
#endif
    m_CacheValid |= (Uint32)1 << line;
    ++m_CacheEpoch;
#if !SNGSU_LOCAL_PIPELINE
    nFetchClocks = 16 * nMemClocks;
#endif
    return m_Cache[offset];
}

// Retorna o byte ja prebuscado e coloca no pipeline o byte seguinte. O
// incremento feito aqui e' parte do mecanismo interno de prefetch, nao uma
// escrita de R15 pela instrucao em execucao.
#if SNGSU_LOCAL_PIPELINE
#define GSU_PIPE_ARGS , pipeline, pipelineClocks
SNGSU_ALWAYS_INLINE Uint8 SNGSU::Pipe(Int32 cacheClocks, Uint8 &pipeline, Int32 &pipelineClocks)
#else
#define GSU_PIPE_ARGS
#define pipeline m_Pipeline
#define pipelineClocks m_PipelineFetchClocks
SNGSU_ALWAYS_INLINE Uint8 SNGSU::Pipe(Int32 cacheClocks)
#endif
{
    // O byte de operando ja estava prebuscado. Cobra seu fetch agora e agenda
    // o custo do proximo byte para quando ele for consumido.
    AdvanceClocks(pipelineClocks);
    Uint8 b = pipeline;
    m_R[15]++;
    pipeline = CodeRead(m_R[15], pipelineClocks, cacheClocks);
    return b;
}

// Both operand fetches can share the aligned cache-line check. The
// pipelined low byte is already latched; two subsequent cache reads
// supply the high byte and the next opcode. Fall back at line edges.
#if SNGSU_LOCAL_PIPELINE
inline Uint16 SNGSU::PipeWord(Int32 cacheClocks, Uint8 &pipeline, Int32 &pipelineClocks)
#else
inline Uint16 SNGSU::PipeWord(Int32 cacheClocks)
#endif
{
    const Uint16 pc = m_R[15];
    const Uint16 offset = (Uint16)(pc + 1 - m_CBR);
    if (offset < 511 && (offset & 15) != 15 &&
        (m_CacheValid & ((Uint32)1 << (offset >> 4))))
    {
        const Uint8 lo = pipeline;
        const Int32 clocks = cacheClocks;
        const Int32 first = pipelineClocks;
        if (HasBusEvents())
        {
            AdvanceClocks(first);
            AdvanceClocks(clocks);
        }
        else
            m_LastStepClocks += (first > 0 ? first : 0) + clocks;
        const Uint8 hi = m_Cache[offset];
        pipeline = m_Cache[offset + 1];
        pipelineClocks = clocks;
        m_R[15] = (Uint16)(pc + 2);
#if SNDBG_DEEP
        m_Diag.CacheHits += 2;
#endif
        return (Uint16)(lo | (hi << 8));
    }
    const Uint16 next = (Uint16)(pc + 1);
    if (offset >= 512 && (Uint16)(next + 1 - m_CBR) >= 512 &&
        !HasBusEvents() && m_CodeFast.base)
    {
        // The two new fetches cannot trigger a refill or a delayed
        // write here. Read through the same program-bank mirror as CodeRead.
        const Uint8 lo = pipeline;
        const Int32 clocks = cacheClocks + 4;
        const Int32 first = pipelineClocks;
        m_LastStepClocks += (first > 0 ? first : 0) + clocks;
        const Uint8 hi = m_CodeFast.base[next & m_CodeFast.mask];
        pipeline = m_CodeFast.base[(Uint16)(next + 1) & m_CodeFast.mask];
        pipelineClocks = clocks;
        m_R[15] = (Uint16)(pc + 2);
#if SNDBG_LOG
        m_OutsideFetches += 2;
#endif
        return (Uint16)(lo | (hi << 8));
    }
    const Uint8 lo = Pipe(cacheClocks GSU_PIPE_ARGS);
    const Uint8 hi = Pipe(cacheClocks GSU_PIPE_ARGS);
    return (Uint16)(lo | (hi << 8));
}

#if !SNGSU_LOCAL_PIPELINE
#undef pipeline
#undef pipelineClocks
#endif

//  Arbitragem ROM/RAM (SCMR)
Bool SNGSU::SnesCanAccessRom() const { return (m_SCMR & 0x10) == 0; }  // RON
Bool SNGSU::SnesCanAccessRam() const { return (m_SCMR & 0x08) == 0; }  // RAN

// SyncSharedRam is an inline gate in sngsu.h: the S-CPU may observe
// cartridge RAM only after the buffered write lands; pixel caches stay
// private GSU state until RAN is released.

//  MMIO do lado SNES ($3000-$34FF)
Uint8 SNGSU::ReadReg(Uint16 uAddrLow)
{
    Uint16 a = uAddrLow & 0xFFFF;
    if (a == 0x3030) return SfrLow(); // hot S-CPU GO polling

    // A janela da CPU ($3100-$32FF) soma os nove bits baixos do CBR ao
    // indice fisico. Com CBR=$C3A0, por exemplo, o byte logico zero aparece
    // em $3160: ($060 + $1A0) & $1FF = 0.
    if (a >= 0x3100 && a <= 0x32FF)
    {
        Uint16 off = (Uint16)(((a - 0x3100) + (m_CBR & 0x01FF)) & 0x01FF);
        return m_Cache[off];
    }

    // GSU2 espelha os 64 bytes de registradores nestas janelas.
    if (a >= 0x3040 && a <= 0x30FF) a = (Uint16)(0x3000 | (a & 0x3F));
    else if (a >= 0x3300 && a <= 0x34FF) a = (Uint16)(0x3000 | (a & 0x3F));

    // R0-R15
    if (a >= 0x3000 && a <= 0x301F)
    {
        Int32 idx = (a - 0x3000) >> 1;
        return (a & 1) ? (Uint8)(m_R[idx] >> 8) : (Uint8)(m_R[idx] & 0xFF);
    }

    switch (a)
    {
    case 0x3030: return SfrLow();
    case 0x3031: { Uint8 v = SfrHigh(); m_bIrq = FALSE; return v; } // leitura limpa IRQ
    case 0x3034: return m_PBR;
    case 0x3036: return m_ROMBR;
    case 0x3037: return m_CFGR;
    case 0x3038: return m_SCBR;
    case 0x3039: return m_CLSR;
    case 0x303A: return m_SCMR;
    case 0x303B: return m_VCR;                 // version code (read-only)
    case 0x303C: return m_RAMBR;
    case 0x303E: return (Uint8)(m_CBR & 0xFF);
    case 0x303F: return (Uint8)(m_CBR >> 8);
    default:     return 0x00;
    }
}

void SNGSU::WriteReg(Uint16 uAddrLow, Uint8 uData)
{
    Uint16 a = uAddrLow & 0xFFFF;

    if (a >= 0x3100 && a <= 0x32FF)
    {
        Uint32 off = ((a - 0x3100) + (m_CBR & 0x01FF)) & 0x01FF;
#if SNGSU_JIT_ACTIVE
        if (m_Cache[off] != uData ||
            ((off & 15) == 15 && !(m_CacheValid & ((Uint32)1 << (off >> 4)))))
            InvalidateJitCacheProof(this);
#endif
        m_Cache[off] = uData;
        ++m_CacheEpoch;
        if ((off & 15) == 15) m_CacheValid |= (Uint32)1 << (off >> 4);
        return;
    }

    if (a >= 0x3040 && a <= 0x30FF) a = (Uint16)(0x3000 | (a & 0x3F));
    else if (a >= 0x3300 && a <= 0x34FF) a = (Uint16)(0x3000 | (a & 0x3F));

    // R0-R15 sao byte-addressable. Preservar o outro byte do proprio
    // registrador tambem cobre escritas isoladas ou intercaladas; um latch
    // global misturava o byte baixo de registradores diferentes.
    if (a >= 0x3000 && a <= 0x301F)
    {
        Int32 idx = (a - 0x3000) >> 1;
        if ((a & 1) == 0)
            m_R[idx] = (Uint16)((m_R[idx] & 0xFF00) | uData);
        else
            m_R[idx] = (Uint16)(((Uint16)uData << 8) | (m_R[idx] & 0x00FF));
        if (idx == 14) UpdateRomBuffer();
        if (a == 0x301F)        // escrita em R15.MSB dispara GO
        {
            m_bGo = TRUE;
#if SNDBG_LOG
            m_DiagRetiredBase += m_Runaway;
#endif
            m_Runaway = 0;      // reinicia o watchdog a cada novo START
#if SNDBG_LOG
            m_Diag.Starts++;
            m_Diag.CurrentJobInstructions = 0;
#endif
        }
        return;
    }

    switch (a)
    {
    case 0x3030:
        {
            Bool wasGo = m_bGo;
            SfrWriteLow(uData);
            // An explicit S-CPU write of GO=0 resets CBR and valid flags
            // even after STOP. STOP itself preserves both (Nintendo Book II).
            if (!m_bGo) { m_CBR = 0; FlushCodeCache(); }
            if (!wasGo && m_bGo)
            {
#if SNDBG_LOG
                m_DiagRetiredBase += m_Runaway;
#endif
                m_Runaway = 0;
#if SNDBG_LOG
                m_Diag.Starts++;
                m_Diag.CurrentJobInstructions = 0;
#endif
            }
#if SNDBG_LOG
            if (wasGo && !m_bGo) m_Diag.Aborts++;
#endif
        }
        break;
    case 0x3031:
        m_bAlt1 = (uData & 0x01) != 0;
        m_bAlt2 = (uData & 0x02) != 0;
        m_bIL   = (uData & 0x04) != 0;
        m_bIH   = (uData & 0x08) != 0;
        m_bB    = (uData & 0x10) != 0;
        m_bIrq  = (uData & 0x80) != 0;
        break;
    case 0x3033:
        // BRAMR controla apenas um chip de Backup RAM separado em $78-$79.
        // As placas comerciais SuperFX suportadas por este core nao possuem
        // esse chip adicional; a Game Pak RAM/bateria em $70-$71 nao e
        // protegida por BRAMR. Portanto, nao alterar m_pRam nem RAN aqui.
        break;
    case 0x3034: m_PBR  = uData & 0x7F; BindProgramBank(); FlushCodeCache(); break;
    case 0x3037: m_CFGR = uData; break;
    case 0x3038: m_SCBR = uData; break;
    case 0x3039: m_CLSR = uData & 1; break;
    case 0x303A:
        {
            // RAN=1 means the GSU owns Game Pak RAM. Before handing the bus
            // back to the S-CPU (RAN 1 -> 0), commit pixel-cache writebacks
            // and the final buffered byte. Otherwise the CPU can read stale
            // bitplanes immediately after ownership changes.
            Bool wasRamOwner = (m_SCMR & 0x08) != 0;
            Bool willReleaseRam = (uData & 0x08) == 0;
            if (wasRamOwner && willReleaseRam)
            {
                PixFlushAll();
                SyncRamBuffer();
            }
            m_SCMR = uData;
        }
        break;
    default: break;
    }
}

//  Execucao
inline void SNGSU::ResetPrefix()
{
    // S/D/Alt1/Alt2/B plus pad are one aligned 8-byte group: a single
    // EE sd clears the whole prefix on the per-opcode retire path.
    typedef Uint64 __attribute__((may_alias)) PrefixGroup;
    *reinterpret_cast<PrefixGroup *>(&m_Sreg) = 0;
}

inline void SNGSU::SetZSfromWord(Uint16 v)
{
    m_ZS = (Int16)v;
}

inline void SNGSU::WriteRegister(Uint8 n, Uint16 val)
{
    n &= 15;
    if (n < 14) { m_R[n] = val; return; }
    if (n == 15)
    {
        // O byte seguinte ja esta no pipeline e sera executado no proximo
        // Step; somente o endereco da proxima prebusca muda agora.
        // All instructions retire with a single PC increment. Keep the
        // delay-slot target unchanged by biasing only the internal PC.
        m_R[15] = (Uint16)(val - 1);
        return;
    }

    m_R[14] = val;
    UpdateRomBuffer();
}

//  Graficos (PLOT / pixel cache)
inline Int32 SNGSU::ScreenBpp() const
{
    switch (m_SCMR & 0x03) {         // MD0-1
    case 0:  return 2;               // 4 cores
    case 3:  return 8;               // 256 cores
    default: return 4;               // 16 cores (1) e reservado (2)
    }
}

// Numero do tile (caractere) que contem o pixel (x,y), conforme a altura
// de tela (SCMR.HT0/HT1).
SNGSU_ALWAYS_INLINE Uint32 SNGSU::PixelTileNo(Uint8 x, Uint8 y) const
{
    const Uint32 cx = x >> 3, cy = y >> 3;
    const Uint32 ht = (m_POR & 0x10)
              ? 3
              : (((m_SCMR >> 4) & 2) | ((m_SCMR >> 2) & 1));
    if (ht < 3)
        return (cx << 4) + (cx * ht << 2) + cy;
    // OBJ layout: four 128x128 quadrants.
    return (((Uint32)y >> 7) << 9) + (((Uint32)x >> 7) << 8)
         + ((cy & 0x0f) << 4) + (cx & 0x0f);
}

// Endereco (offset linear na Game Pak RAM) da linha de bitplanes do tile.
SNGSU_ALWAYS_INLINE Uint32 SNGSU::PixelRowAddr(Uint8 x, Uint8 y, Int32 bpp) const
{
    const Uint32 tile = PixelTileNo(x, y);
    const Uint32 shift = 4 + ((bpp >> 2) != 0) + ((bpp >> 3) != 0);
    return (tile << shift) + ((Uint32)m_SCBR << 10) + (Uint32)(y & 7) * 2;
}

// Descarrega um dos dois caches de pixels para a RAM (bitplanes do SNES).
SNGSU_HOT_TEXT_N(3) void SNGSU::PixFlush(Int32 nCache)
{
    GSU_PROFILE(GSU_PROF_PIXEL_FLUSH);
    nCache &= 1;
    Uint8 flags = m_PixFlags[nCache];
    if (flags == 0) return;

    Uint16 offset = m_PixOffset[nCache];
    Uint8 xbase = (Uint8)(offset << 3);
    Uint8 y = (Uint8)(offset >> 5);
    Int32  bpp = ScreenBpp();
    Uint32 rowAddr = PixelRowAddr(xbase, y, bpp);

    /* Transpose the eight cached colors once. The old loop retested the
       same coverage and color bits for every bitplane (up to 64 pixels). */
    Uint64 planes = SNGSUPackAlignedPixelPlanesMSB(m_PixColor[nCache]);
    const Int32 latency = 6 - (m_CLSR & 1);
    if (flags == 0xFF)
    {
        // Full rows require no RAM read-modify-write. Every plane but
        // the last is synchronously drained by the next buffered write.
        // Keep ROM events and RAM commits in exactly the same order.
        SyncRamBuffer();
        // Common cartridge RAM case: no pending ROM event can observe
        // an intermediate commit, so charge all drained planes at once.
        // Mirroring still applies to every byte, including size-one RAM.
        if (m_RomDelay <= 0 && m_pRamFast)
        {
            m_LastStepClocks += latency * (bpp - 1);
            Uint8 *ram = m_pRamFast;
            const Uint32 mask = m_uRamMask;
            if (bpp == 4)
            {
                // 4bpp polygon rows are common on Super FX. Three writes
                // drain now, the fourth remains pending exactly as before.
                ram[rowAddr & mask] = (Uint8)(planes >> 56);
                ram[(rowAddr + 1) & mask] = (Uint8)(planes >> 48);
                ram[(rowAddr + 16) & mask] = (Uint8)(planes >> 40);
                planes <<= 24;
            }
            else if (bpp == 2)
            {
                ram[rowAddr & mask] = (Uint8)(planes >> 56);
                planes <<= 8;
            }
            else
                for (Int32 b = 0; b < bpp - 1; ++b)
                {
                    ram[(rowAddr + (Uint32)((b >> 1) * 16 + (b & 1))) & mask] = (Uint8)(planes >> 56);
                    planes <<= 8;
                }
#if SNDBG_DEEP
            m_Diag.RamWrites += bpp - 1;
#endif
        }
        else
            for (Int32 b = 0; b < bpp - 1; ++b)
            {
                AdvanceClocks(latency);
                RamWriteByte(rowAddr + (Uint32)((b >> 1) * 16 + (b & 1)),
                             (Uint8)(planes >> 56));
                planes <<= 8;
            }
        const Int32 last = bpp - 1;
        m_RamPendingAddr = rowAddr + (Uint32)((last >> 1) * 16 + (last & 1));
        m_RamPendingData = (Uint8)(planes >> 56);
        m_RamDelay = latency;
        m_RamBufValid = TRUE;
        m_PixFlags[nCache] = 0;
        return;
    }
    const Uint8 coverage = SNGSUPixelCoverage(flags);
    // First RMW may overlap a previous pending write. Each subsequent
    // read waits exactly one bus latency, committing the prior plane
    // before the read (important even for tiny mirrored RAM).
    AdvanceClocks(latency);
    SyncRamBuffer();
    Uint32 addr = rowAddr;
    Uint8 byte;
    if (m_RomDelay <= 0 && m_pRamFast)
    {
        // With the earlier RAM write drained and no ROM event pending,
        // the partial-row RMW has no observer until the final buffered
        // byte. Retain read-after-write ordering even for mirrored RAM.
        m_LastStepClocks += latency * (bpp - 1);
        Uint8 *ram = m_pRamFast;
        const Uint32 mask = m_uRamMask;
        const Uint8 keep = (Uint8)~coverage;
        if (bpp == 4)
        {
            // Sequential RMWs deliberately retain alias ordering even when
            // tiny Game Pak RAM mirrors multiple planes onto one byte.
            Uint32 index = addr & mask;
            ram[index] = (Uint8)((ram[index] & keep) | ((Uint8)(planes >> 56) & coverage));
            index = (addr + 1) & mask;
            ram[index] = (Uint8)((ram[index] & keep) | ((Uint8)(planes >> 48) & coverage));
            index = (addr + 16) & mask;
            ram[index] = (Uint8)((ram[index] & keep) | ((Uint8)(planes >> 40) & coverage));
            addr += 17;
            planes <<= 24;
        }
        else if (bpp == 2)
        {
            const Uint32 index = addr & mask;
            ram[index] = (Uint8)((ram[index] & keep) | ((Uint8)(planes >> 56) & coverage));
            ++addr;
            planes <<= 8;
        }
        else
            for (Int32 b = 0; b < bpp - 1; ++b)
            {
                const Uint32 index = addr & mask;
                ram[index] = (Uint8)((ram[index] & keep) |
                             ((Uint8)(planes >> 56) & coverage));
                addr += 1 + (b & 1) * 14;
                planes <<= 8;
            }
        byte = (Uint8)((ram[addr & mask] & keep) |
                       ((Uint8)(planes >> 56) & coverage));
#if SNDBG_DEEP
        m_Diag.RamWrites += bpp - 1;
#endif
    }
    else
    {
        byte = (Uint8)((RamReadByte(addr) & ~coverage) |
                      ((Uint8)(planes >> 56) & coverage));
        for (Int32 b = 1; b < bpp; ++b)
        {
            AdvanceClocks(latency);
            RamWriteByte(addr, byte);
            addr = rowAddr + (Uint32)((b >> 1) * 16 + (b & 1));
            planes <<= 8;
            byte = (Uint8)((RamReadByte(addr) & ~coverage) |
                           ((Uint8)(planes >> 56) & coverage));
        }
    }
    m_RamPendingAddr = addr;
    m_RamPendingData = byte;
    m_RamDelay = latency;
    m_RamBufValid = TRUE;
    m_PixFlags[nCache] = 0;
}

void SNGSU::PixMovePrimaryToSecondary()
{
    // O hardware espera o secundario terminar antes de reutiliza-lo.
    if (m_PixFlags[1]) PixFlush(1);
#if defined(__GNUC__)
    __builtin_memcpy(__builtin_assume_aligned(m_PixColor[1], 8),
                     __builtin_assume_aligned(m_PixColor[0], 8), 8);
#else
    memcpy(m_PixColor[1], m_PixColor[0], 8);
#endif
    m_PixFlags[1] = m_PixFlags[0];
    m_PixOffset[1] = m_PixOffset[0];
    m_PixFlags[0] = 0;
}

void SNGSU::PixFlushAll()
{
    // O secundario e' sempre o bloco mais antigo.
    if (m_PixFlags[1]) PixFlush(1);
    if (m_PixFlags[0]) PixFlush(0);
}



SNGSU_HOT_TEXT_N(3) void SNGSU::Plot()
{
#if SNDBG_DEEP
    m_Diag.Plots++;
#endif
    Uint8 x = (Uint8)(m_R[1] & 0xFF);
    Uint8 y = (Uint8)(m_R[2] & 0xFF);

    // transparencia (igual ao hardware): por PADRAO (bit transparent=POR.0
    // LIMPO) a cor 0 nao e' desenhada.  Em 8bpp (MD=3) checa a cor inteira
    // (ou so' o low nibble se freezehigh); em 2/4bpp checa o low nibble.
    if (!(m_POR & 0x01))
    {
        Bool skip;
        if ((m_SCMR & 0x03) == 3)
            skip = (m_POR & 0x08) ? ((m_Color & 0x0F) == 0) : (m_Color == 0);
        else
            skip = ((m_Color & 0x0F) == 0);
        if (skip) { m_R[1]++; return; }
    }

    // cor a plotar, com dither (POR.1) -- dither nao se aplica em 8bpp
    Uint8 color = m_Color;
    if ((m_POR & 0x02) && (m_SCMR & 0x03) != 3)
    {
        if (((x ^ y) & 1) != 0) color = (Uint8)(color >> 4);
        color &= 0x0F;
    }

    Uint16 offset = (Uint16)(((Uint16)y << 5) + (x >> 3));
    if (offset != m_PixOffset[0])
    {
        PixMovePrimaryToSecondary();
        m_PixOffset[0] = offset;
    }
    m_PixColor[0][x & 7] = color;
    m_PixFlags[0] |= (Uint8)(1 << (x & 7));
    m_R[1]++;

    if (m_PixFlags[0] == 0xFF)
        PixMovePrimaryToSecondary();
}

SNGSU_HOT_TEXT_N(3) Uint16 SNGSU::Rpix()
{
#if SNDBG_DEEP
    m_Diag.Rpix++;
#endif
    PixFlushAll();                    // RPIX espera ambos antes de ler a RAM
    Uint8 x = (Uint8)(m_R[1] & 0xFF);
    Uint8 y = (Uint8)(m_R[2] & 0xFF);
    Int32 bpp = ScreenBpp();
    Uint32 rowAddr = PixelRowAddr(x, y, bpp);
    Uint16 color = 0;
    SyncRamBuffer();
    AdvanceClocks(bpp * ((m_CLSR & 1) ? 5 : 6));
    const Uint32 shift = 7 - (x & 7);
    if (m_pRamFast)
    {
        const Uint8 *ram = m_pRamFast;
        const Uint32 mask = m_uRamMask;
        if (!mask)
            return ((ram[0] >> shift) & 1) ? (Uint16)((1u << bpp) - 1) : 0;
        // Every plane pair starts on an even address, so with a power-of-two
        // mirror of >=2 bytes neither pair can straddle the physical end.
        color = SNGSUReadPlanePair(ram + (rowAddr & mask), shift);
        if (bpp > 2)
            color |= (Uint16)(SNGSUReadPlanePair(ram + ((rowAddr + 16) & mask), shift) << 2);
        if (bpp == 8)
        {
            color |= (Uint16)(SNGSUReadPlanePair(ram + ((rowAddr + 32) & mask), shift) << 4);
            color |= (Uint16)(SNGSUReadPlanePair(ram + ((rowAddr + 48) & mask), shift) << 6);
        }
    }
    else
        for (Int32 b = 0; b < bpp; b++)
        {
            const Uint32 addr = rowAddr + (Uint32)((b >> 1) * 16 + (b & 1));
            color |= (Uint16)(((RamReadByte(addr) >> shift) & 1) << b);
        }
    return color;
}

// Pipeline de escrita de COLOR (usado por COLOR e GETC), com POR.2/POR.3.
inline void SNGSU::ColorWrite(Uint8 src)
{
    if (m_POR & 0x04)       m_Color = (Uint8)((m_Color & 0xF0) | (src >> 4));   // high-nibble
    else if (m_POR & 0x08)  m_Color = (Uint8)((m_Color & 0xF0) | (src & 0x0F)); // freeze-high
    else                    m_Color = src;
}


// Retire a successor only if its full instruction can begin. Both
// cached and uncached fetches use CodeRead and ordered pending events.
// The eligibility check has no side effects. All fused paths then jump to
// one fetch block inside Step, eliminating the per-successor EE stack frame.
#if SNGSU_LOCAL_PIPELINE
SNGSU_ALWAYS_INLINE Bool SNGSU::CanPairFetch(Int32 remaining, Uint32 retired, Int32 firstClocks, Int32 nextClocks) const
#else
SNGSU_ALWAYS_INLINE Bool SNGSU::CanPairFetch(Int32 remaining, Uint32 retired, Int32 firstClocks) const
#endif
{
    if (remaining <= firstClocks || firstClocks <= 0 ||
#if SNGSU_LOCAL_PIPELINE
        nextClocks <= 0) return FALSE;
#else
        m_PipelineFetchClocks <= 0) return FALSE;
#endif
#if SNDBG_LOG
    if (retired == 2000000u) return FALSE;
#endif
    return TRUE;
}

#if SNDBG_LOG
__attribute__((cold,noinline)) void SNGSU::ReportWatchdog()
{
    // Desenvolvimento: uma captura curta e unica permite identificar o
    // laço real caso algum jogo ainda alcance esta rede de seguranca.
    // Em execucao correta nada e' impresso e nao existe custo de SIO.
    if (!m_WatchdogReported)
    {
        m_WatchdogReported = TRUE;
#if SNDBG_DEEP
        SnesDbgRequestCapture(SNDBG_CAPTURE_CHIP);
#endif
        DLog("[gsu-watchdog] PBR=%02X PC=%04X CBR=%04X PIPE=%02X NEXT=%02X SFR=%02X%02X",
             (unsigned)m_PBR, (unsigned)m_R[15], (unsigned)m_CBR,
             (unsigned)m_Pipeline, (unsigned)RawCodeRead(m_R[15]),
             (unsigned)SfrHigh(), (unsigned)SfrLow());
        DLog("[gsu-watchdog] R0=%04X R1=%04X R2=%04X R3=%04X R4=%04X R5=%04X R6=%04X R7=%04X",
             (unsigned)m_R[0], (unsigned)m_R[1], (unsigned)m_R[2], (unsigned)m_R[3],
             (unsigned)m_R[4], (unsigned)m_R[5], (unsigned)m_R[6], (unsigned)m_R[7]);
        DLog("[gsu-watchdog] R8=%04X R9=%04X R10=%04X R11=%04X R12=%04X R13=%04X R14=%04X R15=%04X",
             (unsigned)m_R[8], (unsigned)m_R[9], (unsigned)m_R[10], (unsigned)m_R[11],
             (unsigned)m_R[12], (unsigned)m_R[13], (unsigned)m_R[14], (unsigned)m_R[15]);
    }
    m_Diag.Watchdogs++;
}
#endif

SNGSU_ALWAYS_INLINE Bool SNGSU::Step(Int32 &remaining, Uint32 &retired, Uint32 &fused, Int32 cacheClocks)
{
#if SNGSU_LOCAL_PIPELINE && !SNDBG_DEEP
    // Keep the prefetched byte/cost in local scalars across the dispatch
    // loop. RAM/ROM events do not change either; only operand fetches and
    // exact kernels need explicit access. Publish before a slice returns.
    Uint8 pipeline = m_Pipeline;
    Int32 pipelineClocks = m_PipelineFetchClocks;
    const auto publishPipeline = [&]() {
        m_Pipeline = pipeline; m_PipelineFetchClocks = pipelineClocks;
    };
    const auto reloadPipeline = [&]() {
        pipeline = m_Pipeline; pipelineClocks = m_PipelineFetchClocks;
    };
#else
#define pipeline m_Pipeline
#define pipelineClocks m_PipelineFetchClocks
    const auto publishPipeline = []() {};
    const auto reloadPipeline = []() {};
#endif
#if SNGSU_LOCAL_PREFIX && !SNDBG_DEEP
    // Prefix state is private to the current slice. The packed local only
    // contains the two register selectors and three latch bits. All event
    // helpers and register writes are independent of these member bytes.
    Uint32 prefix=m_Sreg|(m_Dreg<<4)|(m_bAlt1<<8)|(m_bAlt2<<9)|(m_bB<<10);
    const auto source=[&]() -> Uint8 { return prefix&15; };
    const auto dest=[&]() -> Uint8 { return (prefix>>4)&15; };
    const auto alt1=[&]() { return (prefix&0x100)!=0; };
    const auto alt2=[&]() { return (prefix&0x200)!=0; };
    const auto with=[&]() { return (prefix&0x400)!=0; };
    const auto setSource=[&](Uint8 n) { prefix=(prefix&~15u)|n; };
    const auto setDest=[&](Uint8 n) { prefix=(prefix&~0xf0u)|(n<<4); };
    const auto setWith=[&](Uint8 n) { prefix=(prefix&0x300u)|0x400u|n|(n<<4); };
    const auto setAlt=[&](unsigned v) { prefix=(prefix&~0x400u)|(v<<8); };
    const auto clearPrefix=[&]() { prefix=0; };
    const auto publishDecoder=[&]() {
        publishPipeline();
        m_Sreg=source();m_Dreg=dest();m_bAlt1=alt1();m_bAlt2=alt2();m_bB=with();
    };
    const auto reloadDecoder=[&]() {
        reloadPipeline();
        prefix=m_Sreg|(m_Dreg<<4)|(m_bAlt1<<8)|(m_bAlt2<<9)|(m_bB<<10);
    };
#else
#define source() m_Sreg
#define dest() m_Dreg
#define alt1() m_bAlt1
#define alt2() m_bAlt2
#define with() m_bB
#define setSource(n) m_Sreg=(n)
#define setDest(n) m_Dreg=(n)
#define setWith(n) do { m_Sreg=(n);m_Dreg=(n);m_bB=TRUE; } while(0)
#define setAlt(v) do { m_bB=FALSE;if((v)&1)m_bAlt1=TRUE;if((v)&2)m_bAlt2=TRUE; } while(0)
#define clearPrefix() ResetPrefix()
    const auto publishDecoder=publishPipeline;
    const auto reloadDecoder=reloadPipeline;
#endif
#if SNGSU_LOCAL_ALU && !SNDBG_DEEP
    Int32 zs=m_ZS;
    Bool cy=m_bCY,ov=m_bOV;
    const auto publishFlags=[&]() { m_ZS=zs;m_bCY=cy;m_bOV=ov; };
    const auto reloadFlags=[&]() { zs=m_ZS;cy=m_bCY;ov=m_bOV; };
#else
    const auto publishFlags=[]() {};
    const auto reloadFlags=[]() {};
#endif
#if SNGSU_LOCAL_ALU && !SNDBG_DEEP
    const auto setWordZS=[&](Uint16 v) { zs=(Int16)v; };
    const auto setSpecialZS=[&](Bool zero,Bool sign) {
        zs=(sign?(-2147483647-1):0)|(zero?0:1);
    };
    const auto signFlag=[&]() { return zs<0; };
    const auto zeroFlag=[&]() { return (Uint16)zs==0; };
#else
#define zs m_ZS
#define cy m_bCY
#define ov m_bOV
#define setWordZS(v) SetZSfromWord(v)
#define setSpecialZS(z,s) WriteZS(z,s)
#define signFlag() FlagS()
#define zeroFlag() FlagZ()
#endif
#if SNGSU_LOCAL_PC && !SNDBG_DEEP
    // Architectural R15 is the live prefetch PC. Keep the ordinary fetch
    // and retirement pair in one EE register across the continuous slice.
    Uint16 stepPC=m_R[15];
    const auto publishPC=[&]() {m_R[15]=stepPC;};
    const auto reloadPC=[&]() {stepPC=m_R[15];};
    const auto readReg=[&](Uint8 n)->Uint16 {return n==15?stepPC:m_R[n];};
    const auto writeReg=[&](Uint8 n,Uint16 v) {
        if(n==15)stepPC=(Uint16)(v-1);
        else WriteRegister(n,v);
    };
    const auto pipeByte=[&]() {publishPC();const Uint8 v=Pipe(cacheClocks GSU_PIPE_ARGS);reloadPC();return v;};
    const auto pipeWord=[&]() {publishPC();const Uint16 v=PipeWord(cacheClocks GSU_PIPE_ARGS);reloadPC();return v;};
#else
#define stepPC m_R[15]
#define readReg(n) m_R[n]
#define writeReg(n,v) WriteRegister(n,v)
#define pipeByte() Pipe(cacheClocks GSU_PIPE_ARGS)
#define pipeWord() PipeWord(cacheClocks GSU_PIPE_ARGS)
    const auto publishPC=[]() {};
    const auto reloadPC=[]() {};
#endif
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
    // Read live bytes, not a decoded copy. The proof survives scheduler
    // slices and is invalidated by CACHE/LJMP, reset and bank rebinding.
    // CLOCK may change in between slices: store only the latency delta.
    const Uint8 *lineBytes = m_FetchProofBytes;
#if SNGSU_FETCH_RANGE
    Uint32 proofBase = m_FetchProofLine;
    Uint32 proofLength = proofBase <= 0xffffu
        ? (Uint32)m_FetchProofDelta >> 3 : 0;
    Int32 lineDelta = m_FetchProofDelta & 4;
#else
    Uint32 provedLine = m_FetchProofLine;
    Int32 lineDelta = m_FetchProofDelta;
#endif
#endif
    const auto publishState=[&]() { publishPC();publishDecoder();publishFlags();
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
        m_FetchProofBytes=lineBytes;
#if SNGSU_FETCH_RANGE
        m_FetchProofLine=proofLength?proofBase:0x10000u;
        m_FetchProofDelta=(Int32)(proofLength<<3)|lineDelta;
#else
        m_FetchProofLine=provedLine;m_FetchProofDelta=lineDelta;
#endif
#endif
    };
    const auto reloadState=[&]() { reloadPC();reloadDecoder();reloadFlags();
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
        lineBytes=m_FetchProofBytes;
#if SNGSU_FETCH_RANGE
        proofBase=m_FetchProofLine;
        proofLength=proofBase<=0xffffu?(Uint32)m_FetchProofDelta>>3:0;
        lineDelta=m_FetchProofDelta&4;
#else
        provedLine=m_FetchProofLine;lineDelta=m_FetchProofDelta;
#endif
#endif
    };
#if SNDBG_DEEP
    ++m_Profile.opcode[pipeline];
    GSU_PROFILE(GSUOpStage(pipeline));
#endif
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
    // CPU cache MMIO changes bytes in place and may add validity, but
    // cannot revoke a proven range except through FlushCodeCache.
#if SNGSU_FETCH_RANGE
#define GSU_INVALIDATE_FETCH_PROOF() (proofLength=0)
#else
#define GSU_INVALIDATE_FETCH_PROOF() (provedLine=0x10000u)
#endif
#endif
    Int32 instructionClocks;
    Uint8 op;
#if !SNDBG_DEEP
fetch_normal:
#endif
    {
    const Int32 fetch = pipelineClocks;
    // Invariant: pipelineClocks > 0. Reset seeds 1/2, Restore validates
    // it, CodeRead/Pipe and the JIT key only ever store positive fetch
    // costs. Simple opcodes keep their fetch cost in a host register;
    // timed helpers still update the member when an opcode adds clocks.
    instructionClocks = fetch;
#if SNDBG_DEEP
    m_Diag.Instructions++;
    m_Diag.CurrentJobInstructions++;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
#endif
#if SNDBG_LOG
    // RunCycles() already bounds each slice. A long-running guest program must
    // remain running: an instruction quota is not a hardware STOP or IRQ.
    // Keep the one-shot diagnostic without changing architectural state.
    if (__builtin_expect(++retired == 2000001, 0)) {
        publishState();
        ReportWatchdog();
    }
#endif

    // Pipeline de um byte do GSU: executa o byte que ja estava prebuscado e
    // busca o byte apontado por R15. Uma escrita posterior em R15 conserva
    // esse byte como delay slot e muda somente a proxima origem de fetch.
    AdvanceFetchEvents(fetch);
    op = pipeline;
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
    const Uint16 fetchPC = stepPC;
#if SNGSU_FETCH_RANGE
    const Uint32 delta=(Uint16)(fetchPC-proofBase);
    if(delta<proofLength)
    {
        pipeline=lineBytes[delta];
        pipelineClocks = cacheClocks + lineDelta;
#if SNDBG_LOG
        if (lineDelta) ++m_OutsideFetches;
#endif
#else
    const Uint32 line = fetchPC >> 4;
    if (__builtin_expect(line == provedLine, 1))
    {
        pipeline = lineBytes[fetchPC & 15];
        pipelineClocks = cacheClocks + lineDelta;
#if SNDBG_LOG
        if (lineDelta) ++m_OutsideFetches;
#endif
#endif
    }
    else
    {
        pipeline = CodeRead(fetchPC, pipelineClocks, cacheClocks);
        // The miss path has validated/filled the cache line already. Cost
        // of that first fetch remains intact; reuse only subsequent reads.
        const Uint16 off = (Uint16)(fetchPC - m_CBR);
#if SNGSU_FETCH_RANGE
        proofLength=0;
        if (!(m_CBR & 15))
        {
            if(off<512) {
                // Grow the live-byte proof only over already valid lines.
                // The common fully populated cache needs no bit scanning.
                unsigned start=off&~15u,length=16;
                if(m_CacheValid==~0u) { start=0;length=512; }
                else {
                    // Choose a large proven interval without a per-line
                    // scan or division. Never include an invalid line.
                    const unsigned group=off&~255u;
                    const Uint32 bits=0xffffu<<(group>>4);
                    if((m_CacheValid&bits)==bits){start=group;length=256;}
                    else {
                        const unsigned group=off&~63u;
                        const Uint32 bits=15u<<(group>>4);
                        if((m_CacheValid&bits)==bits){start=group;length=64;}
                    }
                }
                proofBase=(Uint16)(m_CBR+start);proofLength=length;
                lineBytes=m_Cache+start;lineDelta=0;
            } else if(m_CodeFast.base && (m_CodeFast.mask&15)==15) {
                // The mapped power-of-two mirror and the complement of
                // the guest cache are both intervals around this fetch.
                // Intersect them: even backwards branches can reuse a
                // live ROM/RAM pointer, without crossing CBR or a mirror.
                const Uint32 index=fetchPC&m_CodeFast.mask;
                const Uint32 before=index<off-512u?index:off-512u;
                Uint32 after=m_CodeFast.mask+1-index;
                const Uint32 cacheDistance=(Uint16)(m_CBR-fetchPC);
                if(after>cacheDistance)after=cacheDistance;
                proofBase=(Uint16)(fetchPC-before);proofLength=before+after;
                lineBytes=m_CodeFast.base+index-before;lineDelta=4;
            }
        }
#else
        if (!(m_CBR & 15))
        {
            if (off < 512)
            {
                lineBytes = m_Cache + (off & ~15u);
                lineDelta = 0;
                provedLine = line;
            }
            else if (m_CodeFast.base && (m_CodeFast.mask & 15) == 15)
            {
                // The aligned 16-byte span cannot straddle a mapping
                // mirror, and every read observes live program RAM.
                lineBytes = m_CodeFast.base + ((fetchPC & ~15u) & m_CodeFast.mask);
                lineDelta = 4;
                provedLine = line;
            }
        }
#endif
    }
#else
    pipeline = CodeRead(stepPC, pipelineClocks, cacheClocks);
#endif
    }
#if SNDBG_LOG && SNESTICLE_ROMLAB
    ++m_StepOpcode[op];
    ++m_StepPrefix[(m_bAlt1?1:0)|(m_bAlt2?2:0)|(m_bB?4:0)];
    ++m_AuditTrans[m_AuditPrev*256u+op];
    { const Uint16 apc=(Uint16)(stepPC-1); if(m_AuditPc[apc]&&m_AuditPcOp[apc]!=op)++m_Audit[24]; m_AuditPcOp[apc]=op; ++m_AuditPc[apc]; }
    {   // m_Audit: 0 nop,1 nop-after-flow,2 prefix,3 prefix-after-prefix,
        // 4 with-same,5 to-same-dest,6 from-same-src,7 alt-redundant,
        // 8 branch,9 branch-taken (filled below via prev),10 loop,
        // 11 stop,12 getc/getb-rom-wait-op,13 plot,14 delay-nop-pair
        const Uint8 prev=m_AuditPrev;
        const bool isPrefix=(op>=0x20&&op<=0x2F)||(op>=0x3D&&op<=0x3F)||(!m_bB&&((op>=0x10&&op<=0x1F)||(op>=0xB0&&op<=0xBF)));
        const bool prevPrefix=(prev>=0x10&&prev<=0x2F)||(prev>=0xB0&&prev<=0xBF)||(prev>=0x3D&&prev<=0x3F);
        const bool prevFlow=(prev>=0x05&&prev<=0x0F)||prev==0x3C||(prev>=0x98&&prev<=0x9D);
        if(op==0x01){++m_Audit[0]; if(prevFlow)++m_Audit[1];}
        if(isPrefix){++m_Audit[2]; if(prevPrefix)++m_Audit[3];}
        if(op>=0x20&&op<=0x2F&&m_bB&&m_Sreg==(op&15)&&m_Dreg==(op&15))++m_Audit[4];
        if(op>=0x10&&op<=0x1F&&!m_bB&&m_Dreg==(op&15))++m_Audit[5];
        if(op>=0xB0&&op<=0xBF&&!m_bB&&m_Sreg==(op&15))++m_Audit[6];
        if(op==0x3D&&m_bAlt1)++m_Audit[7];
        if(op==0x3E&&m_bAlt2)++m_Audit[7];
        if(op==0x3F&&m_bAlt1&&m_bAlt2)++m_Audit[7];
        if(op>=0x05&&op<=0x0F)++m_Audit[8];
        if(op==0x3C)++m_Audit[10];
        if(op==0x00)++m_Audit[11];
        if(op==0xDF||op==0xEF)++m_Audit[12];
        if(op==0x4C)++m_Audit[13];
        {   // Pattern counters: prev/prev2 skip ALT prefixes only.
            const Uint8 pp=m_PatPrev, pp2=m_PatPrev2;
            const bool alt1=m_bAlt1, alt2=m_bAlt2;
            if(op==0xEF){++m_Pat[0]; if(pp==0xDE)++m_Pat[2]; if(pp==0xDE&&pp2==0xEF)++m_Pat[3];}
            if(op==0xDE&&pp==0xEF)++m_Pat[1];
            if(op==0x9F){ if(alt1)++m_Pat[5]; else ++m_Pat[4]; }
            if(op==0x04){++m_Pat[7]; if(pp==0x9F)++m_Pat[6];}
            if(op>=0x30&&op<=0x3B){ if(alt1)++m_Pat[17]; else ++m_Pat[16]; }
            if(op>=0x40&&op<=0x4B){ if(alt1)++m_Pat[19]; else ++m_Pat[18]; }
            if(op==0x4C){ if(alt1)++m_Pat[24]; else {++m_Pat[23]; if(pp==0x70)++m_Pat[27];} }
            if(op==0x70)++m_Pat[25];
            if(op==0xDF&&!alt1&&!alt2)++m_Pat[26];
            if(op==0x0A&&pp==0x4C)++m_Pat[28];
            if(op>=0x50&&op<=0x5F&&alt2)++m_Pat[31];
            if(op>=0x80&&op<=0x8F){ if(alt1)++m_Pat[33]; else ++m_Pat[32]; }
            if(op==0xC0)++m_Pat[34]; if(op==0x9E)++m_Pat[35];
            if(op==0x4D)++m_Pat[36]; if(op==0x95)++m_Pat[37];
            if(op==0x4F)++m_Pat[38]; if(op==0x03)++m_Pat[39];
            if(op==0x96)++m_Pat[40]; if(op==0x97)++m_Pat[41];
            if(op>=0xA0&&op<=0xAF)++m_Pat[42];
            if(op>=0xF0)++m_Pat[43];
            if(op>=0x98&&op<=0x9D)++m_Pat[44];
            if(op>=0x91&&op<=0x94)++m_Pat[45];
            if(op==0x90)++m_Pat[46]; if(op==0x02)++m_Pat[47];
            if(op>=0x60&&op<=0x6F&&alt1&&alt2)++m_Pat[48]; // CMP
            if(op>=0x05&&op<=0x0F&&pp>=0x60&&pp<=0x6F)++m_Pat[49]; // sub/cmp>branch
            if(op==0x3C){
                ++m_Pat[8];
                const bool taken=(Uint16)(m_R[12]-1)!=0;
                if(taken){
                    ++m_Pat[9];
                    const Uint32 body=(Uint16)((stepPC-1)-m_R[13])+1;
                    ++m_Pat[body<=4?10:body<=8?11:body<=16?12:body<=32?13:14];
                    if(m_R[12]==16)++m_Pat[15];
                    if(pp>=0x30&&pp<=0x3B){++m_Pat[20]; if(pp2>=0x40&&pp2<=0x4B)++m_Pat[21];}
                    if((pp>=0xD0&&pp<=0xDD)||(pp>=0xE0&&pp<=0xED))++m_Pat[22];
                    if(pp==0x04||pp==0x03||pp==0x96)++m_Pat[50]; // shift>LOOP (div-ish)
                    if(pp==0x4C)++m_Pat[51]; // PLOT>LOOP
                }
            }
            if(op<0x3D||op>0x3F){ m_PatPrev2=pp; m_PatPrev=op; }
        }
        m_AuditPrev=op;
    }
#endif
    Uint8 n;
    Bool take; // branch condition, assigned only by branch opcodes
    n = op & 15;
    // Dense opcode dispatch avoids a long chain of range tests on the EE.
    switch (op)
    {
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: // TO Rn / MOVE
    {
        if (!with()) { setDest(n); goto prefix_retire; }
        else       { writeReg(n, readReg(source())); } // MOVE (B): Rn = Rsreg
    }
        break;
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x2F: // WITH Rn (Sreg=Dreg=n, B=1)
    {
#if SNGSU_ISLAND_KERNEL && SNGSU_ISLAND_ENTRY && !SNDBG_DEEP && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
        // Island outer setup: WITH R12 / MOVE R1,R12 / WITH R3 /
        // MOVE R8,R3 / MERGE... Execute the four setup opcodes here
        // and enter the island kernel at MERGE (phase 2), skipping
        // four Step dispatches per outer iteration (~323/f title).
        if (op == 0x2c && pipeline == 0x11 && !alt1() && !alt2() &&
            pipelineClocks == cacheClocks &&
            remaining - instructionClocks >= 15 * cacheClocks &&
            m_pRomFast && m_ROMBR <= 0x5f)
        {
            const Uint16 base = (Uint16)(stepPC + 3);
            if (IslandProof(base) == 3)
            {
                {
                    AdvanceFetchEvents(3 * cacheClocks);
                    m_R[1] = m_R[12];
                    m_R[8] = m_R[3];
                    clearPrefix();
                    pipeline = 0x70;
                    pipelineClocks = cacheClocks;
                    stepPC = (Uint16)(base + 1);
                    publishState();
#if SNDBG_LOG
                    m_Runaway = retired + 3;
                    const Uint32 entryRetired0 = m_Runaway;
#endif
                    const Int32 tail = RunIslandLoop(
                        remaining - instructionClocks - 3 * cacheClocks,
                        (Uint32)cacheClocks, base, FALSE, 2);
                    reloadState();
#if SNDBG_LOG
                    retired = m_Runaway;
                    if (tail != remaining - instructionClocks - 3 * cacheClocks)
                    {
                        ++m_IslandEntryRuns;
                        m_IslandEntryRetired += retired - entryRetired0;
                    }
#endif
                    if (tail > 0) { remaining = tail; goto fetch_normal; }
                    remaining = tail + m_LastStepClocks;
                    publishState();
                    return TRUE;
                }
            }
        }
#endif
        setWith(n);
#if SNGSU_MOVE_PAIR && !SNDBG_DEEP
        // WITH + TO/FROM ordinary register is a complete MOVE/MOVES.
        // Keep the same fetch boundary and pending event order, but
        // bypass a second opcode dispatch. Special destinations and
        // short slices retain the ordinary decoder.
        if (n < 14 && (pipeline & 15) < 14 &&
            ((pipeline >> 4) == 1 || (pipeline >> 4) == 11) &&
            CanPairFetch(remaining, retired, instructionClocks
#if SNGSU_LOCAL_PIPELINE
                , pipelineClocks
#endif
            ))
            goto pair_fetch;
#endif
        goto prefix_retire;
    }
        break;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: // FROM Rn / MOVES
    {
        if (!with()) { setSource(n); goto prefix_retire; }
        else
        {
            Uint16 res = readReg(n);
            writeReg(dest(), res);
            ov = (res & 0x0080) != 0;
            setWordZS(res);
        } // MOVES
    }
        break;
    case 0x3D:
    {
        setAlt(1);
        goto prefix_retire;
    }   // ALT1
        break;
    case 0x3E:
    { setAlt(2); goto prefix_retire; }   // ALT2
        break;
    case 0x3F:
    { setAlt(3); goto prefix_retire; } // ALT3
        break;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: // ADD / ADC / ADD#imm / ADC#imm
    {
#if SNGSU_FILL_EDGE_KERNEL && !SNDBG_DEEP && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
        // Fill edge-step admission: ADD with BCC in the pipeline and
        // the proven 10-byte loop in cache. Refusal (tail unchanged)
        // executes the ADD below exactly as before.
        if (pipeline == 0x0c && !alt1() && !alt2() &&
            pipelineClocks == cacheClocks &&
            remaining - instructionClocks >= 10 * cacheClocks + 64)
        {
            const Uint16 base = (Uint16)(stepPC - 1);
            const Uint32 off = (Uint16)(base - m_CBR);
            if (off <= 501 && IsFillEdgeLoop(off))
            {
                publishState();
#if SNDBG_LOG
                m_Runaway = retired;
#endif
                const Int32 tail = RunFillEdgeLoop(
                    remaining - instructionClocks, (Uint32)cacheClocks, base);
                reloadState();
#if SNDBG_LOG
                retired = m_Runaway;
#endif
                if (tail != remaining - instructionClocks)
                {
                    if (tail > 0) { remaining = tail; goto fetch_normal; }
                    remaining = tail + m_LastStepClocks;
                    publishState();
                    return TRUE;
                }
            }
        }
#endif
        const Uint16 sr = readReg(source());
        Uint32 a = sr;
        Uint32 b = alt2() ? (Uint32)n : (Uint32)readReg(n);
        Uint32 cin = alt1() ? (cy ? 1u : 0u) : 0u;   // ALT1 => ADC
        Uint32 r = a + b + cin;
        cy = (r > 0xFFFF);
        ov = ((~(a ^ b)) & (a ^ r) & 0x8000) != 0;
        Uint16 res = (Uint16)r; setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
    case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: case 0x6F: // SUB / SBC / SUB#imm / CMP
    {
        const Uint16 sr = readReg(source());
        Bool bCmp = (alt1() && alt2());
        Uint32 a = sr;
        Uint32 b = (alt2() && !alt1()) ? (Uint32)n : (Uint32)readReg(n);
        Uint32 cin = (alt1() && !alt2()) ? (cy ? 1u : 0u) : 1u;  // ALT1 => SBC
        Uint32 r = a + ((~b) & 0xFFFF) + cin;
        cy = (r > 0xFFFF);
        ov = ((a ^ b) & (a ^ r) & 0x8000) != 0;
        Uint16 res = (Uint16)r; setWordZS(res);
        if (!bCmp) writeReg(dest(), res);
    }
        break;
    case 0x70: // MERGE
    {
#if SNGSU_ISLAND_KERNEL && SNGSU_ISLAND_ENTRY && !SNDBG_DEEP && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
        // Island-loop entry at MERGE: the delay PLOT already executed
        // in Step and the MERGE fetch already advanced, so the kernel
        // starts mid-iteration (phase 1) instead of after the first
        // taken BPL. Clean prefix proves MERGE writes R0 as encoded.
        if (pipeline == 0x1e && !source() && !dest() && !alt1() && !alt2() &&
            !with() && pipelineClocks == cacheClocks &&
            remaining - instructionClocks >= 10 * cacheClocks &&
            m_pRomFast && m_ROMBR <= 0x5f)
        {
            const Uint16 base = (Uint16)(stepPC - 1);
            const Uint32 proof = IslandProof(base);
            const Bool variant = proof == 2;
            if (proof)
            {
                publishState();
#if SNDBG_LOG
                m_Runaway = retired;
                const Uint32 entryRetired0 = m_Runaway;
#endif
                const Int32 tail = RunIslandLoop(
                    remaining - instructionClocks, (Uint32)cacheClocks,
                    base, variant, 1);
                reloadState();
#if SNDBG_LOG
                retired = m_Runaway;
                if (tail != remaining - instructionClocks)
                {
                    ++m_IslandEntryRuns;
                    m_IslandEntryRetired += retired - entryRetired0;
                }
#endif
                if (tail != remaining - instructionClocks)
                {
                    if (tail > 0) { remaining = tail; goto fetch_normal; }
                    remaining = tail + m_LastStepClocks;
                    publishState();
                    return TRUE;
                }
                // Refused (watchdog boundary): execute MERGE normally.
            }
        }
#endif
        Uint16 res = (Uint16)((m_R[7] & 0xFF00) | ((m_R[8] >> 8) & 0x00FF));
        ov = (res & 0xC0C0) != 0;
        cy = (res & 0xE0E0) != 0;
        setSpecialZS((res & 0xF0F0) != 0, (res & 0x8080) != 0);
        writeReg(dest(), res);
    }
        break;
    case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77: case 0x78:
    case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: // AND / BIC / AND#imm / BIC#imm
    {
        const Uint16 sr = readReg(source());
        Uint16 b = alt2() ? (Uint16)n : readReg(n);
        if (alt1()) b = (Uint16)~b;          // ALT1 => BIC (AND NOT)
        Uint16 res = (Uint16)(sr & b);
        setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0xC0: // HIB (high byte -> low)
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)(sr >> 8);
        zs = (Int8)res;
        writeReg(dest(), res);
    }
        break;
    case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: case 0xC6: case 0xC7: case 0xC8:
    case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF: // OR / XOR / OR#imm / XOR#imm
    {
        const Uint16 sr = readReg(source());
        Uint16 b = alt2() ? (Uint16)n : readReg(n);
        Uint16 res = alt1() ? (Uint16)(sr ^ b) : (Uint16)(sr | b);
        setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x4F: // NOT
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)~sr; setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x4C: // PLOT / RPIX (ALT1)
    {
        m_LastStepClocks = instructionClocks;
        if (alt1()) { Uint16 px = Rpix(); setWordZS(px); writeReg(dest(), px); }
        else if (!SNDBG_DEEP && !(m_POR & 0x03) && (m_Color & 0x0F) &&
                 (Uint16)(((Uint16)(m_R[2] & 0xFF) << 5) + ((m_R[1] & 0xFF) >> 3)) == m_PixOffset[0] &&
                 (m_PixFlags[0] | (Uint8)(1 << (m_R[1] & 7))) != 0xFF)
        {
            // Inline Plot() common case: opaque, no dither, same pixel
            // row, row not completed by this pixel. Identical state.
            m_PixColor[0][m_R[1] & 7] = m_Color;
            m_PixFlags[0] |= (Uint8)(1 << (m_R[1] & 7));
            m_R[1]++;
        }
        else         { Plot(); }
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x4E: // COLOR / CMODE (ALT1)
    {
        const Uint16 sr = readReg(source());
        if (alt1()) m_POR = (Uint8)(sr & 0x1F);     // CMODE: por = Rs & 1Fh
        else         ColorWrite((Uint8)(sr & 0xFF)); // COLOR: color = Rs
    }
        break;
    case 0xEF: // GETB / GETBH / GETBL / GETBS
    {
        m_LastStepClocks = instructionClocks;
        const Uint16 sr = readReg(source());
        Uint8 byte;
        if (!m_bRomRead && !m_RomBufValid) UpdateRomBuffer();
        SyncRomBuffer();
        byte = m_RomBuffer;
        if (alt1() && alt2())               // GETBS (3F): sign-expand
            writeReg(dest(), (Uint16)(Int16)(Int8)byte);
        else if (alt1())                     // GETBH (3D): hi=byte, lo unchanged
            writeReg(dest(), (Uint16)((sr & 0x00FF) | (byte << 8)));
        else if (alt2())                     // GETBL (3E): lo=byte, hi unchanged
            writeReg(dest(), (Uint16)((sr & 0xFF00) | byte));
        else                                  // GETB: zero-expand
            writeReg(dest(), (Uint16)byte);
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x03: // LSR
    {
        const Uint16 sr = readReg(source());
        cy = (sr & 1) != 0;
        Uint16 res = (Uint16)(sr >> 1); setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x04: // ROL
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)((sr << 1) | (cy ? 1 : 0));
        cy = (sr & 0x8000) != 0; setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x96: // ASR / DIV2 (ALT1)
    {
        const Uint16 sr = readReg(source());
        cy = (sr & 1) != 0;
        Uint16 res = (Uint16)(((Int16)sr) >> 1);
        if (alt1() && sr == 0xFFFF) res = 0;  // DIV2 arredonda p/ zero
        setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x97: // ROR
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)((cy ? 0x8000 : 0) | (sr >> 1));
        cy = (sr & 1) != 0; setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x4D: // SWAP (troca bytes)
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)((sr >> 8) | (sr << 8));
        setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x95: // SEX (sign-extend byte)
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)(Int16)(Int8)(sr & 0xFF);
        setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0x9E: // LOB (low byte)
    {
        const Uint16 sr = readReg(source());
        Uint16 res = (Uint16)(sr & 0x00FF);
        zs = (Int8)res;
        writeReg(dest(), res);
    }
        break;
    case 0x9F: // FMULT / LMULT (ALT1)
    {
        m_LastStepClocks = instructionClocks;
        const Uint16 sr = readReg(source());
        // Produto com sinal de Sreg x R6 (32 bits).  FMULT: 16 bits altos ->
        // destino, CY = bit15 do produto.  LMULT (ALT1): alem disso, 16 bits
        // baixos -> R4 antes de escrever o destino (inclusive se Dreg=R4).
        AdvanceClocks(((m_CFGR & 0x20) ? 3 : 7) * cacheClocks);
        Int32  p  = (Int32)(Int16)sr * (Int32)(Int16)m_R[6];
        Uint32 up = (Uint32)p;
        Uint16 hi = (Uint16)(up >> 16);
        if (alt1()) m_R[4] = (Uint16)(up & 0xFFFF);   // LMULT: low 16 -> R4
        writeReg(dest(), hi);
        setWordZS(hi);
        cy = ((up >> 15) & 1) != 0;                 // CY = bit15 do produto
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
    case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F: // MULT / UMULT / +#imm (low 16)
    {
        const Uint16 sr = readReg(source());
        if (!(m_CFGR & 0x20))
        {
            instructionClocks += cacheClocks;
            AdvanceFetchEvents(cacheClocks);
        }
        Int32 r;
        if (alt1()) {                        // UMULT (sem sinal)
            Uint32 b = alt2() ? (Uint32)n : (Uint32)(Uint8)readReg(n);
            r = (Int32)((Uint32)(Uint8)sr * b);
        } else {                              // MULT (com sinal)
            Int32 b = alt2() ? (Int32)n : (Int32)(Int8)readReg(n);
            r = (Int32)(Int8)sr * b;
        }
        Uint16 res = (Uint16)r; setWordZS(res); writeReg(dest(), res);
    }
        break;
    case 0xD1: // INC R1
    {
        const Uint16 value = (Uint16)(m_R[1] + 1);
        m_R[1] = value;
        setWordZS(value);
    }
        break;
    case 0xD0: case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD6: case 0xD7:
    case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: // INC Rn
    {
        Uint16 res = (Uint16)(readReg(n) + 1); setWordZS(res);
        m_R[n] = res;
    }
        break;
    case 0xDE: // INC R14 (ROM address register: refresh prefetch)
    {
        Uint16 res = (Uint16)(m_R[14] + 1); setWordZS(res);
        m_R[14] = res;
        UpdateRomBuffer();
    }
        break;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: case 0xE6: case 0xE7:
    case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: case 0xED: // DEC Rn
    {
        Uint16 res = (Uint16)(readReg(n) - 1); setWordZS(res);
        m_R[n] = res;
    }
        break;
    case 0xEE: // DEC R14
    {
        Uint16 res = (Uint16)(m_R[14] - 1); setWordZS(res);
        m_R[14] = res;
        UpdateRomBuffer();
    }
        break;
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF: // IBT Rn,#imm8 / LMS / SMS
    {
        m_LastStepClocks = instructionClocks;
        if (alt1()) {                        // LMS Rn,(yy): Rn = word[ramb:kk*2]
            Uint16 addr = (Uint16)(pipeByte() * 2);
            Uint16 v = RamLoadTimed<false>(addr, 2 * (cacheClocks + 4));
            m_LastRamAddr = addr;
            writeReg(n, v);
        } else if (alt2()) {                 // SMS (yy),Rn: word[ramb:kk*2] = Rn
            Uint16 addr = (Uint16)(pipeByte() * 2);
            RamWriteWord(addr, readReg(n)); m_LastRamAddr = addr;
        } else {                              // IBT Rn,#imm8 (sign-extend)
            Uint8 imm = pipeByte();
            writeReg(n, (Uint16)(Int16)(Int8)imm);
        }
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0xF0: case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: case 0xF7:
    case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE: case 0xFF: // IWT Rn,#imm16 / LM / SM
    {
        m_LastStepClocks = instructionClocks;
        if (alt1()) {                        // LM Rn,(hilo)
            Uint16 addr = pipeWord();
            Uint16 v = RamLoadTimed<false>(addr, 2 * (cacheClocks + 4));
            m_LastRamAddr = addr;
            writeReg(n, v);
        } else if (alt2()) {                 // SM (hilo),Rn
            Uint16 addr = pipeWord();
            RamWriteWord(addr, readReg(n)); m_LastRamAddr = addr;
        } else {                              // IWT Rn,#imm16
            Uint16 value = pipeWord();
            writeReg(n, value);
        }
        instructionClocks = m_LastStepClocks;
    }
        break;
    // Dispatch each condition directly rather than using a second
    // jump table after fetching the displacement. Pipe cannot change ALU
    // flags, so evaluating the condition before the fetch is equivalent.
    case 0x05: take = TRUE;               goto branch;
    case 0x06: take = (signFlag() == ov);    goto branch;
    case 0x07: take = (signFlag() != ov);    goto branch;
    case 0x08: take = !zeroFlag();              goto branch;
    case 0x09: take =  zeroFlag();              goto branch;
    case 0x0A: take = !signFlag();              goto branch;
    case 0x0B: take =  signFlag();              goto branch;
    case 0x0C: take = !cy;             goto branch;
    case 0x0D: take =  cy;             goto branch;
    case 0x0E: take = !ov;             goto branch;
    case 0x0F: take =  ov;
    branch:
    {
        m_LastStepClocks = instructionClocks;
        const Int8 disp = (Int8)pipeByte();
        instructionClocks = m_LastStepClocks;
#if SNDBG_DEEP
        m_Diag.Branches++;
        if (take) m_Diag.BranchesTaken++;
#endif
#if SNDBG_LOG && SNESTICLE_ROMLAB
        if (take) ++m_Audit[9];
#endif
#if SNGSU_ISLAND_KERNEL && !SNDBG_DEEP && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
        if (take && op == 0x0a && pipeline == 0x4c &&
            (disp == -8 || disp == -10) &&
            !source() && !dest() && !alt1() && !alt2() && !with() &&
            pipelineClocks == cacheClocks &&
            remaining - instructionClocks >= 24 * cacheClocks &&
            m_pRomFast && m_ROMBR <= 0x5f)
        {
            const Uint16 base = (Uint16)(stepPC + disp);
            const Uint32 proof = IslandProof(base);
            if (disp == -10 ? proof == 2 : (proof == 1 || proof == 3))
            {
                publishState();
#if SNDBG_LOG
                m_Runaway = retired;
#endif
                const Int32 tail = RunIslandLoop(
                    remaining - instructionClocks, (Uint32)cacheClocks,
                    base, disp == -10);
                reloadState();
#if SNDBG_LOG
                retired = m_Runaway;
#endif
                if (tail > 0) { remaining = tail; goto fetch_normal; }
                remaining = tail + m_LastStepClocks;
                publishState();
                return TRUE;
            }
        }
#endif
        if (take) stepPC = (Uint16)(stepPC + disp - 1);
        goto retire_flow;                    // Bxx preserves ALT/TO/FROM/WITH
    }
        break;
    case 0x3C: // LOOP (delay slot)
    {
        m_R[12] = (Uint16)(m_R[12] - 1);
        setWordZS(m_R[12]);
        if (m_R[12] != 0) stepPC = (Uint16)(m_R[13] - 1);
#if SNDBG_DEEP
        m_Diag.Branches++;
        if (m_R[12] != 0) m_Diag.BranchesTaken++;
#endif
#if SNDBG_LOG && SNESTICLE_ROMLAB && SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
        // Audit 40..43: Doom-plot LOOP sightings by R12 after decrement
        // (0/1/2/3+) when the delay slot is PLOT; 44: signature match.
        if (pipeline == 0x4c)
        {
            ++m_Audit[40 + (m_R[12] >= 3 ? 3 : m_R[12])];
            const Uint32 doff = (Uint16)(m_R[13] - m_CBR);
            if (doff < 512 && IsDoomPlotLoop(doff)) ++m_Audit[44];
        }
#endif
#if SNGSU_CACHED_BLOCKS && SNGSU_STRUCTURAL && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
        // A taken LOOP can reach a known cached kernel *inside* a long
        // scheduler slice. Enter at the prefetched delay slot rather than
        // interpreting the rest of the loop until the next CPU boundary.
        // Only the two exact, measured signatures merit this extra check.
        if ((Uint16)(m_R[12] - 1) >= 2 && m_R[12] &&
            pipelineClocks == cacheClocks &&
            remaining - instructionClocks >= 4 * cacheClocks &&
            (pipeline == 0xd1 || pipeline == 0x4c ||
             (pipeline >= 0x30 && pipeline <= 0x3b)
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
                || (pipeline >= 0xd0 && pipeline <= 0xdb)
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
                || pipeline == 0xda
#endif
            ))
        {
            const Uint32 off = (Uint16)(m_R[13] - m_CBR);
            const Uint32 width = pipeline == 0xd1 ? 4u : 2u;
            if (off <= 512u - width &&
                (m_CacheValid & (1u << (off >> 4))) &&
                (m_CacheValid & (1u << ((off + width - 1) >> 4))))
            {
                const Uint8 *const code = m_Cache + off;
                const bool store = width == 4 && !m_RomDelay && m_pRamFast &&
                    remaining - instructionClocks >= 2 * (cacheClocks == 1 ? 10 : 14) &&
                    code[0] == 0x31 && code[1] == 0xd1 && code[2] == 0x3c && code[3] == 0xd1;
                // LOOP;STW(Rn) repeated store, admitted mid-slice at
                // the delay slot (previously slice-entry only). Same
                // guards as RunExactCachedKernel: clean R0 source, no
                // ALT1, no pending ROM event, fast RAM mapped.
                const bool repeated = width == 2 && pipeline >= 0x30 &&
                    pipeline <= 0x3b && code[0] == 0x3c &&
                    code[1] == pipeline && !m_RomDelay && m_pRamFast &&
                    source() == 0 && !alt1() &&
                    remaining - instructionClocks >=
                        2 * cacheClocks + (cacheClocks == 1 ? 5 : 6);
                const bool plot = width == 2 && code[0] == 0x3c && code[1] == 0x4c
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
                    && pipeline == 0x4c
#endif
                    ;
#if SNGSU_PLOT_SPAN_KERNEL && !SNDBG_DEEP
                const Uint32 spanK = (pipeline == 0x4c && code[0] == 0x4c)
                    ? PlotSpanLoopWidth(off) : 0;
                const bool spanplot = spanK &&
                    remaining - instructionClocks >=
                        (Int32)(2 * (spanK + 2) * cacheClocks);
#else
                const Uint32 spanK = 0;
                const bool spanplot = false;
#endif
#if SNGSU_TEXTURE_KERNEL && !SNDBG_DEEP
                const bool texture = pipeline == 0x4c && code[0] == 0x70 &&
                    remaining - instructionClocks >= 11 * cacheClocks && IsTextureLoop(off);
#else
                const bool texture = false;
#endif
#if SNGSU_ROM_COPY_KERNEL && !SNDBG_DEEP
                const bool copy = pipeline == 0xd1 && code[0] == 0xef &&
                    remaining - instructionClocks >= 9 * cacheClocks + 24 && IsRomCopyLoop(off);
#else
                const bool copy = false;
#endif
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
                const bool edge = pipeline >= 0xd0 && pipeline <= 0xdb &&
                    code[0] >= 0x20 && code[0] <= 0x2b &&
                    remaining - instructionClocks >= 10 * cacheClocks &&
                    !HasBusEvents() && IsEdgeLoop(off,pipeline);
#else
                const bool edge = false;
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
                const bool ldw = pipeline == 0xda && code[0] == 0x41 &&
                    remaining - instructionClocks >= 10 * cacheClocks + 12 &&
                    IsLdwLoop(off);
#else
                const bool ldw = false;
#endif
#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
                const bool doomplot = pipeline == 0x4c && code[0] == 0x4e &&
                    remaining - instructionClocks >= 6 * cacheClocks &&
                    IsDoomPlotLoop(off);
#else
                const bool doomplot = false;
#endif
                if (store || repeated || plot || texture || copy || edge || ldw || doomplot || spanplot)
                {
                    // Publish exactly the state after LOOP, before the
                    // slot fetch. The existing kernels own all subsequent
                    // events, clocks, clipping and terminal branch guards.
                    clearPrefix();
                    ++stepPC;
                    m_LastStepClocks = instructionClocks;
#if SNDBG_LOG
                    m_Runaway = retired;
#endif
                    const Int32 budget = remaining - instructionClocks;
                    publishState();
                    const Int32 tail =
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
                        edge ? RunEdgeLoop(budget,cacheClocks) :
#endif
#if SNGSU_ROM_COPY_KERNEL && !SNDBG_DEEP
                        copy ? RunRomCopyLoop(budget, cacheClocks) :
#endif
#if SNGSU_TEXTURE_KERNEL && !SNDBG_DEEP
                        texture ? RunTextureLoop(budget, cacheClocks) :
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
                        ldw ? RunLdwLoop(budget, cacheClocks, 0) :
#endif
#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
                        doomplot ? RunDoomPlotLoop(budget, cacheClocks) :
#endif
#if SNGSU_PLOT_SPAN_KERNEL && !SNDBG_DEEP
                        spanplot ? RunPlotSpanKernel(budget, cacheClocks, spanK) :
#endif
                        store ? RunExactStoreKernel(budget, 3, cacheClocks)
                        : repeated ? RunRepeatedStoreKernel(budget, cacheClocks,
                                                            pipeline & 15, TRUE)
                        : RunExactPlotKernel(budget, cacheClocks, TRUE);
                    reloadState();
#if SNDBG_LOG
                    retired = m_Runaway;
#endif
                    if (tail != budget)
                    {
                        // Kernel already debited its own work. Preserve
                        // Step's caller contract (one final clock debit).
#if !SNDBG_DEEP
                        if (tail > 0) { remaining = tail; goto fetch_normal; }
#endif
                        remaining = tail + m_LastStepClocks;
                    }
                    // A refused kernel still retired LOOP normally.
                    publishState();
                    return TRUE;
                }
            }
        }
#endif
        // Execute INC in the delay slot, fetching from the resolved target
        // (or the fall-through address) before incrementing R1.
        if ((pipeline == 0xd1 || pipeline == 0x4c || pipeline == 0x01) &&
            CanPairFetch(remaining, retired, instructionClocks
#if SNGSU_LOCAL_PIPELINE
                , pipelineClocks
#endif
            ))
        {
            goto pair_fetch;
        }
        clearPrefix();
        goto retire_flow;
    }
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
    case 0x38: case 0x39: case 0x3A: case 0x3B: // STW (Rn) / STB (Rn) [ALT1]
    {
        m_LastStepClocks = instructionClocks;
        Uint16 addr = readReg(n);
        if (alt1()) RamBufferWrite(RamLinear(addr), (Uint8)(readReg(source()) & 0xFF)); // STB
        else RamWriteWord(addr, readReg(source())); // STW
        m_LastRamAddr = addr;
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
    case 0x48: case 0x49: case 0x4A: case 0x4B: // LDW (Rn) / LDB (Rn) [ALT1]
    {
        m_LastStepClocks = instructionClocks;
        Uint16 addr = readReg(n);
        const Int32 latency = cacheClocks + 4;
        if (alt1()) writeReg(dest(), RamLoadTimed<true>(addr, latency)); // LDB
        else writeReg(dest(), RamLoadTimed<false>(addr, 2 * latency)); // LDW
        m_LastRamAddr = addr;
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x90: // SBK (escreve no ultimo end. RAM)
    {
        m_LastStepClocks = instructionClocks;
        RamWriteWord(m_LastRamAddr, readReg(source()));
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x91: case 0x92: case 0x93: case 0x94: // LINK #n
    {
        m_R[11] = (Uint16)(stepPC + (op & 0x0F));
    }
        break;
    case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: // JMP Rn / LJMP Rn (delay slot)
    {
#if SNDBG_DEEP
        m_Diag.Jumps++;
#endif
        if (alt1()) {                         // LJMP: R15=Rsreg, PBR=Rn
            m_PBR = (Uint8)(readReg(n) & 0x7F);
            BindProgramBank();
            stepPC = readReg(source());
            m_CBR = (Uint16)(stepPC & 0xFFF0);
            FlushCodeCache();
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
            GSU_INVALIDATE_FETCH_PROOF();
#endif
        } else {                               // JMP: R15=Rn
            stepPC = readReg(n);
        }
        --stepPC; // bias for the single retirement increment
        clearPrefix();
        goto retire_flow;
    }
    case 0xDF: // GETC / RAMB / ROMB
    {
        m_LastStepClocks = instructionClocks;
        if (alt1() && alt2())
        {
            SyncRomBuffer();
            m_ROMBR = (Uint8)(readReg(source()) & 0x7F);  // ROMB
        }
        else if (alt2()) {     // RAMB: espera a escrita antes de trocar de banco
            SyncRamBuffer();
            m_RAMBR = (Uint8)(readReg(source()) & 0x01);
        }
        else
        {
            if (!m_bRomRead && !m_RomBufValid) UpdateRomBuffer();
            SyncRomBuffer();
            ColorWrite(m_RomBuffer);                                    // GETC
        }
        instructionClocks = m_LastStepClocks;
    }
        break;
    case 0x02: // CACHE
    {
        Uint16 next = (Uint16)(stepPC & 0xFFF0);
        // Keep existing cache lines when the aligned base has not changed.
        if (next != m_CBR) {
            m_CBR = next; FlushCodeCache();
#if SNGSU_HOT_FETCH && !SNDBG_DEEP
            GSU_INVALIDATE_FETCH_PROOF();
#endif
        }
    }
        break;
    case 0x00: // STOP
    {
#if SNDBG_LOG
        m_Diag.Stops++;
#endif
        m_bGo = FALSE;
        // IRQ ao SNES so' se NAO mascarado em CFGR.irq (bit7).  Igual hardware
        // /bsnes: instructionSTOP so' levanta irq quando cfgr.irq==0.  Setar
        // incondicionalmente (versao antiga) era espurio e quebrava o boot.
        if (!(m_CFGR & 0x80)) m_bIrq = TRUE;
        m_POR = 0;
        pipeline = 0x01;                    // proxima partida inicia por NOP
        clearPrefix();
        stepPC++;
        m_LastStepClocks = instructionClocks;
        publishState();
        return FALSE; // STOP is the only opcode that clears GO
    }
    case 0x01: // NOP
        clearPrefix();
        goto prefix_retire;
    }

    clearPrefix();
    goto retire_pc;
// Prefixes now share the ordinary retirement path. The non-deep decoder
// already stays inside Step across successive instructions; a second
// speculative pair-fetch duplicated timing checks and dispatch work.
prefix_retire:
    goto retire_pc;

pair_fetch:
    {
        // The prior instruction has retired logically but not incremented
        // R15. Its successor fetch sees the resolved PC, exactly as before.
        remaining -= instructionClocks;
        const Uint16 pc = (Uint16)(stepPC + 1);
        op = pipeline;
#if SNDBG_LOG
        ++fused;
#endif
        const Int32 clocks = pipelineClocks;
        instructionClocks = clocks;
        AdvanceFetchEvents(clocks);
#if SNDBG_DEEP
        ++m_Profile.opcode[op];
#endif
        pipeline = CodeRead<true>(pc, pipelineClocks, cacheClocks);
        stepPC = pc;
#if SNDBG_LOG
        ++retired;
#endif
#if SNDBG_DEEP
        ++m_Diag.Instructions;
        ++m_Diag.CurrentJobInstructions;
        if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
            m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
#endif
#if SNGSU_MOVE_PAIR && !SNDBG_DEEP
        // The only additional pair_fetch caller is WITH followed by
        // TO/FROM < R14, so neither register access has a bus side effect.
        if ((op >> 4) == 1)
        {
            m_R[op & 15] = m_R[source()];
            clearPrefix();
            goto retire_pc;
        }
        if ((op >> 4) == 11)
        {
            const Uint16 res = m_R[op & 15];
            m_R[dest()] = res;
            ov = (res & 0x0080) != 0;
            setWordZS(res);
            clearPrefix();
            goto retire_pc;
        }
#endif
        if (op == 0xd1)
        {
            const Uint16 value = (Uint16)(m_R[1] + 1);
            m_R[1] = value;
            setWordZS(value);
        }
        else if (op == 0x4c)
        {
            clearPrefix();
            m_LastStepClocks = instructionClocks;
            Plot();
            instructionClocks = m_LastStepClocks;
        }
        clearPrefix(); // LOOP/delay-slot path does not chain another pair
        goto retire_flow;
    }
retire_flow:
// Slice-only admission deliberately leaves the remaining budget in Step
// after a native miss, avoiding per-branch hint/cooldown bookkeeping.
// The guest branch, prefetch and retirement below are unchanged.
#if SNGSU_JIT_ACTIVE && !SNGSU_JIT_SLICE_ONLY
    // At control-flow boundaries, prefer a matching compiled entry.
    // Wide admission may probe an unhinted cold site with enough budget.
    {
        const Int32 branchBudget=remaining-instructionClocks;
        if(branchBudget>=(SNGSU_JIT_FULL?4:24)) { // short budgets cannot profit from dispatch (FULL: coverage first)
            const Uint16 target=(Uint16)(stepPC+1);
            Uint32 flowToken=LookupJitHint(target,pipeline,branchBudget);
            if(flowToken) {
                // Token readiness bits (requirements&7) reject leaves whose
                // RAM/ROM pending state cannot pass the native guards, and
                // a guard failure parks the hint in cooldown instead of
                // re-entering the dispatcher at every flow boundary.
                const unsigned ready=((!m_RamDelay||m_RamBufValid)?1u:0u)|
                    ((!m_RomDelay&&m_RomBufValid)?2u:0u)|(!m_RomDelay?4u:0u);
                if(((flowToken>>29)&ready)!=((flowToken>>29)&7u)) flowToken=0;
            }
            bool hot=flowToken!=0;
#if SNGSU_JIT_WIDE
            // Cold admission bookkeeping is sampled 1-in-64 flow
            // boundaries; hot hints above stay exact and unsampled.
            if(!hot && branchBudget>=(SNGSU_JIT_FULL?4:24) && pipeline!=0 && pipeline!=2 &&
               ((SNGSU_JIT_FULL && (!SNGSU_JIT_AGG || (SNGSU_JIT_AGG_FULL && !SNGSU_JIT_AGG_FULL_SAMPLE))) || ((++jitFlowProbeTick)&((1u<<SNGSU_JIT_AGG_PROBE_SHIFT)-1u))==0)) {
                if(jitBranchHot[JitPcSlot(target)]<248) jitBranchHot[JitPcSlot(target)]+=8;
                if(SNGSU_JIT_FULL && SNGSU_JIT_AGG_FULL && SNGSU_JIT_AGG_FULL_FASTNEG &&
                   jitCooldown[JitPcSlot(target)]) {
                    // Negative cache hit: stay in Step instead of paying
                    // the dispatcher round-trip for a known refusal.
                    --jitCooldown[JitPcSlot(target)];
                }
                else if(SNGSU_JIT_FULL) { jitBranchAdmission=true; hot=true; }
                else if(!jitHint[JitPcSlot(target)] && jitValidationActive &&
                   branchBudget>=(jitBranchHot[JitPcSlot(target)]>=64?24:40)) {
                    Uint8 &cooldown=jitCooldown[JitPcSlot(target)];
                    if(cooldown) --cooldown;
                    else { jitBranchAdmission=true; hot=true; }
                }
            }
#endif
            if(hot) {
                jitPendingToken=flowToken;
                ++stepPC;
                m_LastStepClocks = instructionClocks;
                publishState();
                return TRUE;
            }
        }
    }
#endif
retire_pc:

    // Every instruction retires with one increment. Taken branches and
    // explicit R15 writes bias their target by -1 above, preserving the
    // prefetched delay slot and the exact externally visible PC.
    stepPC++;
#if !SNDBG_DEEP
    // Keep the normal retirement path in the same decoder. A single
    // legacy Run(1) still has zero budget and cannot enter another opcode.
    // Deep mode retains its per-opcode profiling scope.
    if (remaining > instructionClocks)
    {
        remaining -= instructionClocks;
        goto fetch_normal;
    }
#endif
    m_LastStepClocks = instructionClocks;
    publishState();
    return TRUE;
}

// Shared decoder body above; with options disabled these names expand
// directly to the original architectural member access and helper ABI.
#undef stepPC
#undef readReg
#undef writeReg
#undef pipeByte
#undef pipeWord
#undef pipeline
#undef pipelineClocks
#undef GSU_PIPE_ARGS
#undef GSU_INVALIDATE_FETCH_PROOF
#undef source
#undef dest
#undef alt1
#undef alt2
#undef with
#undef setSource
#undef setDest
#undef setWith
#undef setAlt
#undef clearPrefix
#undef zs
#undef cy
#undef ov
#undef setWordZS
#undef setSpecialZS
#undef signFlag
#undef zeroFlag



// Legacy Run() must not inline a second copy of the whole Step decoder:
// on the EE that duplicate (11 KB) evicts the hot RunActiveCycles Step
// from the 16 KB I-cache even when the JIT never enters a leaf.
__attribute__((noinline)) SNGSU_COLD_TEXT Bool SNGSU::StepOnce(Int32 &remaining,Uint32 &retired,Uint32 &fused,Int32 cacheClocks)
{
    return Step(remaining,retired,fused,cacheClocks);
}

void SNGSU::Run(Int32 nInstructions)
{
    // API mantida para as bancadas host-side e chamadas legadas que pedem
    // quantidade de instrucoes, nao uma fatia temporal.
    const Int32 cacheClocks = 2 - (m_CLSR & 1);
    Int32 single = 0; // legacy API must retire exactly one opcode per call
    Uint32 retired = m_Runaway, fused = 0;
    if (m_bGo)
        while (nInstructions-- > 0)
            if (!StepOnce(single, retired, fused, cacheClocks)) break;
#if SNDBG_LOG
    m_Runaway = retired;
    m_FusedInstructions += fused;
#endif
    if (!m_bGo)
        SyncRamBuffer();
}

// Register-resident, cached-loop backend. Only collapse complete, taken
// iterations whose three (or two) fetched bytes are already cached.
// Nothing is generated at runtime: we revalidate bytes on every entry,
// retire exact guest clocks, and retain Step for every other instruction.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunCachedLoop(Int32 remaining)
{
#if SNGSU_CACHED_BLOCKS
    const Uint32 clock = 2u - (m_CLSR & 1u);
    if (remaining < (Int32)(clock * 4) ||
        m_PipelineFetchClocks != (Int32)clock || HasBusEvents())
        return remaining;
    const Uint8 first = m_Pipeline;
    const Uint16 pc = m_R[15];
    const Uint16 target = m_R[13];
    if (target != (Uint16)(pc - 1)) return remaining;
    const Uint32 off = (Uint16)(target - m_CBR);
    const Bool hasInc = first >= 0xD0 && first <= 0xDB;
    if (!hasInc && first != 0x3C) return remaining;
    const Uint32 width = hasInc ? 3 : 2;
    // A single bit test covers every fetch, including the return target.
    // Cache line edges are handled by the reference interpreter.
    if (off >= 512 || (off & 15) + width > 16 ||
        !(m_CacheValid & (1u << (off >> 4))) || m_Cache[off] != first)
        return remaining;
    if (hasInc && m_Cache[off + 1] != 0x3C) return remaining;
    const Uint8 slot = m_Cache[off + width - 1];
    const Bool slotInc = slot >= 0xD0 && slot <= 0xDB;
    if (slot != 0x01 && !slotInc) return remaining;
    const Uint32 cost = clock * width;
    // R12=0 wraps to FFFF. Leave the final non-taken iteration to Step.
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    Uint32 iterations = hasInc ? ((clock == 1) ? (Uint32)remaining / 3u : (Uint32)remaining / 6u)
                               : (Uint32)remaining >> ((clock == 1) ? 1 : 2);
    if (iterations > taken) iterations = taken;
#if SNDBG_LOG
    // The ordinary decoder must observe the watchdog opcode boundary.
    if (m_Runaway <= 2000000u)
    {
        const Uint32 budget = 2000000u - m_Runaway;
        const Uint32 limit = hasInc ? budget / 3u : budget >> 1;
        if (iterations > limit) iterations = limit;
    }
    // Preserve unsigned retirement wrap semantics in the reference path.
    if (iterations * width > 0xffffffffu - m_Runaway) return remaining;
#endif
    if (iterations < 2) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    // The compiler keeps these scalar values in EE integer registers.
    // At this boundary no guest read/write or IRQ can observe a partial
    // loop. R12, PC, cache, prefix and the final Z/S remain exact.
    const Uint32 bodyReg = first & 15;
    const Uint32 slotReg = slot & 15;
    if (hasInc) m_R[bodyReg] = (Uint16)(m_R[bodyReg] + iterations);
    if (slotInc) m_R[slotReg] = (Uint16)(m_R[slotReg] + iterations);
    m_R[12] = (Uint16)(m_R[12] - iterations);
    SetZSfromWord(slotInc ? m_R[slotReg] : m_R[12]);
    ResetPrefix();
    m_LastStepClocks = clock;
    const Uint32 retired = iterations * width;
#if SNDBG_LOG
    m_Runaway += retired;
    m_BlockInstructions += retired;
    ++m_BlockRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    if (hasInc) m_Profile.opcode[first] += iterations;
    m_Profile.opcode[0x3c] += iterations;
    m_Profile.opcode[slot] += iterations;
    m_Diag.Branches += iterations;
    m_Diag.BranchesTaken += iterations;
#endif
    return remaining - (Int32)(iterations * cost);
#else
    return remaining;
#endif
}


// Two measured hot byte sequences, selected only from valid live cache.
// The store kernel accepts all four pipeline rotations, not just LOOP.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunExactCachedKernel(Int32 remaining, Uint32 off,
                                      Uint32 distance, Uint32 clock)
{
    // The slice gate verified the anchor, cache line, clock and count.
    const Uint8 *code = m_Cache + off;
#if SNGSU_TEXTURE_KERNEL && !SNDBG_DEEP
    if (!distance && m_Pipeline == 0x4c && code[0] == 0x70 &&
        remaining >= (Int32)(11 * clock) && IsTextureLoop(off))
        return RunTextureLoop(remaining, clock);
#endif
#if SNGSU_ROM_COPY_KERNEL && !SNDBG_DEEP
    if (!distance && m_Pipeline == 0xd1 && code[0] == 0xef &&
        remaining >= (Int32)(9*clock+24) && IsRomCopyLoop(off))
        return RunRomCopyLoop(remaining,clock);
#endif
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
    if(!distance && m_Pipeline>=0xd0 && m_Pipeline<=0xdb &&
       code[0]>=0x20 && code[0]<=0x2b && remaining>=(Int32)(10*clock) &&
       !HasBusEvents() && IsEdgeLoop(off,m_Pipeline))
        return RunEdgeLoop(remaining,clock);
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
    if (((!distance && m_Pipeline == 0xda) ||
         (distance == 1 && m_Pipeline == 0x41)) &&
        code[0] == 0x41 && IsLdwLoop(off))
        return RunLdwLoop(remaining, clock, distance);
#endif
#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
    if (!distance && m_Pipeline == 0x4c &&
        remaining >= (Int32)(6 * clock) && IsDoomPlotLoop(off))
        return RunDoomPlotLoop(remaining, clock);
#endif
#if SNGSU_PLOT_SPAN_KERNEL && !SNDBG_DEEP
    if (!distance && m_Pipeline == 0x4c && !m_bAlt1 && code[0] == 0x4c)
    {
        const Uint32 k = PlotSpanLoopWidth(off);
        if (k && remaining >= (Int32)(2 * (k + 2) * clock))
            return RunPlotSpanKernel(remaining, clock, k);
    }
#endif
    if (code[0] == 0x3c)
    {
        if (off > 510 || !(m_CacheValid & (1u << ((off + 1) >> 4))))
            return remaining;
        const Uint8 slot = code[1];
        if (!(distance == 1 && m_Pipeline == 0x3c) &&
            (distance || m_Pipeline != slot || m_bAlt1))
            return remaining;
        if (slot == 0x4c) return RunExactPlotKernel(remaining, clock, distance == 0);
        if (slot >= 0x30 && slot <= 0x3b && !m_RomDelay && m_pRamFast &&
            (distance || m_Sreg == 0))
            return RunRepeatedStoreKernel(remaining, clock, slot & 15, distance == 0);
        return remaining;
    }
    if (off > 508 || m_RomDelay || !m_pRamFast ||
        !(m_CacheValid & (1u << ((off + 3) >> 4))))
        return remaining;
    const Uint32 anchor = (distance + 3) & 3u;
    static const Uint8 storeLoop[] = {0x31, 0xd1, 0x3c, 0xd1};
    if (code[anchor] != m_Pipeline || memcmp(code, storeLoop, sizeof(storeLoop)))
        return remaining;
    // Only the store-first rotation sees the incoming prefix: anchors
    // 1/3 start with INC R1 and anchor 2 with LOOP, both of which
    // consume/discard prefixes in Step, so their STW is always the
    // clean word store of R0 this kernel performs.
    if (!anchor && (m_Sreg != 0 || m_bAlt1)) return remaining;
    return RunExactStoreKernel(remaining, anchor, clock);
}

// LOOP/STW(Rn) writes the same value to the same address every time.
// No ROM event or guest read can observe the intermediate copies. Preserve
// initial pending write, final low byte, final high-byte latch, and all clocks.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunRepeatedStoreKernel(Int32 remaining, Uint32 clock, Uint8 reg, Bool slotFirst)
{
    const Int32 latency = clock == 1 ? 5 : 6;
    const Int32 before = (Int32)(slotFirst ? clock : 2 * clock);
    const Int32 after = (Int32)(slotFirst ? clock : 0);
    const Int32 firstWait = m_RamDelay > before ? m_RamDelay - before : 0;
    const Int32 finalDelay = latency - after;
    const Int32 steadyWait = finalDelay > before ? finalDelay - before : 0;
    const Int32 firstCost = (Int32)(2 * clock) + latency + firstWait;
    const Int32 steadyCost = (Int32)(2 * clock) + latency + steadyWait;
    if (remaining < firstCost) return remaining;
    Uint32 loops = 1 + (Uint32)(remaining - firstCost) / (Uint32)steadyCost;
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    if (loops > taken) loops = taken;
#if SNDBG_LOG
    if (m_Runaway <= 2000000u && loops > (2000000u - m_Runaway) / 2)
        loops = (2000000u - m_Runaway) / 2;
    if (loops > (0xffffffffu - m_Runaway) / 2)
        loops = (0xffffffffu - m_Runaway) / 2;
#endif
    if (!loops) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    Uint8 *const ram = m_pRamFast;
    const Uint32 mask = m_uRamMask;
    const Bool oldWrite = m_RamDelay > 0 && m_RamBufValid;
    if (oldWrite) ram[m_RamPendingAddr & mask] = m_RamPendingData;
    const Uint16 addr = m_R[reg];
    Uint16 value = m_R[0];
    if (addr & 1) value = (Uint16)((value >> 8) | (value << 8));
    const Uint32 linear = RamLinear((Uint16)(addr & 0xfffe));
    // For multiple iterations the penultimate high byte has completed.
    // Size-one RAM deliberately aliases the following final low write.
    if (loops > 1) ram[(linear + 1) & mask] = (Uint8)(value >> 8);
    ram[linear & mask] = (Uint8)value;
    m_LastRamAddr = addr;
    m_RamPendingAddr = linear + 1;
    m_RamPendingData = (Uint8)(value >> 8);
    m_RamDelay = finalDelay;
    m_RamBufValid = TRUE;
    m_R[12] = (Uint16)(m_R[12] - loops);
    SetZSfromWord(m_R[12]);
    ResetPrefix();
    m_LastStepClocks = slotFirst ? (Int32)clock :
        (Int32)clock + latency + (loops == 1 ? firstWait : steadyWait);
#if SNDBG_LOG
    const Uint32 retired = loops * 2;
    m_Runaway += retired;
    m_BlockInstructions += retired; ++m_BlockRuns;
    m_WideBlockInstructions += retired; ++m_WideBlockRuns;
    m_StoreBlockInstructions += retired; ++m_StoreBlockRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    m_Diag.Branches += loops; m_Diag.BranchesTaken += loops;
    m_Diag.RamWrites += 2 * loops - 1 + oldWrite;
    m_Profile.opcode[0x3c] += loops;
    m_Profile.opcode[0x30 + reg] += loops;
#endif
    return remaining - firstCost - (Int32)(loops - 1) * steadyCost;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunExactStoreKernel(Int32 remaining, Uint32 anchor, Uint32 clock)
{
    const Int32 latency = (Int32)clock + 4;
    const Int32 before = (Int32)(((4 - anchor) & 3u) + 1) * (Int32)clock;
    const Int32 firstWait = m_RamDelay > before ? m_RamDelay - before : 0;
    // The four fetches consume 4 or 8 clocks. The final byte is still
    // pending for one clock at the next store in fast mode and is ready
    // in slow mode, regardless of the entry rotation.
    const Int32 steadyWait = 2 - (Int32)clock;
    const Int32 finalDelay = latency - 4 * (Int32)clock + before;
    const Int32 firstCost = 4 * (Int32)clock + latency + firstWait;
    const Int32 steadyCost = clock == 1 ? 10 : 14;
    if (remaining < firstCost) return remaining;
    // With four cached fetches per iteration, steady cost is exactly
    // 10 (fast GSU) or 14 (slow GSU). Avoid a variable division on EE.
    const Uint32 extra = (Uint32)(remaining - firstCost);
    Uint32 loops = 1 + (clock == 1 ? extra / 10u : extra / 14u);
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    if (loops > taken) loops = taken;
#if SNDBG_LOG
    if (m_Runaway <= 2000000u && loops > (2000000u - m_Runaway) / 4)
        loops = (2000000u - m_Runaway) / 4;
    if (loops > (0xffffffffu - m_Runaway) / 4)
        loops = (0xffffffffu - m_Runaway) / 4;
#endif
    if (!loops) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    Uint8 *const ram = m_pRamFast;
    const Uint32 mask = m_uRamMask;
    const Uint32 bank = (Uint32)(m_RAMBR & 1) << 16;
    const Bool oldWrite = m_RamDelay > 0 && m_RamBufValid;
    if (oldWrite) ram[m_RamPendingAddr & mask] = m_RamPendingData;
    // R1 advances twice per iteration. Its parity is invariant, including
    // 16-bit wrap, so byte order needs to be selected only once.
    const Uint32 preInc = anchor == 0 ? 0 : anchor == 1 ? 2 : 1;
    Uint16 addr = (Uint16)(m_R[1] + preInc);
    Uint16 value = m_R[0];
    if (addr & 1) value = (Uint16)((value >> 8) | (value << 8));
    const Uint8 lo = (Uint8)value, hi = (Uint8)(value >> 8);
    // The next store always drains the previous high byte. No ROM event
    // or guest read can observe an earlier commit inside this verified
    // block. Separate the last store so the inner loop has no latch test.
    Uint32 complete = loops - 1;
    const Uint32 alignedAddr = addr & 0xfffeu;
    const Uint32 index = (bank | alignedAddr) & mask;
    if (complete && complete <= ((0x10000u - alignedAddr) >> 1) &&
        complete <= ((mask + 1 - index) >> 1))
    {
        // The common span fits in one physical run. Skip mirror and bank
        // splitting and leave the last word to the pending-byte path.
        SNGSUStoreCompleteWords(ram + index, complete, value);
        addr = (Uint16)(addr + complete * 2);
    }
    else if (mask)
    {
        // Even addresses and a power-of-two mirror guarantee complete
        // words cannot cross the physical boundary. Split at guest wrap
        // as well: a bank bit must never change as R1 wraps.
        while (complete)
        {
            const Uint32 index = (bank | (addr & 0xfffeu)) & mask;
            Uint32 span = (0x10000u - (addr & 0xfffeu)) >> 1;
            const Uint32 mirrorSpan = ((mask - index) >> 1) + 1;
            if (span > mirrorSpan) span = mirrorSpan;
            if (span > complete) span = complete;
            if (span == 1) {
                ram[index] = lo;
                ram[index + 1] = hi;
            } else SNGSUStoreCompleteWords(ram + index, span, value);
            addr = (Uint16)(addr + span * 2);
            complete -= span;
        }
    }
    else if (complete)
    {
        // All bytes alias: only the last completed high byte survives.
        ram[0] = hi;
        addr = (Uint16)(addr + complete * 2);
    }
    const Uint32 linear = bank | (addr & 0xfffeu);
    ram[linear & mask] = lo;
    if (!finalDelay) ram[(linear + 1) & mask] = hi;
    m_LastRamAddr = addr;
    m_RamPendingAddr = linear + 1;
    m_RamPendingData = hi;
    m_RamDelay = finalDelay;
    m_RamBufValid = finalDelay != 0;
    m_R[1] = (Uint16)(m_R[1] + loops * 2);
    m_R[12] = (Uint16)(m_R[12] - loops);
    SetZSfromWord(anchor == 3 ? m_R[12] : m_R[1]);
    ResetPrefix();
    m_LastStepClocks = (Int32)clock;
    if (anchor == 1)
        m_LastStepClocks += latency + (loops == 1 ? firstWait : steadyWait);
#if SNDBG_LOG
    const Uint32 retired = loops * 4;
    m_Runaway += retired;
    m_BlockInstructions += retired; ++m_BlockRuns;
    m_WideBlockInstructions += retired; ++m_WideBlockRuns;
    m_StoreBlockInstructions += retired; ++m_StoreBlockRuns;
    m_ExactStoreInstructions += retired; ++m_ExactStoreRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    m_Diag.Branches += loops; m_Diag.BranchesTaken += loops;
    m_Diag.RamWrites += loops * 2 + oldWrite - (finalDelay != 0);
    m_Profile.opcode[0x31] += loops;
    m_Profile.opcode[0xd1] += loops * 2;
    m_Profile.opcode[0x3c] += loops;
#endif
    return remaining - firstCost - (Int32)(loops - 1) * steadyCost;
}

// Collapse only the interior of a sequential pixel row. The final pixel
// (which can flush the secondary cache) always uses the original Plot.
inline Uint32 SNGSU::PlotInterior(Uint32 maxPairs, Bool decR12)
{
    if (maxPairs < 2 || m_RomDelay || (!SNGSU_PLOT_SPANS && m_RamDelay)) return 0;
    const Uint8 x = (Uint8)m_R[1], y = (Uint8)m_R[2];
    const Uint32 start = x & 7;
    const Uint16 offset=(Uint16)(((Uint16)y << 5) + (x >> 3));
    const Uint8 prefix=(Uint8)((1u << start)-1);
    const bool newRow=m_PixOffset[0]!=offset;
    Uint32 n=7-start;
#if SNGSU_PLOT_SPANS
    // A new row or a completed row transfers the primary cache as
    // before. Only batch the transfer when it cannot flush secondary
    // pixels to RAM. Arbitrary holes before X are OK; a later set bit
    // could complete the primary early, so keep that case scalar.
    if(newRow && m_PixFlags[1])return 0;
    const Uint8 previous=newRow ? 0 : m_PixFlags[0];
    const Uint8 secondary=newRow ? m_PixFlags[0] : m_PixFlags[1];
    if(previous & ~prefix)return 0;
    if(!secondary || previous!=prefix)++n;
#else
    if(newRow || m_PixFlags[0]!=prefix)return 0;
#endif
    if (n > maxPairs) n = maxPairs;
    if (n < 2) return 0;
#if SNGSU_PLOT_SPANS
    if(newRow) { PixMovePrimaryToSecondary(); m_PixOffset[0]=offset; }
#endif
    Uint8 even = m_Color, odd = m_Color;
    if ((m_POR & 2) && (m_SCMR & 3) != 3)
    {
        even = (Uint8)((y & 1) ? m_Color >> 4 : m_Color & 15);
        odd = (Uint8)((y & 1) ? m_Color & 15 : m_Color >> 4);
    }
    SNGSUFillAlignedPixelSpan(m_PixColor[0], start, n, even, odd);
#if SNGSU_PLOT_SPANS
    m_PixFlags[0] |= (Uint8)(((1u << n)-1) << start);
    if(m_PixFlags[0]==255)PixMovePrimaryToSecondary(); // proven no flush
#else
    m_PixFlags[0] = (Uint8)((1u << (start + n)) - 1);
#endif
    m_R[1] = (Uint16)(m_R[1] + n);
    if (decR12) m_R[12] = (Uint16)(m_R[12] - n);
#if SNDBG_DEEP
    m_Diag.Plots += n;
#endif
    return n;
}

#if SNGSU_TEXTURE_KERNEL && !SNDBG_DEEP
// A cached raster loop: generate a texture address with MERGE/AND/ADD,
// advance two register accumulators, fetch its color, then LOOP/PLOT.
// Decode the register operands from live cache. Reject PC, counter and
// ROM address destinations that would change the assumed control flow.
Bool SNGSU::IsTextureLoop(Uint32 off) const
{
    if (off > 501 || !(m_CacheValid & (1u << (off >> 4))) ||
        !(m_CacheValid & (1u << ((off + 10) >> 4)))) return FALSE;
    const Uint8 *c = m_Cache + off;
    return c[0] == 0x70 && c[1] >= 0x71 && c[1] <= 0x7e &&
        c[2] == 0x1e && c[3] >= 0x50 && c[3] <= 0x5e &&
        c[4] >= 0x20 && c[4] <= 0x2b && c[5] >= 0x50 && c[5] <= 0x5e &&
        c[6] >= 0x20 && c[6] <= 0x2b && c[7] >= 0x50 && c[7] <= 0x5e &&
        c[8] == 0xdf && c[9] == 0x3c && c[10] == 0x4c;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunTextureLoop(Int32 remaining, Uint32 clock)
{
    if (m_Sreg || m_Dreg || m_bAlt1 || m_bAlt2 || m_bB ||
        m_Pipeline != 0x4c || m_R[15] != m_R[13] || !m_R[12] ||
        !m_pRom || !m_uRomSize) return remaining;
    const Uint8 *c = m_Cache + (Uint16)(m_R[13] - m_CBR);
    const unsigned maskReg=c[1]&15, baseReg=c[3]&15;
    const unsigned xReg=c[4]&15, xStep=c[5]&15, yReg=c[6]&15, yStep=c[7]&15;
    Uint32 retired=0;
    // Neither the ROM bank nor pixel mode changes inside this signature.
    // R1/R2 *can* be accumulator destinations, so keep X/Y live.
    const FastRomBank romMap = m_ROMBR < 0x60 ? m_FastRomBank[m_ROMBR] :
        FastRomBank{NULL, 0};
    const Uint8 skipMask = (m_POR & 1) ? 0 :
        (((m_SCMR & 3) == 3 && !(m_POR & 8)) ? 0xff : 0x0f);
    const Bool dither = (m_POR & 2) && (m_SCMR & 3) != 3;
    // Advance only over instructions without bus effects. If two events
    // overlap, maintain the reference's ROM-before-RAM order per fetch.
    const auto advance = [&](unsigned count) {
        while (count && m_RomDelay && m_RamDelay) {
            AdvanceFetchEvents((Int32)clock); --count;
        }
        if (count) AdvanceFetchEvents((Int32)(count * clock));
    };
    while (m_R[12] > 1 && remaining >= (Int32)(11*clock))
    {
#if SNDBG_LOG
        if (m_Runaway <= 2000000u && 2000000u-m_Runaway < retired+11) break;
        if (0xffffffffu-m_Runaway < retired+11) break;
#endif
        m_LastStepClocks=(Int32)clock;
        AdvanceFetchEvents((Int32)clock);
        // Transparent pixels and incomplete hits in the primary row
        // do not flush the pixel cache or incur a RAM wait.
        const Uint8 x = (Uint8)m_R[1], y = (Uint8)m_R[2];
        const Uint8 flags = m_PixFlags[0] | (1u << (x & 7));
        if (skipMask && !(m_Color & skipMask)) ++m_R[1];
        else if ((Uint16)(((Uint16)y << 5) + (x >> 3)) == m_PixOffset[0] &&
                 flags != 0xff)
        {
            Uint8 color = m_Color;
            if (dither) color = (Uint8)((color >> (((x ^ y) & 1) * 4)) & 15);
            m_PixColor[0][x & 7] = color;
            m_PixFlags[0] = flags;
            ++m_R[1];
        }
        else Plot();
        ++retired;
        remaining-=m_LastStepClocks;
        // Only publish a different pipeline on partial exit. Full
        // iterations always return to the incoming delay-PLOT boundary.
        if (remaining <= (Int32)(9*clock))
        {
            m_Pipeline=0x70;
            m_R[15]=(Uint16)(m_R[13]+1);
            break;
        }
        advance(4); // MERGE, AND, TO, ADD -> R14
        m_R[0]=(Uint16)(((m_R[7]&0xff00)|(m_R[8]>>8)) & m_R[maskReg]);
        m_R[14]=(Uint16)(m_R[0]+m_R[baseReg]);
        // R14 starts a 5/6-clock asynchronous read. Five following
        // fetches always drain it (5 or 10 clocks). With no pending RAM
        // commit, nothing can observe or modify the ROM byte before GETC.
        // Preserve the full latch state; aliased ROM/RAM with an active
        // write and irregular ROM maps use the original ordered path.
        const Bool directRom = romMap.base && !m_RamDelay;
        if (!directRom) UpdateRomBuffer();
        m_R[xReg]=(Uint16)(m_R[xReg]+m_R[xStep]);
        const Uint32 a=m_R[yReg], b=m_R[yStep], sum=a+b;
        m_R[yReg]=(Uint16)sum;
        m_bCY=sum>0xffffu;
        m_bOV=((~(a^b))&(a^sum)&0x8000)!=0;
        if (directRom)
        {
            m_RomPendingBank = m_ROMBR;
            m_RomPendingAddr = m_R[14];
            m_RomBuffer = romMap.base[m_R[14] & romMap.mask];
            m_RomBufValid = TRUE;
            m_RomDelay = 0;
            m_bRomRead = FALSE;
            ColorWrite(m_RomBuffer);
        }
        else
        {
            advance(5); // WITH, ADD, WITH, ADD, GETC
            ColorWrite(m_RomBuffer);
            AdvanceFetchEvents((Int32)clock); // LOOP
        }
        --m_R[12]; SetZSfromWord(m_R[12]);
        m_LastStepClocks=(Int32)clock;
        remaining-=(Int32)(10*clock);
        retired+=10;
    }
#if SNDBG_LOG
    if (retired) {
        m_Runaway+=retired; m_TextureRetired+=retired; ++m_TextureRuns;
        m_BlockInstructions+=retired; ++m_BlockRuns;
    }
#endif
    return remaining;
}
#endif

#if SNGSU_ISLAND_KERNEL && !SNDBG_DEEP
// Exact kernel for the Yoshi's Island title raster loop (and its variant):
//   PLOT(delay) MERGE TO R14 ADD Rn WITH R8 SUB Rn GETC BPL -8
//   PLOT(delay) MERGE TO R14 ADD Rn WITH R8 ADD Rn FROM Rn SUB R8 GETC BPL -10
// Admission happens on the taken BPL in Step, with the delay-slot PLOT in
// the pipeline and R15 at MERGE. Every fetch clock, ROM/RAM pending event,
// flag, prefix and exit boundary below mirrors the scalar Step sequence;
// only dispatch/fetch decoding of the proven bytes is removed. The final
// not-taken iteration (including its delay PLOT) is executed here only
// when the budget proves Step would execute it too.
Bool SNGSU::IsIslandLoop(Uint32 off, Bool variant) const
{
    const Uint32 width = variant ? 11u : 9u;
    if (off > 512u - width || !(m_CacheValid & (1u << (off >> 4))) ||
        !(m_CacheValid & (1u << ((off + width - 1) >> 4)))) return FALSE;
    const Uint8 *c = m_Cache + off;
    // Operand registers are cached at entry, so they must be ones the
    // loop itself never writes (not R0/R1/R2/R7/R8/R14/R15).
    const auto stable = [](Uint8 op) {
        const Uint8 r = op & 15;
        return r == 3 || r == 4 || r == 5 || r == 6 || r >= 9;
    };
    if (c[0] != 0x70 || c[1] != 0x1e || c[2] < 0x50 || c[2] > 0x5d ||
        !stable(c[2]) || c[3] != 0x28) return FALSE;
    if (!variant)
        return c[4] >= 0x60 && c[4] <= 0x6d && stable(c[4]) && c[5] == 0xdf &&
               c[6] == 0x0a && c[7] == 0xf8 && c[8] == 0x4c;
    return c[4] >= 0x50 && c[4] <= 0x5d && stable(c[4]) &&
           c[5] >= 0xb0 && c[5] <= 0xbd && stable(c[5]) &&
           c[6] == 0x68 && c[7] == 0xdf && c[8] == 0x0a &&
           c[9] == 0xf6 && c[10] == 0x4c;
}


#if SNGSU_ISLAND_KERNEL && !SNDBG_DEEP
Uint32 SNGSU::IslandProof(Uint16 base)
{
#if SNGSU_ADMISSION_PROOF
    const Uint32 key = (Uint32)base | ((Uint32)m_CBR << 16);
    if (key == m_IslandProofKey && m_IslandProofEpoch == m_CacheEpoch)
        return m_IslandProofCode;
#endif
    const Uint32 off = (Uint16)(base - m_CBR);
    Uint32 code = 0;
    if (off < 512)
    {
        if (IsIslandLoop(off, TRUE)) code = 2;
        else if (IsIslandLoop(off, FALSE))
        {
            code = 1;
            if (off >= 4)
            {
                const Uint8 *c = m_Cache + off - 4;
                if (c[0] == 0x2c && c[1] == 0x11 && c[2] == 0x23 && c[3] == 0x18)
                    code = 3;
            }
        }
    }
#if SNGSU_ADMISSION_PROOF
    m_IslandProofKey = key;
    m_IslandProofEpoch = m_CacheEpoch;
    m_IslandProofCode = code;
#endif
    return code;
}
#endif

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunIslandLoop(Int32 remaining, Uint32 clock,
                                               Uint16 base, Bool variant,
                                               Uint32 phase)
{
    const Uint8 *c = m_Cache + (Uint16)(base - m_CBR);
    const Uint16 addReg = m_R[c[2] & 15];
    const Uint16 subReg = variant ? 0 : m_R[c[4] & 15];
    const Uint16 varAdd = variant ? m_R[c[4] & 15] : 0;
    const Uint16 varFrom = variant ? m_R[c[5] & 15] : 0;
    const Uint16 mergeHi = (Uint16)(m_R[7] & 0xff00);
    Uint16 r0 = m_R[0], r8 = m_R[8], r14 = m_R[14];
    Int32 zs = m_ZS;
    Bool cy = m_bCY, ov = m_bOV;
    Uint32 retired = 0;
    const Int32 iterClocks = (variant ? 11 : 9) * (Int32)clock;
    const Int32 romWaitMax = (variant || clock == 2) ? 0 : 2;
    // Fast event path (clock=1, no pending RAM write at entry): the ROM
    // latency sequence is fixed per iteration (R14 write, 3 or 5 fetches,
    // GETC wait of 2 or 0), so the byte can be read directly from the
    // fast ROM map and the delay state published arithmetically instead
    // of AdvancePendingClocks/RomReadByte calls per iteration. A PLOT
    // flush can create a RAM delay mid-run; segments then fall back to
    // AdvanceFetchEvents until it drains, preserving event order.
    const Bool fastEvents = clock == 1 && m_pRomFast && !m_RamDelay && !m_RomDelay;
    const FastRomBank romMap = m_FastRomBank[m_ROMBR];
#if SNGSU_PLOT_HOIST
    // POR and R2 (Y) cannot change inside this kernel: only R0/R1/R8/R14
    // and COLOR are written, and Plot() never writes POR/R2.
    const Bool plotPorFast = !(m_POR & 0x03);
    const Uint16 plotYBase = (Uint16)((m_R[2] & 0xff) << 5);
#endif
    const auto plot = [&]() {
        // Step's inline PLOT common case, else the full Plot().
#if SNGSU_PLOT_HOIST
        if (plotPorFast && (m_Color & 0x0f) &&
            (Uint16)(plotYBase + ((m_R[1] & 0xff) >> 3)) == m_PixOffset[0] &&
#else
        if (!(m_POR & 0x03) && (m_Color & 0x0f) &&
            (Uint16)(((Uint16)(m_R[2] & 0xff) << 5) + ((m_R[1] & 0xff) >> 3)) == m_PixOffset[0] &&
#endif
            (m_PixFlags[0] | (Uint8)(1 << (m_R[1] & 7))) != 0xff)
        {
            m_PixColor[0][m_R[1] & 7] = m_Color;
            m_PixFlags[0] |= (Uint8)(1 << (m_R[1] & 7));
            m_R[1]++;
        }
        else Plot();
    };
    // Entry phases 1/2 start at MERGE with the delay PLOT already
    // executed in Step (phase 1) or not yet fetched (phase 2, slice
    // entry with MERGE in the pipeline). The first partial iteration
    // debits iterClocks-(phase==1?2:1)*clock and retires one opcode
    // fewer in phase 1, where Step already counted the MERGE fetch.
    Uint32 firstPhase = phase;
    for (;;)
    {
#if SNDBG_LOG
        if (m_Runaway <= 2000000u && 2000000u - m_Runaway < retired + 11)
        { if (firstPhase) return remaining; break; }
        if (0xffffffffu - m_Runaway < retired + 11)
        { if (firstPhase) return remaining; break; }
#endif
        if (firstPhase)
        {
            // Refuse without touching state: the canonical exit below
            // publishes the delay-PLOT boundary, which is not where a
            // MERGE entry stands. Callers pre-check the budget, so
            // this only fires on the watchdog boundary.
            if (remaining < iterClocks - (Int32)((firstPhase == 1 ? 2 : 1) * clock)
                            + (Int32)clock + romWaitMax)
                return remaining;
            if (firstPhase == 2) AdvanceFetchEvents((Int32)clock);
        }
        else
        {
        if (remaining < iterClocks + (Int32)clock + romWaitMax) break;
        // Delay-slot PLOT: fetch advance, then plot with the color the
        // previous GETC latched.
        AdvanceFetchEvents((Int32)clock);
        m_LastStepClocks = (Int32)clock;
        plot();
        remaining -= m_LastStepClocks;
        ++retired;
        if (remaining < iterClocks - (Int32)clock + romWaitMax)
        {
            // Budget spent inside PLOT flush waits: publish the exact
            // next prefetched MERGE and let Step continue.
            m_R[0] = r0; m_R[8] = r8; m_R[14] = r14;
            m_ZS = zs; m_bCY = cy; m_bOV = ov;
            ResetPrefix();
            m_Pipeline = 0x70;
            m_PipelineFetchClocks = (Int32)clock;
            m_R[15] = (Uint16)(base + 1);
#if SNDBG_LOG
            m_Runaway += retired; m_IslandRetired += retired; ++m_IslandRuns;
            m_BlockInstructions += retired; ++m_BlockRuns;
#endif
            return remaining;
        }
        }
        // MERGE, TO R14, ADD Rn fetches. No ROM event is pending here
        // (GETC synced it); a RAM pixel write may still be draining.
        // Entry phases already advanced the MERGE fetch.
        if (!fastEvents || m_RamDelay)
            AdvanceFetchEvents((Int32)((firstPhase ? 2 : 3) * clock));
        r0 = (Uint16)(mergeHi | ((r8 >> 8) & 0xff));
        {
            const Uint32 sum = (Uint32)r0 + addReg;
            r14 = (Uint16)sum;
            cy = sum > 0xffffu;
            ov = ((~(r0 ^ addReg)) & (r0 ^ sum) & 0x8000) != 0;
            zs = (Int16)r14;
        }
        m_R[14] = r14;
        if (fastEvents && !m_RamDelay)
        {
            m_RomPendingBank = m_ROMBR;
            m_RomPendingAddr = r14;
            m_RomDelay = 5;
            m_bRomRead = TRUE;
            // WITH/SUB/GETC fetches drain 3 (main) or 5 (variant).
            m_RomDelay = variant ? 0 : 2;
            if (variant)
            {
                m_RomBuffer = romMap.base[r14 & romMap.mask];
                m_RomBufValid = TRUE;
                m_bRomRead = FALSE;
            }
        }
        else
        {
            UpdateRomBuffer();
            AdvanceFetchEvents((Int32)((variant ? 5 : 3) * clock));
        }
        if (!variant)
        {
            const Uint32 a = r8, b = subReg;
            const Uint32 r = a + ((~b) & 0xffff) + 1;
            r8 = (Uint16)r;
            cy = r > 0xffffu;
            ov = ((a ^ b) & (a ^ r) & 0x8000) != 0;
            zs = (Int16)r8;
        }
        else
        {
            // ADD Rn flags are overwritten by SUB below; only R8 matters.
            r8 = (Uint16)(r8 + varAdd);
            // FROM Rn is a prefix here (ADD cleared B): SUB R8 computes
            // R0 = Rn - R8 and owns the flags BPL tests.
            const Uint32 a = varFrom, b = r8;
            const Uint32 r = a + ((~b) & 0xffff) + 1;
            r0 = (Uint16)r;
            cy = r > 0xffffu;
            ov = ((a ^ b) & (a ^ r) & 0x8000) != 0;
            zs = (Int16)r0;
        }
        if (m_RomDelay > 0)
        {
            remaining -= m_RomDelay;
            if (fastEvents && !m_RamDelay)
            {
                m_RomDelay = 0;
                m_RomBuffer = romMap.base[r14 & romMap.mask];
                m_RomBufValid = TRUE;
                m_bRomRead = FALSE;
            }
            else AdvanceFetchEvents(m_RomDelay);
        }
#if SNGSU_PLOT_HOIST
        if (!(m_POR & 0x0c)) m_Color = m_RomBuffer;
        else ColorWrite(m_RomBuffer);
#else
        ColorWrite(m_RomBuffer);
#endif
        // BPL fetch + displacement fetch.
        if (!fastEvents || m_RamDelay)
            AdvanceFetchEvents((Int32)(2 * clock));
        remaining -= iterClocks - (Int32)clock
                     - (Int32)(firstPhase == 1 ? clock : 0);
        retired += (variant ? 9 : 7) - (firstPhase == 1 ? 1 : 0);
        firstPhase = 0;
        if (zs < 0)
        {
            // Not taken: the delay PLOT still executes (budget proved
            // above), then Step owns the fall-through byte.
            AdvanceFetchEvents((Int32)clock);
            m_Pipeline = CodeRead((Uint16)(base + (variant ? 11 : 9)),
                                  m_PipelineFetchClocks, (Int32)clock);
            m_LastStepClocks = (Int32)clock;
            plot();
            remaining -= m_LastStepClocks;
            ++retired;
            m_R[0] = r0; m_R[8] = r8; m_R[14] = r14;
            m_ZS = zs; m_bCY = cy; m_bOV = ov;
            ResetPrefix();
            m_R[15] = (Uint16)(base + (variant ? 12 : 10));
#if SNDBG_LOG
            m_Runaway += retired; m_IslandRetired += retired; ++m_IslandRuns;
            m_BlockInstructions += retired; ++m_BlockRuns;
#endif
            return remaining;
        }
    }
    // Budget (or watchdog) exit before the delay PLOT: pipeline and R15
    // are exactly where the taken BPL left them.
    m_R[0] = r0; m_R[8] = r8; m_R[14] = r14;
    m_ZS = zs; m_bCY = cy; m_bOV = ov;
    ResetPrefix();
    m_Pipeline = 0x4c;
    m_PipelineFetchClocks = (Int32)clock;
    m_R[15] = base;
    m_LastStepClocks = (Int32)(2 * clock);
#if SNDBG_LOG
    if (retired) {
        m_Runaway += retired; m_IslandRetired += retired; ++m_IslandRuns;
        m_BlockInstructions += retired; ++m_BlockRuns;
    }
#endif
    return remaining;
}
#endif



#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
// Exact kernel for the Yoshi's Island title word-copy loop:
//   LDW (R1)  STW (R10)  INC R1  INC R1  INC R10  LOOP  INC R10 (delay)
// (audit PCs $C732-$C737 + delay $C738, R13=$C732, ~1,673 iterations/f
// in the heavy title window). Each taken unit below is the delay slot
// plus the six body opcodes; with SNGSU_LDW_FINAL the final not-taken
// unit (R12==1) and its trailing delay slot also run here. Admission requires the proven cache
// bytes, fast RAM mapped and no ROM event pending (a ROM prefetch would
// drain inside the LDW/STW waits; refusing keeps every exit boundary
// identical to Step). A pending RAM write is drained exactly where
// Step drains it: during the delay/LDW fetches, or as the LDW wait.
// Clocks per taken unit: 7 fetches + LDW latency 2*(clock+4) + STW
// latency (clock+4) = 10*clock+12, plus any initial RAM-write wait.
// CY/OV are untouched by every opcode in the loop; Z/S end as LOOP's.
Bool SNGSU::IsLdwLoop(Uint32 off) const
{
    if (off > 505 || !(m_CacheValid & (1u << (off >> 4))) ||
        !(m_CacheValid & (1u << ((off + 6) >> 4)))) return FALSE;
    const Uint8 *c = m_Cache + off;
    return c[0] == 0x41 && c[1] == 0x3a && c[2] == 0xd1 && c[3] == 0xd1 &&
           c[4] == 0xda && c[5] == 0x3c && c[6] == 0xda;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunLdwLoop(Int32 remaining, Uint32 clock,
                                             Uint32 phase)
{
    if (m_RomDelay || !m_pRamFast || m_R[12] < 2 ||
        m_PipelineFetchClocks != (Int32)clock)
    {
#if SNDBG_LOG && SNESTICLE_ROMLAB
        ++m_Audit[m_RomDelay ? 37 : 39];
#endif
        return remaining;
    }
    if (phase ? (m_Pipeline != 0x41 || m_Sreg || m_Dreg || m_bAlt1 ||
                 m_bAlt2 || m_bB || m_R[15] != (Uint16)(m_R[13] + 1))
              : (m_Pipeline != 0xda || m_R[15] != m_R[13]))
        return remaining;
    const Int32 unit = 10 * (Int32)clock + 12;
    // First unit may wait for a pending RAM write at the LDW: the
    // delay+LDW fetches (phase 0) or the LDW fetch alone (phase 1)
    // drain part of it first. Later units never wait: the STW high
    // byte (latency clock+4) drains during the five following fetches.
    const Int32 firstWait = m_RamDelay > (Int32)((2 - phase) * clock)
        ? m_RamDelay - (Int32)((2 - phase) * clock) : 0;
    const Int32 firstCost = unit - (Int32)(phase * clock) + firstWait;
    if (remaining < firstCost)
    {
#if SNDBG_LOG && SNESTICLE_ROMLAB
        ++m_Audit[38];
#endif
        return remaining;
    }
    Uint32 units = 1 + (Uint32)(remaining - firstCost) / (Uint32)unit;
    const Uint32 taken = (Uint32)(m_R[12] - 1);
    if (units > taken) units = taken;
#if SNDBG_LOG
    if (m_Runaway <= 2000000u && units > (2000000u - m_Runaway) / 7)
        units = (2000000u - m_Runaway) / 7;
    if (units > (0xffffffffu - m_Runaway) / 7)
        units = (0xffffffffu - m_Runaway) / 7;
    if (!units) return remaining;
#endif
#if SNGSU_LDW_FINAL
    // Final not-taken unit (R12==1 after the taken units) plus its
    // delay-slot INC R10, executed here instead of seven Step
    // dispatches when the budget proves Step would run it too. Cost
    // is one more unit plus the delay fetch; the pending high byte
    // drains during the delay+LDW fetches, so no extra wait. Exit
    // state mirrors Step after the delay slot: fall-through byte
    // prefetched, R15 past it, write buffer drained (five fetches
    // since the STW), Z/S owned by the delay INC R10.
    const Int32 takenCost = firstCost + (Int32)(units - 1) * unit;
    Bool doFinal = units == taken &&
        remaining >= takenCost + unit + (Int32)clock;
#if SNDBG_LOG
    if (doFinal && m_Runaway <= 2000000u &&
        units * 7 - phase + 8 > 2000000u - m_Runaway)
        doFinal = FALSE;
    if (doFinal && units * 7 - phase + 8 > 0xffffffffu - m_Runaway)
        doFinal = FALSE;
#endif
#else
    const Bool doFinal = FALSE;
#endif
    Uint8 *const ram = m_pRamFast;
    const Uint32 mask = m_uRamMask;
    const Uint32 bank = (Uint32)(m_RAMBR & 1) << 16;
    Uint16 r0 = m_R[0], r1 = m_R[1], r10 = m_R[10];
    Uint16 lastRam = m_LastRamAddr;
    // Drain the incoming pending write before the first load, exactly
    // where Step's fetch advances / LDW wait would commit it.
    if (m_RamDelay > 0 && m_RamBufValid)
        ram[m_RamPendingAddr & mask] = m_RamPendingData;
    Uint32 pendingAddr = 0;
    Uint8 pendingData = 0;
    Bool pending = FALSE;
    // Block copy when byte order is preserved (same R1/store parity),
    // both spans are single physical runs and disjoint (sequential
    // load/store would observe its own writes on overlap). All but the
    // final high byte commit; it stays buffered exactly as scalar.
    if (units >= 8 && mask)
    {
        const Uint16 firstStore = (Uint16)(r10 + (phase ? 0 : 1));
        if (((r1 ^ firstStore) & 1) == 0)
        {
            const Uint32 src0 = (bank | (r1 & 0xfffeu)) & mask;
            const Uint32 dst0 = (bank | (firstStore & 0xfffeu)) & mask;
            const Uint32 bytes = units * 2;
            if (src0 + bytes <= mask + 1 && dst0 + bytes <= mask + 1 &&
                (Uint32)(r1 & 0xfffeu) + bytes <= 0x10000u &&
                (Uint32)(firstStore & 0xfffeu) + bytes <= 0x10000u &&
                (src0 + bytes <= dst0 || dst0 + bytes <= src0))
            {
                memcpy(ram + dst0, ram + src0, bytes - 1);
                const Uint16 lastSrc = (Uint16)(r1 + (units - 1) * 2);
                const Uint16 lastStore = (Uint16)(firstStore + (units - 1) * 2);
                const Uint8 b0 = ram[src0 + bytes - 2], b1 = ram[src0 + bytes - 1];
                r0 = (lastSrc & 1) ? (Uint16)((b0 << 8) | b1)
                                   : (Uint16)(b0 | (b1 << 8));
                pendingAddr = (bank | (lastStore & 0xfffeu)) + 1;
                pendingData = (lastSrc & 1) ? b0 : b1;
                pending = TRUE;
                lastRam = lastStore;
                r1 = (Uint16)(r1 + units * 2);
                r10 = (Uint16)(firstStore + (units - 1) * 2 + 1);
                goto ldw_done;
            }
        }
    }
    for (Uint32 u = 0; u < units; ++u)
    {
        if (!phase || u) ++r10;              // delay-slot INC R10
        // The previous STW high byte commits during the fetches
        // before this LDW, so the load observes it.
        if (pending) ram[pendingAddr & mask] = pendingData;
        const Uint32 src = (bank | (r1 & 0xfffeu)) & mask;
        Uint16 value;
        if (mask)
        {
            const Uint8 b0 = ram[src], b1 = ram[src + 1];
            value = (r1 & 1) ? (Uint16)((b0 << 8) | b1)
                             : (Uint16)(b0 | (b1 << 8));
        }
        else value = (Uint16)(ram[0] | (ram[0] << 8));
        r0 = value;
        lastRam = r1;                        // LDW sets LastRamAddr
        const Uint16 storeAddr = r10;
        Uint16 stored = value;
        if (storeAddr & 1) stored = (Uint16)((stored >> 8) | (stored << 8));
        const Uint32 dst = bank | (storeAddr & 0xfffeu);
        ram[dst & mask] = (Uint8)stored;     // STW low byte
        pendingAddr = dst + 1;               // high byte stays buffered
        pendingData = (Uint8)(stored >> 8);
        pending = TRUE;
        lastRam = storeAddr;                 // STW sets LastRamAddr
        r1 = (Uint16)(r1 + 2);               // INC R1, INC R1
        ++r10;                               // INC R10
    }
ldw_done:
#if SNGSU_LDW_FINAL
    if (doFinal)
    {
        ++r10;                               // delay-slot INC R10
        if (pending) ram[pendingAddr & mask] = pendingData;
        const Uint32 src = (bank | (r1 & 0xfffeu)) & mask;
        Uint16 value;
        if (mask)
        {
            const Uint8 b0 = ram[src], b1 = ram[src + 1];
            value = (r1 & 1) ? (Uint16)((b0 << 8) | b1)
                             : (Uint16)(b0 | (b1 << 8));
        }
        else value = (Uint16)(ram[0] | (ram[0] << 8));
        r0 = value;
        lastRam = r1;
        const Uint16 storeAddr = r10;
        Uint16 stored = value;
        if (storeAddr & 1) stored = (Uint16)((stored >> 8) | (stored << 8));
        const Uint32 dst = bank | (storeAddr & 0xfffeu);
        ram[dst & mask] = (Uint8)stored;
        ram[(dst + 1) & mask] = (Uint8)(stored >> 8); // drained by delay
        // Step retains the drained latch address/data in state.
        m_RamPendingAddr = dst + 1;
        m_RamPendingData = (Uint8)(stored >> 8);
        lastRam = storeAddr;
        r1 = (Uint16)(r1 + 2);
        r10 = (Uint16)(r10 + 2);             // INC R10 + delay INC R10
        m_R[0] = r0; m_R[1] = r1; m_R[10] = r10;
        m_R[12] = 0;
        m_LastRamAddr = lastRam;
        SetZSfromWord(r10);                  // delay INC owns Z/S
        ResetPrefix();
        m_Pipeline = CodeRead((Uint16)(m_R[13] + 7),
                              m_PipelineFetchClocks, (Int32)clock);
        m_R[15] = (Uint16)(m_R[13] + 8);
        m_RamDelay = 0;
        m_RamBufValid = FALSE;
        m_LastStepClocks = (Int32)clock;     // delay fetch cost
        const Uint32 retiredFinal = units * 7 - phase + 8;
#if SNDBG_LOG
        m_Runaway += retiredFinal;
        m_LdwRetired += retiredFinal; ++m_LdwRuns;
        m_BlockInstructions += retiredFinal; ++m_BlockRuns;
#endif
        return remaining - takenCost - unit - (Int32)clock;
    }
#endif
    m_R[0] = r0; m_R[1] = r1; m_R[10] = r10;
    m_R[12] = (Uint16)(m_R[12] - units);
    m_LastRamAddr = lastRam;
    SetZSfromWord(m_R[12]);                  // LOOP owns final Z/S
    ResetPrefix();
    // Canonical exit: delay slot prefetched, R15 at the loop target.
    // The buffered high byte has drained by 4 fetches since the STW
    // (INC/INC/INC/LOOP): delay clock+4-4*clock, i.e. 1 at clock=1
    // and already committed at clock=2.
    m_Pipeline = 0xda;
    m_PipelineFetchClocks = (Int32)clock;
    m_R[15] = m_R[13];
    m_RamPendingAddr = pendingAddr;
    m_RamPendingData = pendingData;
    if (clock == 1)
    {
        m_RamDelay = 1;
        m_RamBufValid = TRUE;
    }
    else
    {
        ram[pendingAddr & mask] = pendingData;
        m_RamDelay = 0;
        m_RamBufValid = FALSE;
    }
    m_LastStepClocks = (Int32)clock;         // LOOP fetch cost
    const Uint32 retired = units * 7 - phase;
#if SNDBG_LOG
    m_Runaway += retired;
    m_LdwRetired += retired; ++m_LdwRuns;
    m_BlockInstructions += retired; ++m_BlockRuns;
#endif
    return remaining - firstCost - (Int32)(units - 1) * unit;
}
#endif

#if SNGSU_FILL_EDGE_KERNEL && !SNDBG_DEEP
// Generic polygon fill edge-step loop, measured hottest in Star Fox
// Corneria (~694 iterations/f in the EE window, ~4.5k Step ops/f):
//   ADD Rn / BCC +3 / NOP(delay) / PLOT / DEC R1 / DEC Rc /
//   BNE -9 / INC R1(delay)
// The accumulator add sets carry when the edge crosses a pixel; only
// then PLOT runs (PLOT increments R1, DEC R1 undoes it, the delay
// INC R1 steps x every iteration). Registers are decoded from the
// proven cache bytes; no game-specific state. The first ADD uses the
// incoming S/D prefix, later ADDs use R0/R0 because ADD retire clears
// the prefix. CY/OV end as the last ADD, Z/S as the delay INC R1.
// Whole iterations only: admission requires budget for the worst
// iteration (10 fetches plus a PLOT flush), so exits are exactly at
// the ADD boundary (pipeline=ADD, R15=base) or after the final delay
// INC R1 (pipeline=fall-through byte). Refusal leaves Step untouched.
Bool SNGSU::IsFillEdgeLoop(Uint32 off) const
{
    if (off > 501 || !(m_CacheValid & (1u << (off >> 4))) ||
        !(m_CacheValid & (1u << ((off + 10) >> 4)))) return FALSE;
    const Uint8 *c = m_Cache + off;
    const Uint8 ctr = c[6] & 15;
    return c[0] >= 0x50 && c[0] <= 0x5f && c[1] == 0x0c && c[2] == 0x03 &&
        c[3] == 0x01 && c[4] == 0x4c && c[5] == 0xe1 &&
        c[6] >= 0xe0 && c[6] <= 0xed && ctr != 1 && ctr != 2 &&
        c[7] == 0x08 && c[8] == 0xf7 && c[9] == 0xd1;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunFillEdgeLoop(Int32 remaining, Uint32 clock,
                                                 Uint16 base)
{
    const Uint32 off = (Uint16)(base - m_CBR);
    if (off > 501 || m_Pipeline != 0x0c || m_R[15] != (Uint16)(base + 1) ||
        m_bAlt1 || m_bAlt2 || remaining < (Int32)(10 * clock + 64))
        return remaining;
    const Uint8 *c = m_Cache + off;
    const Uint8 n = c[0] & 15, ctr = c[6] & 15;
    const Uint8 sreg = m_Sreg, dreg = m_Dreg;
    if (n >= 14 || sreg >= 14 || dreg >= 14 || dreg == 1 || dreg == 2 ||
        dreg == ctr || m_R[ctr] < 2)
        return remaining;
    Uint32 retired = 0;
    Bool first = TRUE;
    for (;;)
    {
#if SNDBG_LOG
        if (m_Runaway <= 2000000u && 2000000u - m_Runaway < retired + 10) break;
        if (0xffffffffu - m_Runaway < retired + 10) break;
#endif
        if (!first)
        {
            // Next ADD fetch (the first was charged by Step dispatch).
            AdvanceFetchEvents((Int32)clock);
            remaining -= (Int32)clock;
            ++retired;
        }
        const Uint16 a = m_R[first ? sreg : 0];
        const Uint16 b = m_R[n];
        const Uint32 sum = (Uint32)a + b;
        const Uint16 res = (Uint16)sum;
        m_R[first ? dreg : 0] = res;
        first = FALSE;
        m_bCY = sum > 0xffffu;
        m_bOV = ((~(a ^ b)) & (a ^ res) & 0x8000) != 0;
        SetZSfromWord(res);
        // BCC fetch + displacement + delay NOP fetches.
        AdvanceFetchEvents((Int32)(3 * clock));
        remaining -= (Int32)(3 * clock);
        retired += 2; // BCC, NOP
        if (m_bCY)
        {
            AdvanceFetchEvents((Int32)clock); // PLOT fetch
            m_LastStepClocks = (Int32)clock;
            Plot(); // owns row transfer, flush and buffer timing
            remaining -= m_LastStepClocks;
            AdvanceFetchEvents((Int32)clock); // DEC R1 fetch
            remaining -= (Int32)clock;
            --m_R[1];
            SetZSfromWord(m_R[1]);
            retired += 2; // PLOT, DEC R1
        }
        // DEC Rc, BNE + displacement, delay INC R1 fetches.
        AdvanceFetchEvents((Int32)(4 * clock));
        remaining -= (Int32)(4 * clock);
        --m_R[ctr];
        ++m_R[1];
        SetZSfromWord(m_R[1]); // delay INC R1 owns final Z/S
        retired += 3; // DEC Rc, BNE, INC R1
        if (!m_R[ctr])
        {
            ResetPrefix();
            m_Pipeline = c[10];
            m_PipelineFetchClocks = (Int32)clock;
            m_R[15] = (Uint16)(base + 11); // pipeline byte addr + 1
            m_LastStepClocks = (Int32)clock;
            break;
        }
        if (remaining < (Int32)(10 * clock + 64)
#if SNDBG_LOG
            || (m_Runaway <= 2000000u && 2000000u - m_Runaway < retired + 10)
            || 0xffffffffu - m_Runaway < retired + 10
#endif
            )
        {
            ResetPrefix();
            m_Pipeline = c[0];
            m_PipelineFetchClocks = (Int32)clock;
            m_R[15] = (Uint16)(base + 1); // pipeline byte addr + 1
            m_LastStepClocks = (Int32)clock;
            break;
        }
    }
#if SNDBG_LOG
    if (retired) {
        m_Runaway += retired;
        m_FillEdgeRetired += retired; ++m_FillEdgeRuns;
        m_BlockInstructions += retired; ++m_BlockRuns;
    }
#endif
    return remaining;
}
#endif

#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
// Exact kernel for the Doom (Super FX 2) column plot loop, measured
// hottest in the attract/gameplay window (~1,217 iterations/f, Step
// ~100%): R13=$E357, cache bytes
//   COLOR  PLOT  FROM R4  COLOR  LOOP  PLOT(delay)
// Two pixels per taken unit: the delay PLOT uses the color set by
// COLOR R4 at the end of the previous unit, then COLOR R0 / PLOT /
// FROM R4 / COLOR R4 / LOOP. (The delay PLOT is pair-fused in Step
// and invisible to the opcode audit; transitions 3C>4E plus the
// fused count prove it.) R0/R4/R2 never change inside the loop;
// PLOT is the only side effect besides m_Color, R1 (PLOT increments
// it, also on a transparent skip) and R12/Z/S (LOOP). CY/OV are
// untouched. With SNGSU_DOOM_FINAL the final not-taken unit (R12==1)
// plus its delay PLOT also run here; otherwise it stays in Step.
// Admission requires the proven cache bytes, the delay PLOT in the
// pipeline with R15=R13 and a clean prefix (ALT1 would make it
// RPIX), cache fetch clocks and budget for one full unit. A PLOT
// flush wait can push a unit past the budget: then exit mid-unit at
// COLOR (0x4E, R15=R13+1) or FROM R4 (0xB4, R15=R13+3) exactly
// where Step would resume, never completing the unit on credit.
Bool SNGSU::IsDoomPlotLoop(Uint32 off) const
{
    if (off > 506 || !(m_CacheValid & (1u << (off >> 4))) ||
        !(m_CacheValid & (1u << ((off + 5) >> 4)))) return FALSE;
    const Uint8 *c = m_Cache + off;
    return c[0] == 0x4e && c[1] == 0x4c && c[2] == 0xb4 &&
           c[3] == 0x4e && c[4] == 0x3c && c[5] == 0x4c;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunDoomPlotLoop(Int32 remaining, Uint32 clock)
{
    if (m_Pipeline != 0x4c || m_R[15] != m_R[13] ||
        m_R[12] < (SNGSU_DOOM_FINAL ? 1 : 2) ||
        m_PipelineFetchClocks != (Int32)clock ||
        m_Sreg || m_Dreg || m_bAlt1 || m_bAlt2 || m_bB ||
        remaining < (Int32)(6 * clock))
        return remaining;
    // One PLOT with the current m_Color; m_LastStepClocks returns
    // clock plus any flush wait, exactly as Step charges PLOT.
#if SNGSU_PLOT_HOIST
    // POR/SCMR and R2 (Y) cannot change inside this kernel.
    const Uint8 plotY = (Uint8)(m_R[2] & 0xFF);
    const Uint16 plotYBase = (Uint16)((Uint16)plotY << 5);
    const Uint32 plotSkipKind = (m_POR & 0x01) ? 0u :
        (((m_SCMR & 0x03) == 3 && !(m_POR & 0x08)) ? 1u : 2u);
    const Bool plotDither = (m_POR & 0x02) && (m_SCMR & 0x03) != 3;
#endif
    const auto plotOnce = [&]() {
        m_LastStepClocks = (Int32)clock;
        const Uint8 x = (Uint8)(m_R[1] & 0xFF);
#if SNGSU_PLOT_HOIST
        const Uint8 y = plotY;
        const Bool skip = plotSkipKind &&
            (plotSkipKind == 1 ? m_Color == 0 : (m_Color & 0x0F) == 0);
#else
        const Uint8 y = (Uint8)(m_R[2] & 0xFF);
        const Bool skip = !(m_POR & 0x01) &&
            (((m_SCMR & 0x03) == 3 && !(m_POR & 0x08))
                 ? m_Color == 0 : (m_Color & 0x0F) == 0);
#endif
        if (skip)
        {
            ++m_R[1]; // transparent PLOT: no pixel-cache touch
        }
#if SNGSU_PLOT_HOIST
        else if ((Uint16)(plotYBase + (x >> 3)) == m_PixOffset[0] &&
#else
        else if ((Uint16)(((Uint16)y << 5) + (x >> 3)) == m_PixOffset[0] &&
#endif
                 (m_PixFlags[0] | (Uint8)(1 << (x & 7))) != 0xFF)
        {
            // Plot() common case: same pixel row, row not completed.
            Uint8 color = m_Color;
#if SNGSU_PLOT_HOIST
            if (plotDither)
#else
            if ((m_POR & 0x02) && (m_SCMR & 0x03) != 3)
#endif
            {
                if (((x ^ y) & 1) != 0) color = (Uint8)(color >> 4);
                color &= 0x0F;
            }
            m_PixColor[0][x & 7] = color;
            m_PixFlags[0] |= (Uint8)(1 << (x & 7));
            ++m_R[1];
        }
        else
        {
            Plot(); // owns row transfer, flush and buffer timing
        }
    };
    Uint32 retired = 0;
    while (m_R[12] >= (SNGSU_DOOM_FINAL ? 1 : 2) &&
           remaining >= (Int32)(6 * clock))
    {
#if SNDBG_LOG
        // Final unit retires 7 (unit + delay PLOT), taken units 6.
        const Uint32 unitRetired = (SNGSU_DOOM_FINAL && m_R[12] == 1) ? 7 : 6;
        if (m_Runaway <= 2000000u && 2000000u - m_Runaway < retired + unitRetired) break;
        if (0xffffffffu - m_Runaway < retired + unitRetired) break;
#endif
        AdvanceFetchEvents((Int32)clock); // delay PLOT fetch
        plotOnce();
        ++retired;
        remaining -= m_LastStepClocks;
        if (remaining < (Int32)(5 * clock))
        {
            m_Pipeline = 0x4e; m_R[15] = (Uint16)(m_R[13] + 1);
            goto publish;
        }
        // COLOR + PLOT fetches; pending events drain as in Step.
        AdvanceFetchEvents((Int32)(2 * clock));
        ColorWrite((Uint8)(m_R[0] & 0xFF));
        plotOnce();
        retired += 2;
        remaining -= (Int32)(2 * clock) + (m_LastStepClocks - (Int32)clock);
        if (remaining < (Int32)(3 * clock))
        {
            m_Pipeline = 0xb4; m_R[15] = (Uint16)(m_R[13] + 3);
            goto publish;
        }
        // FROM R4, COLOR, LOOP fetches.
        AdvanceFetchEvents((Int32)(3 * clock));
        ColorWrite((Uint8)(m_R[4] & 0xFF));
        --m_R[12];
        SetZSfromWord(m_R[12]); // LOOP owns final Z/S
        retired += 3;
        remaining -= (Int32)(3 * clock);
        m_LastStepClocks = (Int32)clock; // LOOP was the last retired op.
#if SNGSU_DOOM_FINAL
        if (!m_R[12])
        {
            // Final not-taken unit: delay PLOT still executes, then
            // Step owns the fall-through byte. If the budget ends
            // before the delay fetch, publish it prefetched exactly
            // where Step would resume (R15 past the delay slot).
            if (remaining < (Int32)clock)
            {
                m_Pipeline = 0x4c; m_R[15] = (Uint16)(m_R[13] + 6);
                goto publish;
            }
            AdvanceFetchEvents((Int32)clock);
            plotOnce();
            ++retired;
            remaining -= m_LastStepClocks;
            m_Pipeline = CodeRead((Uint16)(m_R[13] + 6),
                                  m_PipelineFetchClocks, (Int32)clock);
            m_R[15] = (Uint16)(m_R[13] + 7);
            ResetPrefix();
#if SNDBG_LOG
            m_Runaway += retired;
            m_DoomPlotRetired += retired; ++m_DoomPlotRuns;
            m_BlockInstructions += retired; ++m_BlockRuns;
#endif
            return remaining;
        }
#endif
    }
    if (!retired) return remaining;
    // Canonical exit: delay PLOT prefetched, R15 at the loop target.
    m_Pipeline = 0x4c;
    m_R[15] = m_R[13];
publish:
    m_PipelineFetchClocks = (Int32)clock;
    ResetPrefix(); // Retain the actual last op's clocks on mid-iteration exit.
#if SNDBG_LOG
    m_Runaway += retired;
    m_DoomPlotRetired += retired; ++m_DoomPlotRuns;
    m_BlockInstructions += retired; ++m_BlockRuns;
#endif
    return remaining;
}
#endif

#if SNGSU_ROM_COPY_KERNEL && !SNDBG_DEEP
// A cached streamed ROM -> word RAM copy. Each iteration reads two bytes
// via R14 with either address direction, writes a word, advances R1 twice,
// and performs the taken LOOP. The actual store register is decoded.
Bool SNGSU::IsRomCopyLoop(Uint32 off) const
{
    if(off>503 || !(m_CacheValid&(1u<<(off>>4))) ||
       !(m_CacheValid&(1u<<((off+8)>>4))))return FALSE;
    const Uint8 *c=m_Cache+off;
    return c[0]==0xef && (c[1]==0xde || c[1]==0xee) &&
        c[2]==0x3d && c[3]==0xef && (c[4]==0xde || c[4]==0xee) &&
        c[5]>=0x30 && c[5]<=0x3b && c[6]==0xd1 && c[7]==0x3c && c[8]==0xd1;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunRomCopyLoop(Int32 remaining, Uint32 clock)
{
    if(m_Sreg || m_Dreg || m_bAlt1 || m_bAlt2 || m_bB ||
       m_Pipeline!=0xd1 || m_R[15]!=m_R[13] || m_R[12]<2 ||
       !m_pRom || !m_uRomSize)return remaining;
    const Uint8 *c=m_Cache+(Uint16)(m_R[13]-m_CBR);
    const int step1=c[1]==0xde?1:-1,step2=c[4]==0xde?1:-1;
    const unsigned reg=c[5]&15;
    Uint32 retired=0;
    // Two ROM waits and a word write (two byte-buffer waits) cost no
    // more than 24 additional clocks. Never start a partial iteration.
    while(m_R[12]>1 && remaining>=(Int32)(9*clock+24))
    {
#if SNDBG_LOG
        if(m_Runaway<=2000000u && 2000000u-m_Runaway<retired+9)break;
        if(0xffffffffu-m_Runaway<retired+9)break;
#endif
        AdvanceFetchEvents((Int32)clock);++m_R[1]; // delay slot
        m_LastStepClocks=(Int32)clock;
        AdvanceFetchEvents((Int32)clock);
        if(!m_bRomRead && !m_RomBufValid)UpdateRomBuffer();
        SyncRomBuffer();m_R[0]=m_RomBuffer;
        remaining-=m_LastStepClocks-(Int32)clock;

        AdvanceFetchEvents((Int32)clock);
        m_R[14]=(Uint16)(m_R[14]+step1);UpdateRomBuffer();
        AdvanceFetchEvents((Int32)clock); // ALT1
        m_LastStepClocks=(Int32)clock;
        AdvanceFetchEvents((Int32)clock);SyncRomBuffer();
        m_R[0]=(Uint16)(m_R[0]|(Uint16)(m_RomBuffer<<8));
        remaining-=m_LastStepClocks-(Int32)clock;

        AdvanceFetchEvents((Int32)clock);
        m_R[14]=(Uint16)(m_R[14]+step2);UpdateRomBuffer();
        m_LastStepClocks=(Int32)clock;
        AdvanceFetchEvents((Int32)clock);
        const Uint16 addr=m_R[reg];RamWriteWord(addr,m_R[0]);m_LastRamAddr=addr;
        remaining-=m_LastStepClocks-(Int32)clock;

        AdvanceFetchEvents((Int32)clock);++m_R[1];
        AdvanceFetchEvents((Int32)clock);--m_R[12];SetZSfromWord(m_R[12]);
        m_LastStepClocks=(Int32)clock;
        remaining-=(Int32)(9*clock);retired+=9;
    }
#if SNDBG_LOG
    if(retired){m_Runaway+=retired;m_RomCopyRetired+=retired;++m_RomCopyRuns;
        m_BlockInstructions+=retired;++m_BlockRuns;}
#endif
    return remaining;
}
#endif

#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
// Three WITH/ADD accumulator pairs with a conditional side exit after
// pair one, followed by LOOP/INC. Recognize the opcode classes only;
// register indices, condition, displacement and delay slot are live.
Bool SNGSU::IsEdgeLoop(Uint32 off, Uint8 slot) const
{
    if(off>502 || !(m_CacheValid&(1u<<(off>>4))) ||
       !(m_CacheValid&(1u<<((off+9)>>4))))return FALSE;
    const Uint8 *c=m_Cache+off;
    return c[0]>=0x20 && c[0]<=0x2b && c[1]>=0x50 && c[1]<=0x5e &&
        c[2]>=0x06 && c[2]<=0x0f && c[4]>=0x20 && c[4]<=0x2b &&
        c[5]>=0x50 && c[5]<=0x5e && c[6]>=0x20 && c[6]<=0x2b &&
        c[7]>=0x50 && c[7]<=0x5e && c[8]==0x3c &&
        c[9]==slot && slot>=0xd0 && slot<=0xdb;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunEdgeLoop(Int32 remaining, Uint32 clock)
{
    if(m_Sreg || m_Dreg || m_bAlt1 || m_bAlt2 || m_bB ||
       m_R[15]!=m_R[13] || m_R[12]<2 || (m_RomDelay|m_RamDelay))return remaining;
    const Uint8 *c=m_Cache+(Uint16)(m_R[13]-m_CBR);
    const unsigned r0=c[0]&15,s0=c[1]&15,r1=c[4]&15,s1=c[5]&15,r2=c[6]&15,s2=c[7]&15;
    const unsigned slot=c[9]&15;
    const Uint8 cond=c[2];
    Uint32 retired=0;
    const auto add=[&](unsigned d,unsigned src) {
        const Uint32 a=m_R[d],b=m_R[src],sum=a+b;
        m_R[d]=(Uint16)sum;
        m_bCY=sum>0xffffu;
        m_bOV=((~(a^b))&(a^sum)&0x8000)!=0;
        SetZSfromWord(m_R[d]);
    };
    while(m_R[12]>1 && remaining>=(Int32)(10*clock))
    {
#if SNDBG_LOG
        if(m_Runaway<=2000000u && 2000000u-m_Runaway<retired+9)break;
        if(0xffffffffu-m_Runaway<retired+9)break;
#endif
        ++m_R[slot];add(r0,s0);
        Bool take=FALSE;
        switch(cond) {
            case 0x06:take=FlagS()==m_bOV;break;
            case 0x07:take=FlagS()!=m_bOV;break;
            case 0x08:take=!FlagZ();break;
            case 0x09:take=FlagZ();break;
            case 0x0a:take=!FlagS();break;
            case 0x0b:take=FlagS();break;
            case 0x0c:take=!m_bCY;break;
            case 0x0d:take=m_bCY;break;
            case 0x0e:take=!m_bOV;break;
            case 0x0f:take=m_bOV;break;
        }
        if(take) {
            // Branch costs one instruction plus its displacement fetch.
            // Delay-slot WITH is prefetched but not executed. The target
            // may be anywhere (including outside cache); Step owns it.
            m_Pipeline=c[4];m_R[15]=(Uint16)(m_R[13]+4+(Int8)c[3]);
            m_LastStepClocks=(Int32)(2*clock);
            remaining-=(Int32)(5*clock);retired+=4;break;
        }
        add(r1,s1);add(r2,s2);
        --m_R[12];SetZSfromWord(m_R[12]);
        m_LastStepClocks=(Int32)clock;
        remaining-=(Int32)(10*clock);retired+=9;
    }
#if SNDBG_LOG
    if(retired){m_Runaway+=retired;m_EdgeRetired+=retired;++m_EdgeRuns;
        m_BlockInstructions+=retired;++m_BlockRuns;}
#endif
    return remaining;
}
#endif


#if SNGSU_PLOT_SPAN_KERNEL && !SNDBG_DEEP
// Generic constant-color fill loop, proven from live cache bytes:
//   PLOT x k, LOOP, PLOT(delay)        k = 1..6
// COLOR/POR/R2 never change inside, X advances one per PLOT, R12 once
// per iteration. Collapse whole taken iterations into one scanline
// span: PlotInterior batches inside each 8-pixel tile row, the scalar
// Plot() owns every row completion/transfer/flush exactly as Step
// would, and fetch clocks plus flush waits are charged in aggregate
// at the same totals. No per-title pattern: any cached loop of this
// shape qualifies. Entry: delay PLOT in the pipeline, R15=R13 (the
// body target), R12>=2; exit publishes the same boundary (delay PLOT
// prefetched, R15=R13) with the final non-taken iteration left to
// Step, mirroring RunExactPlotKernel's contract.
Uint32 SNGSU::PlotSpanLoopWidth(Uint32 off) const
{
    if (off > 504) return 0;
    const Uint8 *code = m_Cache + off;
    Uint32 k = 0;
    while (k < 6 && code[k] == 0x4c) ++k;
    if (!k || code[k] != 0x3c || code[k + 1] != 0x4c) return 0;
    const Uint32 first = off >> 4, last = (off + k + 1) >> 4;
    const Uint32 mask = (1u << first) | (1u << last);
    if ((m_CacheValid & mask) != mask) return 0;
    return k;
}

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunPlotSpanKernel(Int32 remaining,
                                                   Uint32 clock,
                                                   Uint32 bodyPlots)
{
    const Uint32 plotsPerIter = bodyPlots + 1;      // + delay PLOT
    const Uint32 instrPerIter = plotsPerIter + 1;   // + LOOP
    const Uint32 iterCost = instrPerIter * clock;
    Uint32 iterations = (Uint32)remaining / iterCost;
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    if (iterations > taken) iterations = taken;
#if SNDBG_LOG
    if (m_Runaway <= 2000000u && iterations > (2000000u - m_Runaway) / instrPerIter)
        iterations = (2000000u - m_Runaway) / instrPerIter;
    if (iterations > (0xffffffffu - m_Runaway) / instrPerIter)
        iterations = (0xffffffffu - m_Runaway) / instrPerIter;
#endif
    if (iterations < 2) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    ResetPrefix();
    const Uint32 totalPlots = iterations * plotsPerIter;
    const Uint32 fetchClocks = iterations * iterCost;
    const Bool transparent = !(m_POR & 1) &&
        (((m_SCMR & 3) == 3 && !(m_POR & 8)) ? m_Color == 0
                                             : (m_Color & 15) == 0);
    Int32 wait = 0;
    Uint32 donePlots = totalPlots;
    if (transparent)
    {
        // Transparent PLOT only advances X; pixel cache untouched.
        if (m_RamDelay || m_RomDelay)
            AdvanceFetchEvents((Int32)fetchClocks);
        m_R[1] = (Uint16)(m_R[1] + totalPlots);
    }
    else
    {
        Uint32 done = 0, advanced = 0;
        // A row transfer can flush the old secondary, at most twice
        // for a <=7-pixel iteration. Reserve the complete iteration's
        // possible bus waits before touching pixels: otherwise an
        // iteration could cross a trap/slice boundary after a PLOT.
        const Int32 flushBound = (Int32)(2 * (ScreenBpp()+2) * (clock+4));
        while (done < totalPlots)
        {
            // Stop at an iteration boundary once fetch clocks plus
            // measured flush waits leave no room for another whole
            // iteration: Step would end the slice there, and running
            // on would move STOP/IRQ/trap timing by whole iterations.
            if (!(done % plotsPerIter))
            {
                const Uint32 share = (done / plotsPerIter) * iterCost;
                if ((Int32)share + wait + (Int32)iterCost + flushBound > remaining)
                    break;
            }
            Uint32 n = 0;
            // Never let a span chunk cross an iteration boundary:
            // the boundary check above and the R12 accounting both
            // assume done is a whole number of iterations there.
            const Uint32 toBoundary = plotsPerIter - (done % plotsPerIter);
            if (!m_RomDelay && totalPlots - done >= 2 && toBoundary >= 2)
                n = PlotInterior(toBoundary < totalPlots - done
                                     ? toBoundary : totalPlots - done,
                                 FALSE);
            if (!n)
            {
                // Scalar pixel: row completion/transfer/flush owner.
                // Advance this pixel's share of fetch clocks first so
                // pending ROM/RAM events drain in guest order; the
                // flush wait itself is measured and charged below.
                // Exact fetch clocks charged through this PLOT:
                // its own fetch plus every earlier PLOT/LOOP fetch.
                // Approximating this share would drain a pending RAM
                // byte early and shrink the flush wait below.
                const Uint32 target = (done + 1 + done / plotsPerIter)
                    * clock;
                if (target > advanced)
                {
                    AdvanceFetchEvents((Int32)(target - advanced));
                    advanced = target;
                }
                m_LastStepClocks = (Int32)clock;
                Plot();
                wait += m_LastStepClocks - (Int32)clock;
                ++done;
                continue;
            }
            done += n;
            const Uint32 target = (done + (done - 1) / plotsPerIter)
                * clock;
            if (target > advanced)
            {
                if (m_RamDelay || m_RomDelay)
                    AdvanceFetchEvents((Int32)(target - advanced));
                advanced = target;
            }
        }
        if (!done) return remaining;
        donePlots = done;
        iterations = done / plotsPerIter;
        const Uint32 doneFetch = iterations * iterCost;
        if (doneFetch > advanced && (m_RamDelay || m_RomDelay))
            AdvanceFetchEvents((Int32)(doneFetch - advanced));
    }
    (void)donePlots;
    m_R[12] = (Uint16)(m_R[12] - iterations);
    SetZSfromWord(m_R[12]);
    m_LastStepClocks = (Int32)clock;
    const Uint32 retired = iterations * instrPerIter;
#if SNDBG_LOG
    m_Runaway += retired;
    m_PlotSpanRetired += retired; ++m_PlotSpanRuns;
    m_BlockInstructions += retired; ++m_BlockRuns;
    m_WideBlockInstructions += retired; ++m_WideBlockRuns;
#endif
    return remaining - (Int32)(iterations * iterCost) - wait;
}
#endif

SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunExactPlotKernel(Int32 remaining, Uint32 clock, Bool slotFirst)
{
    // LOOP itself resets ALT and S/D, so its delay slot is PLOT, not RPIX.
    // Do not move the final non-taken branch or reorder pixel-cache flushes.
    Uint32 limit = (Uint16)(m_R[12] - 1);
#if SNDBG_LOG
    if (m_Runaway <= 2000000u && limit > (2000000u - m_Runaway) / 2)
        limit = (2000000u - m_Runaway) / 2;
    if (limit > (0xffffffffu - m_Runaway) / 2)
        limit = (0xffffffffu - m_Runaway) / 2;
#endif
    if (!limit || remaining <= (Int32)clock) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    ResetPrefix();
    Uint32 loops = 0;
    Uint32 extraPlot = 0;
    const Uint32 pairShift = clock == 1 ? 1 : 2;
    const Bool transparent = !(m_POR & 1) &&
        (((m_SCMR & 3) == 3 && !(m_POR & 8)) ? m_Color == 0 : (m_Color & 15) == 0);
    if (transparent && (SNGSU_PLOT_SPANS ? !(m_RamDelay && m_RomDelay) : !HasBusEvents()))
    {
        // Transparent PLOT increments X but never touches the pixel cache.
        // A pair can start whenever its second opcode has positive budget.
        loops = ((Uint32)remaining + clock - 1) >> pairShift;
        if (loops > limit) loops = limit;
        m_R[1] = (Uint16)(m_R[1] + loops);
        m_R[12] = (Uint16)(m_R[12] - loops);
#if SNGSU_PLOT_SPANS
        if(m_RamDelay || m_RomDelay)AdvanceFetchEvents((Int32)(loops * clock * 2));
#endif
        remaining -= (Int32)(loops * clock * 2);
        m_LastStepClocks = (Int32)clock;
#if SNDBG_DEEP
        m_Diag.Plots += loops;
#endif
    }
    else
    {
        do
        {
            if (!transparent && !m_RomDelay && (SNGSU_PLOT_SPANS || !m_RamDelay) &&
                remaining > (Int32)(clock * 3) && limit - loops >= 2)
            {
                Uint32 pairs = ((Uint32)remaining + clock - 1) >> pairShift;
                if (pairs > limit - loops) pairs = limit - loops;
                const Uint32 n = PlotInterior(pairs);
                if (n)
                {
                    loops += n;
#if SNGSU_PLOT_SPANS
                    if(m_RamDelay)AdvanceFetchEvents((Int32)(n * clock * 2));
#endif
                    remaining -= (Int32)(n * clock * 2);
                    m_LastStepClocks = (Int32)clock;
                    continue;
                }
            }
            if (!slotFirst)
            {
                AdvanceFetchEvents((Int32)clock);
                --m_R[12];
            }
            m_LastStepClocks = (Int32)clock;
            AdvanceFetchEvents((Int32)clock);
            Plot(); // owns every flush and buffer timing boundary
            remaining -= m_LastStepClocks;
            if (slotFirst)
            {
                if (remaining <= 0)
                {
                    // The first opcode may consume all remaining clocks.
                    m_Pipeline = 0x3c;
                    m_R[15] = (Uint16)(m_R[13] + 1);
                    extraPlot = 1;
                    break;
                }
                AdvanceFetchEvents((Int32)clock);
                --m_R[12];
                m_LastStepClocks = (Int32)clock;
            }
            remaining -= (Int32)clock;
            ++loops;
        } while (loops < limit && remaining > (Int32)clock);
    }
    if (loops) SetZSfromWord(m_R[12]);
    (void)extraPlot; // only counted by diagnostic builds
#if SNDBG_LOG
    const Uint32 retired = loops * 2 + extraPlot;
    m_Runaway += retired;
    m_BlockInstructions += retired; ++m_BlockRuns;
    m_WideBlockInstructions += retired; ++m_WideBlockRuns;
    m_PlotBlockInstructions += retired; ++m_PlotBlockRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    m_Diag.Branches += loops; m_Diag.BranchesTaken += loops;
    m_Profile.opcode[0x3c] += loops;
    m_Profile.opcode[0x4c] += loops + extraPlot;
#endif
    return remaining;
}

// At a LOOP (or its immediately preceding INC R1), inspect the actual
// cached target through the delay slot. The anchor can be in the middle
// of the loop. Pure INC/DEC/NOP iterations can be reduced arithmetically.
// Memory-bearing traces use the same byte-buffer semantics as Step.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunCachedWideLoop(Int32 remaining)
{
#if SNGSU_CACHED_BLOCKS
    const Uint32 clock = 2u - (m_CLSR & 1u);
    if (remaining < (Int32)(clock * 6) || m_PipelineFetchClocks != (Int32)clock)
        return remaining;
    const Uint16 target = m_R[13];
    const Uint32 distance = (Uint16)(m_R[15] - target);
    const Uint32 off = (Uint16)(target - m_CBR);
    if (distance > 7 || off >= 511 || !(m_CacheValid & (1u << (off >> 4))))
        return remaining;
    const Uint8 *code = m_Cache + off;
    Uint32 anchor = distance ? distance - 1 : 0;
    Uint32 branch = anchor;
    // Fast common anchors; other entries search at most seven bytes.
    if (distance && off + anchor < 512 && m_Pipeline == 0x3c)
        branch = anchor;
    else if (distance && m_Pipeline == 0xd1 && off + anchor + 1 < 512 &&
             code[anchor + 1] == 0x3c)
        branch = anchor + 1;
    else
    {
        if (!distance) branch = 0;
        while (branch <= 6 && off + branch < 511 &&
               code[branch] != 0x3c) ++branch;
        if (!distance) anchor = branch + 1; // LOOP's delay-slot rotation
    }
    const Uint32 width = branch + 2;
    if (width > 8 || off + width > 512 || anchor >= width) return remaining;
    const Uint32 firstLine = off >> 4, lastLine = (off + width - 1) >> 4;
    const Uint32 mask = (1u << firstLine) | (1u << lastLine);
    if ((m_CacheValid & mask) != mask) return remaining;
    if (code[anchor] != m_Pipeline || code[branch] != 0x3c) return remaining;
    // Iteration floor before paying scan/decode: a slice that cannot
    // retire at least three iterations is cheaper in Step. Store loops
    // cost more than width*clock per iteration, so this estimate only
    // over-admits, never refuses a profitable long run.
    {
        Uint32 estIter = (Uint32)remaining / (width * clock);
        const Uint32 takenEst = (Uint16)(m_R[12] - 1);
        if (estIter > takenEst) estIter = takenEst;
        if (estIter < 3) return remaining;
    }
    // Revalidate code bytes even on a metadata hit: cache MMIO writes,
    // CACHE/LJMP, bank changes and self-modifying programs cannot reuse
    // stale decode. One aligned 64-bit load (m_Cache is 16-aligned)
    // instead of a memcpy call that spills on EE; masking to width also
    // stops neighbour bytes from false-missing the decode cache.
    Uint64 key = 0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    {
        typedef Uint64 __attribute__((may_alias)) U64a;
        const Uint32 shift = (off & 7u) * 8;
        const Uint8 *aligned = m_Cache + (off & ~7u);
        key = *(const U64a *)aligned >> shift;
        // The live signature may cross the aligned 64-bit word. Omitting
        // its suffix would let an old decoded register/slot survive a
        // cache write. The range validator above proves the second load
        // fits the 512-byte cache whenever it is necessary.
        if ((off & 7u) + width > 8)
            key |= *(const U64a *)(aligned + 8) << (64 - shift);
        if (width < 8) key &= (1ull << (width * 8)) - 1;
    }
#else
    if (off <= 504) memcpy(&key, code, 8);
    else memcpy(&key, code, width);
    if (width < 8) key &= (1ull << (width * 8)) - 1;
#endif
    CachedTrace &trace = m_TraceDecode[(off ^ (anchor << 2)) & 15u];
    if (trace.width != width || trace.anchor != anchor || trace.bytes != key)
    {
        trace.bytes = key;
        trace.width = (Uint8)width;
        trace.anchor = (Uint8)anchor;
        trace.kind = 0; // also cache negative classifications
        trace.lastFlag = 0x3c;
        Uint32 pos = anchor, storeCount = 0;
        Bool prefixes = FALSE;
        for (Uint32 k = 0; k < width; ++k)
        {
            const Uint8 op = code[pos];
            trace.ordered[k] = op;
            pos = (pos + 1 == width) ? 0 : pos + 1;
            if (op == 0x3c)
            {
                if (k != (branch >= anchor ? branch - anchor : branch + width - anchor)) return remaining;
                trace.lastFlag = op;
            }
            else if ((op >= 0xd0 && op <= 0xdb) || (op >= 0xe0 && op <= 0xeb))
                trace.lastFlag = op;
            else if (op == 0x01) {}
            else if (op >= 0x30 && op <= 0x3b) ++storeCount;
            else if (op == 0x3d || (op >= 0x20 && op <= 0x2e)) prefixes = TRUE;
            else return remaining;
        }
        if (storeCount == 1) trace.kind = 2;
        else if (!storeCount && !prefixes) trace.kind = 1;
    }
    const Uint8 *ordered = trace.ordered;
    const Uint8 lastFlag = trace.lastFlag;
    // Memory-bearing traces still must prove runtime bus state.
    if (trace.kind == 2 && !m_RomDelay && m_pRamFast)
        return RunCachedStoreLoop(remaining, ordered, width, clock);
    if (trace.kind != 1) return remaining;
    const Uint32 cost = width * clock;
    Uint32 iterations = (Uint32)remaining / cost;
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    if (iterations > taken) iterations = taken;
#if SNDBG_LOG
    if (m_Runaway <= 2000000u)
    {
        const Uint32 limit = (2000000u - m_Runaway) / width;
        if (iterations > limit) iterations = limit;
    }
    if (iterations * width > 0xffffffffu - m_Runaway) return remaining;
#endif
    if (iterations < 2) return remaining;
    GSU_PROFILE(GSU_PROF_BLOCK);
    if (HasBusEvents())
    {
        Int32 elapsed = (Int32)(iterations * cost);
        // The ordinary decoder resolves ROM before RAM within one fetch.
        // If RAM completes on an earlier fetch, retain that order too
        // (even when a test cartridge aliases its ROM and RAM pointers).
        if (m_RamDelay > 0 && m_RomDelay > m_RamDelay)
        {
            const Int32 boundary = clock == 1 ? m_RamDelay : (m_RamDelay + 1) & ~1;
            if (boundary < m_RomDelay && boundary < elapsed)
            {
                AdvancePendingClocks(boundary);
                elapsed -= boundary;
            }
        }
        AdvancePendingClocks(elapsed);
    }
    for (Uint32 k = 0; k < width; ++k)
    {
        const Uint8 op = ordered[k];
        if (op >= 0xd0 && op <= 0xdb)
            m_R[op & 15] = (Uint16)(m_R[op & 15] + iterations);
        else if (op >= 0xe0 && op <= 0xeb)
            m_R[op & 15] = (Uint16)(m_R[op & 15] - iterations);
#if SNDBG_DEEP
        m_Profile.opcode[op] += iterations;
#endif
    }
    m_R[12] = (Uint16)(m_R[12] - iterations);
    SetZSfromWord(lastFlag == 0x3c ? m_R[12] : m_R[lastFlag & 15]);
    ResetPrefix();
    m_LastStepClocks = clock;
    const Uint32 retired = iterations * width;
#if SNDBG_LOG
    m_Runaway += retired;
    m_BlockInstructions += retired;
    ++m_BlockRuns;
    m_WideBlockInstructions += retired;
    ++m_WideBlockRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    m_Diag.Branches += iterations;
    m_Diag.BranchesTaken += iterations;
#endif
    return remaining - (Int32)(iterations * cost);
#else
    return remaining;
#endif
}


// Exact single-store trace. No ROM callbacks, no uncached fetches and no
// PC-as-source. Keep the write latch in local integer values for the
// duration of this slice; never cross the final non-taken LOOP.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::RunCachedStoreLoop(Int32 remaining, const Uint8 *code,
                                  Uint32 width, Uint32 clock)
{
    const Int32 latency = clock == 1 ? 5 : 6;
    Int32 delay = m_RamDelay;
    const Int32 worst = (Int32)(width * clock) + latency +
                        (delay > latency ? delay : latency);
    if (remaining < worst) return remaining;
    Uint32 limit = (Uint16)(m_R[12] - 1);
#if SNDBG_LOG
    if (m_Runaway <= 2000000u)
    {
        const Uint32 quota = (2000000u - m_Runaway) / width;
        if (limit > quota) limit = quota;
    }
    const Uint32 wrap = (0xffffffffu - m_Runaway) / width;
    if (limit > wrap) limit = wrap;
#endif
    if (!limit) return remaining;

    GSU_PROFILE(GSU_PROF_BLOCK);
    Uint8 *const ram = m_pRamFast;
    const Uint32 mask = m_uRamMask;
    const Uint32 bank = (Uint32)(m_RAMBR & 1) << 16;
    Uint32 pending = m_RamPendingAddr;
    Uint8 data = m_RamPendingData;
    Bool valid = m_RamBufValid;
    Uint8 sreg = m_Sreg, dreg = m_Dreg;
    Bool alt1 = m_bAlt1, alt2 = m_bAlt2, b = m_bB;
    Uint16 zs = 0;
    Int32 last = 0;
    Uint32 loops = 0;
#if SNDBG_DEEP
    Uint32 writes = 0;
#endif
    do
    {
        for (Uint32 k = 0; k < width; ++k)
        {
            // This is precisely the fetch-time write-buffer advancement
            // performed by Step, including completion on the boundary.
            last = (Int32)clock;
            if (delay > 0)
            {
                delay -= (Int32)clock;
                if (delay <= 0)
                {
                    delay = 0;
                    if (valid)
                    {
                        ram[pending & mask] = data;
#if SNDBG_DEEP
                        ++writes;
#endif
                    }
                    valid = FALSE;
                }
            }
            const Uint8 op = code[k];
            const Uint8 n = op & 15;
            if (op >= 0xd0) // only INC/DEC 0..11 admitted by validator
            {
                zs = (Uint16)(m_R[n] + (op < 0xe0 ? 1 : -1));
                m_R[n] = zs;
            }
            else if (op == 0x3c)
            {
                zs = --m_R[12];
            }
            else if (op == 0x3d)
            {
                alt1 = TRUE;
                b = FALSE;
                remaining -= last;
                continue;
            }
            else if (op >= 0x20 && op <= 0x2e)
            {
                sreg = dreg = n;
                b = TRUE;
                remaining -= last;
                continue;
            }
            else if (op >= 0x30 && op <= 0x3b)
            {
                // Store source and address are read before draining.
                const Uint16 addr = m_R[n];
                Uint16 value = m_R[sreg];
                m_LastRamAddr = addr;
                if (delay > 0)
                {
                    last += delay;
                    if (valid)
                    {
                        ram[pending & mask] = data;
#if SNDBG_DEEP
                        ++writes;
#endif
                    }
                }
                if (alt1)
                {
                    pending = bank | addr;
                    data = (Uint8)value;
                }
                else
                {
                    pending = bank | (addr & 0xfffe);
                    if (addr & 1) value = (Uint16)((value >> 8) | (value << 8));
                    last += latency;
                    ram[pending & mask] = (Uint8)value;
#if SNDBG_DEEP
                    ++writes;
#endif
                    ++pending;
                    data = (Uint8)(value >> 8);
                }
                delay = latency;
                valid = TRUE;
            }
            // NOP and stores preserve Z/S; every non-prefix clears ALT.
            sreg = dreg = 0;
            alt1 = alt2 = b = FALSE;
            remaining -= last;
        }
        ++loops;
    } while (loops < limit && remaining >= worst);

    m_RamDelay = delay;
    m_RamPendingAddr = pending;
    m_RamPendingData = data;
    m_RamBufValid = valid;
    m_Sreg = sreg; m_Dreg = dreg;
    m_bAlt1 = alt1; m_bAlt2 = alt2; m_bB = b;
    SetZSfromWord(zs);
    m_LastStepClocks = last;
    const Uint32 retired = loops * width;
#if SNDBG_LOG
    m_Runaway += retired;
    m_BlockInstructions += retired;
    ++m_BlockRuns;
    m_WideBlockInstructions += retired;
    ++m_WideBlockRuns;
    m_StoreBlockInstructions += retired;
    ++m_StoreBlockRuns;
#endif
#if SNDBG_DEEP
    m_Diag.Instructions += retired;
    m_Diag.CurrentJobInstructions += retired;
    if (m_Diag.CurrentJobInstructions > m_Diag.MaxJobInstructions)
        m_Diag.MaxJobInstructions = m_Diag.CurrentJobInstructions;
    m_Diag.CacheHits += retired;
    m_Diag.Branches += loops;
    m_Diag.BranchesTaken += loops;
    m_Diag.RamWrites += writes;
    for (Uint32 k = 0; k < width; ++k) m_Profile.opcode[code[k]] += loops;
#endif
    return remaining;
}

// Check verified cached loops at the entry phase, including non-LOOP
// prefixes and delay slots. Scan only once per slice: real-cartridge
// replays showed the speculative retry costs more than it saves.
SNGSU_HOT_TEXT_N(2) Int32 SNGSU::TryCachedBlocks(Int32 remaining, Uint16 distance, Uint32 clock, Uint8 op)
{
#if SNGSU_CACHED_BLOCKS
    const Int32 before = remaining;
    if (distance == 1 && (op == 0x3c || (op >= 0xd0 && op <= 0xdb)))
        remaining = RunCachedLoop(remaining);
    if (remaining != before) return remaining;
    // Only opcodes accepted by the generic wide kernel merit a scan.
    if (remaining >= 6 && (Uint32)remaining >= 2u * (distance + 1u) * clock && (op == 0x3c || op == 1 || op == 0x3d ||
        (op >= 0x20 && op <= 0x3b) ||
        (op >= 0xd0 && op <= 0xdb) || (op >= 0xe0 && op <= 0xeb)))
        remaining = RunCachedWideLoop(remaining);
#endif
    return remaining;
}

// Register-only predecoder, indexed by the live instruction byte. No
// generated executable memory, guest-address cache, or invalidation hazard.
// 0 means the reference decoder owns the instruction. Bus events, cache
// refills and special destination writes always leave this backend first.
static const Uint8 GSURegisterClass[256] = {
    0, 1, 0, 12, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 5, 5,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 0, 12,
    8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8,
    9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9,
    0, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 12, 12, 12, 0, 0, 0, 0, 0, 0, 12, 0,
    13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 13, 0, 0,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    12, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11, 11,
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 0, 0,
    7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 0, 0,
    14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 0, 0,
};

Int32 SNGSU::RunRegisterSpan(Int32 remaining)
{
#if SNGSU_REGISTER_SPAN && !SNDBG_DEEP
    if (HasBusEvents() || remaining < 4 ||
        !GSURegisterClass[m_Pipeline] || m_PipelineFetchClocks <= 0)
        return remaining;
    Uint16 pc = m_R[15];
    Uint8 op = m_Pipeline, source = m_Sreg, dest = m_Dreg;
    Bool alt1 = m_bAlt1, alt2 = m_bAlt2, with = m_bB;
    Bool cy = m_bCY, ov = m_bOV;
    Int32 zs = m_ZS, fetch = m_PipelineFetchClocks, last = m_LastStepClocks;
    const Uint16 cacheBase = m_CBR;
    const Uint32 valid = m_CacheValid;
    const Int32 cacheCost = 2 - (m_CLSR & 1), romCost = cacheCost + 4;
    const Uint8 *const code = m_CodeFast.base;
    const Uint32 mask = m_CodeFast.mask;
    Uint32 retired = 0, outside = 0;
    while (remaining > 0)
    {
        const Uint8 kind = GSURegisterClass[op];
        const Uint8 n = op & 15;
        if (!kind) break;
#if SNDBG_LOG
        if (m_Runaway + retired == 2000000u) break;
#endif
        // Stop before a write that triggers a new ROM read or changes PC.
        if ((kind == 2 && with && n >= 14) ||
            (kind == 4 && with && dest >= 14) ||
            (kind >= 8 && kind <= 12 && dest >= 14 && !(kind == 9 && alt1 && alt2)) ||
            (kind >= 13 && (alt1 || alt2 || n >= 14)))
            break;
        Uint32 outsideHere = 0;
        const auto read = [&](Uint16 addr, Uint8 &byte, Int32 &cost) -> bool
        {
            const Uint16 off = (Uint16)(addr - cacheBase);
            if (off < 512)
            {
                if (!(valid & (1u << (off >> 4)))) return false;
                byte = m_Cache[off]; cost = cacheCost;
            }
            else
            {
                if (!code) return false;
                byte = code[addr & mask]; cost = romCost;
                ++outsideHere;
            }
            return true;
        };
        Uint8 next;
        Int32 nextCost;
        if (!read(pc, next, nextCost)) break;
        if (kind >= 13)
        {
            const Uint8 low = next;
            Int32 cost = fetch + nextCost;
            Uint16 end = (Uint16)(pc + 1);
            if (!read(end, next, nextCost)) break;
            Uint16 value = (Uint16)(Int16)(Int8)low;
            if (kind == 14)
            {
                value = (Uint16)(low | (next << 8));
                cost += nextCost;
                ++end;
                if (!read(end, next, nextCost)) break;
            }
            // Only IBT/IWT to ordinary registers reach here. A miss
            // before the last byte leaves the entire opcode to Step.
            m_R[n] = value;
            source = dest = 0; alt1 = alt2 = with = FALSE;
            ++retired; outside += outsideHere;
            pc = (Uint16)(end + 1);
            remaining -= cost; last = cost;
            op = next; fetch = nextCost;
            continue;
        }
        outside += outsideHere;
        // Fetch cannot mutate registers here. A source R15 is the
        // prefetch PC, not the retirement PC.
        Uint16 result;
        switch (kind)
        {
        case 1: break; // NOP resets prefixes
        case 2:
            if (!with) { dest = n; goto keep_prefix; }
            m_R[n] = source == 15 ? pc : m_R[source];
            break;
        case 3: source = dest = n; with = TRUE; goto keep_prefix;
        case 4:
            if (!with) { source = n; goto keep_prefix; }
            result = n == 15 ? pc : m_R[n];
            m_R[dest] = result; ov = (result & 0x80) != 0; zs = (Int16)result;
            break;
        case 5:
            with = FALSE; alt1 |= op & 1; alt2 |= (op >> 1) & 1;
            goto keep_prefix;
        case 6: result = ++m_R[n]; zs = (Int16)result; break;
        case 7: result = --m_R[n]; zs = (Int16)result; break;
        case 8:
        case 9:
        {
            const Uint32 a = source == 15 ? pc : m_R[source];
            const Uint32 b = (alt2 && (kind == 8 || !alt1)) ? n : (n == 15 ? pc : m_R[n]);
            Uint32 r;
            if (kind == 8)
            {
                r = a + b + (alt1 && cy);
                ov = ((~(a ^ b)) & (a ^ r) & 0x8000) != 0;
            }
            else
            {
                r = a + ((~b) & 0xffff) + ((alt1 && !alt2) ? cy : 1u);
                ov = ((a ^ b) & (a ^ r) & 0x8000) != 0;
            }
            cy = r > 0xffff; result = (Uint16)r; zs = (Int16)result;
            if (!(kind == 9 && alt1 && alt2)) m_R[dest] = result;
            break;
        }
        case 10:
        case 11:
        {
            const Uint16 a = source == 15 ? pc : m_R[source];
            Uint16 b = alt2 ? n : (n == 15 ? pc : m_R[n]);
            if (kind == 10) result = a & (alt1 ? (Uint16)~b : b);
            else result = alt1 ? a ^ b : a | b;
            m_R[dest] = result; zs = (Int16)result;
            break;
        }
        case 12:
        {
            const Uint16 a = source == 15 ? pc : m_R[source];
            switch (op)
            {
            case 3: result = a >> 1; cy = a & 1; break;
            case 4: result = (Uint16)((a << 1) | cy); cy = (a >> 15) & 1; break;
            case 0x96: result = (alt1 && a == 0xffff) ? 0 : (Uint16)((Int16)a >> 1); cy = a & 1; break;
            case 0x97: result = (Uint16)((cy ? 0x8000 : 0) | (a >> 1)); cy = a & 1; break;
            case 0x4f: result = (Uint16)~a; break;
            case 0x4d: result = (Uint16)((a >> 8) | (a << 8)); break;
            case 0x95: result = (Uint16)(Int16)(Int8)a; break;
            case 0x9e: result = (Uint8)a; break;
            default: result = a >> 8; break; // HIB
            }
            m_R[dest] = result;
            zs = (op == 0x9e || op == 0xc0) ? (Int8)result : (Int16)result;
            break;
        }
        default: break; // unreachable for decoded classes
        }
        source = dest = 0; alt1 = alt2 = with = FALSE;
    keep_prefix:
        ++retired;
        ++pc;
        remaining -= fetch; last = fetch;
        op = next; fetch = nextCost;
    }
    if (retired)
    {
        m_R[15] = pc; m_Pipeline = op; m_PipelineFetchClocks = fetch;
        m_LastStepClocks = last;
        m_Sreg = source; m_Dreg = dest; m_bAlt1 = alt1; m_bAlt2 = alt2; m_bB = with;
        m_bCY = cy; m_bOV = ov; m_ZS = zs;
#if SNDBG_LOG
        m_Runaway += retired; m_OutsideFetches += outside;
        m_RegisterSpanInstructions += retired; ++m_RegisterSpanRuns;
#endif
    }
#endif
    return remaining;
}

#if SNGSU_JIT_ACTIVE
namespace {
using namespace GsuJit;
// Measured working set is tens of leaves / ~1-2K emitted words per
// 120-frame window; the original arenas/cache were an order of
// magnitude larger and only displaced hot data. Generational reset
// already bounds a full arena, and it now memsets far less.
#ifndef SNGSU_JIT_ARENA_WORDS
#define SNGSU_JIT_ARENA_WORDS (SNGSU_JIT_SMALL_TABLES ? (32*1024) : (192*1024))
#endif
#ifndef SNGSU_JIT_CHAIN_WORDS
#define SNGSU_JIT_CHAIN_WORDS (32*1024) // chain arena fills in long sessions; shrinking it parks linking (measured in jit_test)
#endif
enum { JitSets=(SNGSU_JIT_SMALL_TABLES?256:1024), JitWays=4,
       JitArenaWords=SNGSU_JIT_ARENA_WORDS, JitWarm=4 };
struct JitKey {
    // Hot-entry fields first; sig/budget/available/ready are cold-path only.
    Uint32 prefix;
    Uint16 pc, initial;
    Uint8 op, fetch, fast, delay;
    Uint32 sig;
    Uint16 budget;
    Uint8 available, ready;
};
// Hot fields first: everything the proven-hint entry path and the leaf
// executor touch fits the first 64-byte EE cache line, including
// status/guardPark/terminal/chainProbe (previously in the third line,
// costing an extra D-cache line load per entry). Guest bytes (cold
// validation), chain metadata, repeat reciprocal and admission
// bookkeeping live past the first line. Optional fused pair code lives
// in a separate bounded arena so linking cannot starve ordinary leaves.
struct alignas(64) JitEntry {
    JitKey key;
    alignas(4) Prefix end;
    Uint16 cost,last;
    Uint8 count,bytes,next,requirements,repeat,staticExit,status,guardPark;
    Uint8 terminal,terminalArg,chainProbe,chainScore;
    Uint16 cacheOff,chainSlot,chainCost;
    Uint32 lineMask,hotPrefix,validationEpoch,codeOffset;
    alignas(4) Uint8 guest[MaxBytes];
    Uint32 chainOffset,chainTargetOffset,repeatReciprocal;
    Uint16 words,chainWords,staticNextPc,otherNextPc;
    Uint8 seen,pendingEnd,plotCount;
};
static_assert(sizeof(JitEntry)==(SNGSU_JIT_AGG?192:(SNGSU_JIT_FULL?192:128)), "JIT cache entry footprint");
static_assert(offsetof(JitEntry,guest)>=64 && offsetof(JitEntry,codeOffset)<64 &&
              offsetof(JitEntry,status)<64 && offsetof(JitEntry,guardPark)<64 &&
              offsetof(JitEntry,terminal)<64 && offsetof(JitEntry,chainProbe)<64 &&
              offsetof(JitEntry,validationEpoch)<64 && offsetof(JitEntry,chainSlot)<64,
              "JIT hot entry layout");
// Shared, bounded, pointer-free translation cache. Generated code is
// relocatable between SNGSU instances; validity is tied to live guest bytes,
// not ROM address or lifetime. Never serialised and no heap allocation.
static JitEntry jitCache[JitSets][JitWays];
static Uint8 jitVictim[JitSets];
alignas(64) static Uint32 jitArena[JitArenaWords];
static Uint32 jitUsed;
enum { JitChainWords=SNGSU_JIT_CHAIN_WORDS };
alignas(64) static Uint32 jitChainArena[JitChainWords];
static Uint32 jitChainUsed;
static_assert((JitArenaWords & 15)==0,"cache alignment");
// Generational arena reset with hysteresis: a full arena does not condemn
// new PCs forever, but resetting hot code for one stray PC would thrash
// the EE I-cache. Reset only after sustained demand from many distinct
// PCs and a minimum number of compiles in the current generation.
static Uint32 jitArenaFullRejects, jitCompilesSinceReset, jitChainFullRejects;
static Uint32 jitArenaBloom[8];
SNGSU_COLD_TEXT static void ResetJitGeneration()
{
    memset(jitCache,0,sizeof(jitCache));
    memset(jitVictim,0,sizeof(jitVictim));
    memset(jitHint,0,sizeof(jitHint));
#if SNGSU_JIT_WIDE
    memset(jitAlternate,0,sizeof(jitAlternate));
#endif
    memset(jitCooldown,0,sizeof(jitCooldown));
    memset(jitArenaBloom,0,sizeof(jitArenaBloom));
    jitUsed=0;jitChainUsed=0;
    jitArenaFullRejects=0;jitCompilesSinceReset=0;jitChainFullRejects=0;
    jitPendingToken=0;
    AdvanceJitValidationEpoch();
}
static bool ArenaResetDue(Uint16 pc)
{
    const unsigned bit=(pc*2654435761u>>24)&255;
    jitArenaBloom[bit>>5]|=1u<<(bit&31);
    unsigned distinct=0;
    for(unsigned w:jitArenaBloom)distinct+=__builtin_popcount(w);
    return ++jitArenaFullRejects>=64 && distinct>=24 && jitCompilesSinceReset>=16;
}
SNGSU_COLD_TEXT static void ResetJitChainGeneration()
{
    for(auto &set:jitCache)for(auto &e:set) {
        e.chainOffset=e.chainTargetOffset=0;
        e.chainSlot=e.chainWords=e.chainCost=0;
        e.chainProbe=0;e.chainScore=0;e.guardPark=0;
        if(e.staticExit==3)e.staticExit=2;
    }
    jitChainUsed=0;jitChainFullRejects=0;
}
static bool ChainResetDue() { return ++jitChainFullRejects>=16; }
static inline bool EqualBase(const JitKey &a,const JitKey &b) {
    return a.prefix==b.prefix && a.sig==b.sig && a.pc==b.pc &&
        a.initial==b.initial && a.op==b.op && a.fetch==b.fetch && a.fast==b.fast && a.delay==b.delay && ((a.ready^b.ready)&8)==0;
}
static inline bool EqualKey(const JitKey &a,const JitKey &b) {
    return EqualBase(a,b) && a.budget==b.budget && a.available==b.available && a.ready==b.ready;
}
// Ordinary leaves have no dependency on a managed ROM-entry delay.
static inline bool LiveReady(const JitEntry &c,const JitKey &key) {
    return (c.requirements&(key.ready&7))==(c.requirements&7) &&
        (!(c.requirements&32) || ((c.key.ready^key.ready)&0xf0)==0);
}
static inline bool Usable(const JitEntry &c,const JitKey &key,const Uint8 *bytes,
                          unsigned remaining) {
    return c.status==2 && EqualBase(c.key,key) && c.cost<=remaining &&
        c.bytes<=key.available && LiveReady(c,key) &&
        memcmp(c.guest,bytes,c.bytes)==0;
}
// Fast validation uses only the bytes this leaf will actually fetch, not
// a speculative 32-byte signature. No access crosses the guest mapping.
static SNGSU_ALWAYS_INLINE bool SameBytes(const Uint8 *a,const Uint8 *b,unsigned n) {
    while(n>=4) {
        Uint32 x,y;memcpy(&x,a,4);memcpy(&y,b,4);
        if(x!=y)return false;
        a+=4;b+=4;n-=4;
    }
    while(n--)if(*a++!=*b++)return false;
    return true;
}
static unsigned Repeatable(const Plan &p,const JitKey &key,unsigned clock)
{
    // A repeating trace must return to the same prefetch/prefix state.
    // A buffered write may remain pending provided its latency is the
    // same at both boundaries: its address/data are runtime guest state.
    if((p.flow!=0x3c && p.flow!=5 && !(SNGSU_JIT_LINK && p.flow>=6 && p.flow<=0x0f)) || p.next!=key.op ||
        p.pendingEnd!=key.delay || p.romManaged || p.usesRom || p.usesPlot || p.writesR14 ||
        key.initial!=key.fetch || key.fetch!=clock)return 0;
    const Uint32 end=p.end.s|(p.end.d<<4)|(p.end.a1<<8)|(p.end.a2<<9)|(p.end.b<<10);
    if(end!=key.prefix)return 0;
    if(p.flow==5)return p.target==key.pc?2:0;
    if(p.flow>=6 && p.flow<=0x0f)return p.target==key.pc?3:0;
    // Only actual writes to R12/R13 matter, not TO/WITH prefixes.
    for(unsigned i=0;i+1<p.count;++i) {
        const Op &o=p.ops[i];
        const unsigned n=o.op&15,hi=o.op>>4;
        bool dest=false, explicitReg=false;
        if(hi==1)explicitReg=o.b;
        else if(hi==0xa || hi==0xf)explicitReg=o.a1 || !o.a2;
        else if(hi==0xd || hi==0xe)explicitReg=true;
        else if(hi==0xb)dest=o.b;
        else if((o.op>=0x40 && o.op<=0x4b) || o.op==0xef ||
                hi==5 || (hi==6 && !(o.a1 && o.a2)) || hi==7 ||
                hi==8 || hi==0xc || o.op==3 || o.op==4 ||
                o.op==0x4d || o.op==0x4f || o.op==0x95 ||
                o.op==0x96 || o.op==0x97 || o.op==0x9e || o.op==0x9f)dest=true;
        if((dest && (o.d==12 || o.d==13)) ||
           (explicitReg && (n==12 || n==13)))return 0;
    }
    return 1;
}
// Runtime smoke test for native executable memory, cache coherence and
// the EE leaf ABI. No guest state or user memory is touched.
static __attribute__((noinline)) SNGSU_COLD_TEXT bool NativeSelfTest()
{
    struct State {
        Uint16 reg[16]; Int32 zs; Uint8 cy,ov;
        Uint32 mask; Uint8 bank; Uint16 last; Uint8 rom,color,por;
        Int32 delay; Uint8 valid; Uint32 addr; Uint8 data;
        Uint8 scmr,pixColor[8],pixFlags;
    };
    const Layout layout={offsetof(State,reg),offsetof(State,zs),offsetof(State,cy),
        offsetof(State,ov),offsetof(State,mask),offsetof(State,bank),offsetof(State,last),
        offsetof(State,rom),offsetof(State,color),offsetof(State,por),offsetof(State,delay),
        offsetof(State,valid),offsetof(State,addr),offsetof(State,data),
        offsetof(State,scmr),offsetof(State,pixColor),offsetof(State,pixFlags)};
    alignas(64) static Uint32 selfCode[MaxWords];
    const Uint8 program1[]={0xff,0xff,0xd0,0x3e,0x51,0x98,1};
    const Uint8 program2[]={0x3e,0x51,0x31,1};
    const Uint8 program3[]={0xff,0,0x81,0x0b,4,1};
    const Uint8 program4[]={0xd1,0xd2,0x3c,1};
    const Uint8 program5[]={0xd2,0xd3,1,0};
    const Uint8 program6[]={0x31,0x41,0xd1,0};
    for(unsigned test=0;test<6;++test) {
        State state={};
        alignas(4) Uint8 ram[4]={0x34,0x12,0,0};
        state.mask=3;state.reg[1]=test==2?2:1;state.reg[8]=0x3456;
        const Uint8 *bytes=test==0?program1:test==1?program2:test==2?program3:test==3?program4:test==4?program5:program6;
        const unsigned len=test==0?sizeof(program1):test==1?sizeof(program2):test==2?sizeof(program3):test==3?sizeof(program4):test==4?sizeof(program5):sizeof(program6);
        state.reg[12]=3;state.reg[13]=0x100;
        if(test==4){state.color=0xab;state.por=3;state.scmr=1;}
        if(test==5)state.reg[0]=0x1234;
        static Plan p;
        if(!Decode(p,test==4?0x4c:test==3 || test==5?1:test==1?0x41:0xf0,bytes,len,0x100,{0,0,0,0,0},
                   2,2,64,2,false,true,true,true,MaxOps))return false;
        static Compiler a(layout);a=Compiler(layout);
        if(!a.finish(p,6,test==3))return false;
        memcpy(selfCode,a.code,a.size*4);
#if SNGSU_JIT_TEST
        ExecuteWords(selfCode,a.size,&state,sizeof(state),ram,sizeof(ram),test==3?3:1);
#else
        SyncDCache(selfCode,selfCode+a.size);FlushCache(2);
        typedef void (*Leaf)(void *,Uint8 *,unsigned);
        reinterpret_cast<Leaf>(selfCode)(&state,ram,test==3?3:1);
#endif
        if(test==0) {
            if(state.reg[0]!=1 || state.reg[15]!=0x3456 || state.zs!=1 ||
               state.cy || state.ov)return false;
        } else if(test==1) {
            if(state.reg[0]!=0x3413 || state.last!=1 || ram[0]!=0x34 ||
               ram[1]!=0x12 || state.delay!=6 || !state.valid ||
               state.addr!=1 || state.data!=0x13)return false;
        } else if(test==2) {
            if(state.reg[0]!=0xfffe || state.zs!=-2 || state.reg[15]!=0x109)return false;
        } else if(test==3) {
            if(state.reg[1]!=4 || state.reg[2]!=3 || state.reg[12]!=0 ||
               state.reg[15]!=0x104 || state.zs!=0)return false;
        } else if(test==4) {
            if(state.reg[1]!=2 || state.reg[2]!=1 || state.reg[3]!=1 ||
               state.pixColor[1]!=0x0a || state.pixFlags!=2)return false;
        } else if(state.reg[0]!=0x1234 || ram[0]!=0x12 || ram[1]!=0x34 ||
                  state.delay || state.valid || state.reg[1]!=2)return false;
    }
    return true;
}
// Compile the second half directly from the same already-valid cache
// window. This avoids a second cache-entry lookup/validation, including
// the case where the successor has never been separately admitted.
// chainSlot==0xffff denotes an embedded trace; chainTargetOffset is
// packed successor metadata (next, prefix, count, last), not a pointer.
static __attribute__((noinline)) SNGSU_COLD_TEXT bool CompileDirectTrace(JitEntry &e,const Plan &a,
        const Uint8 *bytes,unsigned clock,Layout layout)
{
    const JitKey &k=e.key;
    if(!SNGSU_JIT_DIRECT_TRACE || a.flow<6 || a.flow>15 || a.usesRom || a.usesPlot ||
       a.romManaged || a.writesR14 || a.terminal || k.fetch!=clock || a.count+3>MaxOps || a.count>(SNGSU_JIT_AGG?(unsigned)(MaxOps>48?MaxOps-24:40):28u) || (!SNGSU_JIT_AGG && k.budget<=a.cost))
        return false;
    if(jitChainUsed+MaxWords>JitChainWords) {
        if(SNGSU_JIT_AGG || !ChainResetDue())return false;
        ResetJitChainGeneration();
    }
    static Plan best;best=Plan();unsigned bestOffset=0;
    // Fallthrough trace: always continue through the not-taken path of
    // the terminal Bcc (taken path side-exits to the dispatcher, where
    // the lazy link can still join it). Without the flag, keep the
    // longer of fallthrough/target as before.
    const unsigned targets[]={a.pc,a.target};
    const unsigned targetCount=SNGSU_JIT_FALLTHROUGH?1:2;
    for(unsigned ti=0;ti<targetCount;++ti) { const unsigned target=targets[ti];
        const unsigned off=(Uint16)(target-k.pc);
        if(off>=k.available)continue;
        static Plan b;
        if(!Decode(b,a.next,bytes+off,k.available-off,(Uint16)target,a.end,
            k.fetch,k.fetch,k.budget-a.cost,clock,k.fast,k.ready&1,false,k.ready&4,
            (31u<MaxOps-a.count?31u:MaxOps-a.count),a.pendingEnd,false) || b.usesRom || b.usesPlot || b.writesR14 || b.terminal ||
            b.last>255 || b.count<(SNGSU_JIT_FALLTHROUGH?3u:5u))continue;
        if(b.count>best.count){best=b;bestOffset=off;}
    }
    if(!best.count)return false;
    static Plan joined;joined=a;
    memcpy(joined.ops+joined.count,best.ops,best.count*sizeof(Op));
    joined.count+=best.count;joined.cost+=best.cost;joined.last=best.last;
    joined.end=best.end;joined.next=best.next;joined.pc=best.pc;
    joined.flow=best.flow;joined.target=best.target;
    joined.usesRam|=best.usesRam;joined.writesRam|=best.writesRam;
    joined.pendingEnd=best.pendingEnd;
    static Compiler assembler(layout);assembler=Compiler(layout);
    if(!assembler.finish(joined,clock+4,false,&a,(Uint16)(k.pc+bestOffset)))return false;
    const unsigned aligned=(assembler.size+3u)&~3u; // 16B leaf alignment: 64B wasted I-cache
    if(jitChainUsed+aligned>JitChainWords) {
        if(SNGSU_JIT_AGG || !ChainResetDue() || aligned>JitChainWords)return false;
        ResetJitChainGeneration();
    }
    Uint32 *code=jitChainArena+jitChainUsed;
    memcpy(code,assembler.code,assembler.size*4);
#if !SNGSU_JIT_TEST
    SyncDCache(code,code+assembler.size); // base leaf publication flushes I-cache
#endif
    e.chainOffset=jitChainUsed;jitChainUsed+=aligned;
    e.chainWords=assembler.size;e.chainCost=joined.cost;
    const unsigned prefix=best.end.s|(best.end.d<<4)|(best.end.a1<<8)|(best.end.a2<<9)|(best.end.b<<10);
    e.chainTargetOffset=best.next|(prefix<<8)|(unsigned(best.count)<<19)|(unsigned(best.last)<<24);
    e.chainProbe=joined.usesRam?1:0;
    e.chainSlot=0xffff;
    // All byte proofs now cover both parts of the direct trace, including
    // the delay-slot byte. Cold and hot paths validate this full span.
    const unsigned length=bestOffset+best.bytes;
    if(length>e.bytes)e.bytes=(Uint8)length;
    return true;
}

// Cold compiler: keep its IR and emitter stack out of the hot lookup.
// Why the last CompileEntry refused: 1 decode, 2 too short, 3 arena, 4 emit.
static Uint8 jitCompileReject;
static __attribute__((noinline)) SNGSU_COLD_TEXT bool CompileEntry(JitEntry *e,const Uint8 *bytes,
    unsigned clock,Layout layout,unsigned minOverride=0)
{
        static Plan plan;
        const JitKey &key=e->key;
        const Prefix pre={(Uint8)(key.prefix&15),(Uint8)((key.prefix>>4)&15),(Uint8)((key.prefix>>8)&1),(Uint8)((key.prefix>>9)&1),(Uint8)((key.prefix>>10)&1)};
        bool admitted=Decode(plan,key.op,bytes,key.available,key.pc,pre,key.initial,key.fetch,key.budget,clock,key.fast,key.ready&1,key.ready&2,key.ready&4,MaxOps,key.delay,key.ready&8);
        if(SNGSU_JIT_ROM_REGION && (key.ready&0x80)) {
            static Plan region;
            if(Decode(region,key.op,bytes,key.available,key.pc,pre,key.initial,key.fetch,
                      key.budget,clock,key.fast,false,true,false,MaxOps,0,false,true,(key.ready>>4)&7) &&
               (region.usesRom || region.romStarted) && (!admitted || region.count>plan.count)
#if !SNGSU_JIT_FORCE
               && (SNGSU_JIT_FULL || region.count>=10) // never replace an admissible short R14 leaf by a rejected region
#endif
               ) {
                plan=region;admitted=true;
            }
        }
        if(!admitted) {
            jitCompileReject=1;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
        static Compiler assembler(layout);assembler=Compiler(layout);
        const unsigned repeat=Repeatable(plan,key,clock);
#if SNGSU_JIT_AGG && SNGSU_JIT_AGG_KERNEL_FIRST
        // Exact kernels own their signatures: a short repeatable leaf
        // covering the LDW/island/Doom-PLOT loop preempts kernel
        // admission in Step and measured slower than the kernel
        // (title LDW retired 11.0k->1.6k/f, core +0.1). Refuse to
        // compile it; Step reaches the kernel instead.
        if(repeat && plan.count<=12) {
            static const Uint8 ldwSig[6]={0x41,0x3a,0xd1,0xd1,0xda,0x3c};
            static const Uint8 doomSig[6]={0x4e,0x4c,0xb4,0x4e,0x3c,0x4c};
            bool kernelSig=false;
            for(unsigned i=0;i+6<=plan.count && !kernelSig;++i) {
                bool l=true,d=true;
                for(unsigned j=0;j<6;++j) {
                    l&=plan.ops[i+j].op==ldwSig[j];
                    d&=plan.ops[i+j].op==doomSig[j];
                }
                kernelSig=l||d;
            }
            for(unsigned i=0;i+4<=plan.count && !kernelSig;++i)
                kernelSig=plan.ops[i].op==0x70 && plan.ops[i+1].op==0x1e &&
                    plan.ops[i+2].op>=0x50 && plan.ops[i+2].op<=0x5d &&
                    plan.ops[i+3].op==0x28;
            if(kernelSig) {
                jitCompileReject=2;
                e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
                return false;
            }
        }
#endif
#if !SNGSU_JIT_FORCE && !SNGSU_JIT_FULL
        // Short leaves spend too much of their time in validation and
        // dispatch. RAM/PLOT leaves cover costlier instructions, and
        // repeatable leaves can amortize one dispatch over several loops.
        // Smaller minimum only for a PC proven hot at branch boundaries;
        // short cold leaves measured worse than the interpreter.
        const unsigned hotness = jitBranchHot[JitPcSlot(key.pc)];
        // Break-even on EE: dispatch+guards+commit cost roughly as much
        // as interpreting ~13-25 plain ALU ops, and plan.count includes
        // prefixes/NOPs. Only compile leaves long enough to profit;
        // RAM/PLOT/R14 leaves cover costlier guest work per op.
        const unsigned minInstructions = minOverride ? minOverride :
            (plan.usesRam || plan.usesPlot || (SNGSU_JIT_WIDE && plan.writesR14)
            ? 7u
            : (hotness>=128?10u:12u));
        if (!repeat && plan.count < minInstructions) {
            jitCompileReject=2;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
#endif
#if SNGSU_JIT_FULL
        // Bank/RPIX terminals sync the buffered write in Step; a leaf
        // that also stores would charge that latency twice (Decode
        // writing extra + terminal sync), skewing slice timing.
        if(plan.terminal>=4 && plan.terminal<=6 && plan.writesRam) {
            jitCompileReject=2;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
        if(!repeat && plan.count<(SNGSU_JIT_AGG?(unsigned)SNGSU_JIT_AGG_MIN_COMPILE:(unsigned)SNGSU_JIT_FULL_MIN_COUNT) &&
           !(SNGSU_JIT_AGG && SNGSU_JIT_AGG_EXPENSIVE_SHORT &&
             plan.count>=5 && plan.usesRam)) {
            jitCompileReject=2;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
#endif
        if(!assembler.finish(plan,clock+4,repeat)) {
            jitCompileReject=4;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
        const unsigned aligned=(assembler.size+3u)&~3u; // 16B leaf alignment: 64B wasted I-cache
        if(jitUsed+aligned>JitArenaWords) {
            if(!SNGSU_JIT_AGG && ArenaResetDue(key.pc)) {
                // New generation: caller re-probes with no cooldown.
                // (e points into the cleared cache; do not touch it.)
                ResetJitGeneration();
                jitCompileReject=5;
                return false;
            }
            jitCompileReject=3;
            e->status=3;e->bytes=key.available;memcpy(e->guest,bytes,key.available);
            return false;
        }
        e->validationEpoch=0;
        e->chainSlot=e->chainWords=e->chainCost=0;
        e->chainOffset=e->chainTargetOffset=0;
        e->chainProbe=0;e->chainScore=0;e->guardPark=0;e->pendingEnd=plan.pendingEnd;
        e->staticExit=!plan.romManaged && !plan.writesR14 && (plan.flow==0 || plan.flow==5);
        e->terminal=plan.terminal;e->terminalArg=plan.terminalArg;
        e->staticNextPc=plan.terminal?plan.ops[plan.count-1].pc:(plan.flow==5?plan.target:plan.pc);
        e->otherNextPc=plan.target;
        if(SNGSU_JIT_CONDITIONAL_CHAIN && !plan.romManaged && repeat!=3 && plan.flow>=6 && plan.flow<=0x0f)
            e->staticExit=2;
        e->codeOffset=jitUsed;jitUsed+=aligned;++jitCompilesSinceReset;
        Uint32 *const code=jitArena+e->codeOffset;
        e->repeat=repeat;
        e->repeatReciprocal=repeat?RepeatReciprocal(plan.cost):0;
        e->hotPrefix=(key.prefix&15)|(((key.prefix>>4)&15)<<8)|
            (((key.prefix>>8)&1)<<16)|(((key.prefix>>9)&1)<<24);
        e->end=plan.end;e->cost=plan.cost;e->last=plan.last;
        e->plotCount=plan.plotCount;
        e->requirements=(plan.usesRam?1:0)|(plan.usesRom && !plan.romManaged?2:0)|(plan.writesRam?4:0)|(plan.usesPlot?8:0)|(plan.writesR14?16:0)|(plan.romManaged?32:0);e->count=plan.count;e->bytes=plan.bytes;e->next=plan.next;e->words=assembler.size;
        if(SNGSU_JIT_DIRECT_TRACE && !repeat)CompileDirectTrace(*e,plan,bytes,clock,layout);
        memcpy(e->guest,bytes,e->bytes);
        memcpy(code,assembler.code,e->words*4);
#if !SNGSU_JIT_TEST
        // Publish generated words before any instruction fetch; this is
        // required on real EE (separate D/I caches), not only emulators.
        SyncDCache(code,code+e->words);
        FlushCache(2);
#endif
        e->status=2;
        return true;
}

// Recreate the exact IR of each admitted leaf from its already-validated
// byte window. A static join can then use one register allocator, one flag
// liveness walk and one native prologue/epilogue; it is not two leaf calls
// hidden behind a C++ wrapper.
SNGSU_COLD_TEXT static bool ReconstructPlan(Plan &p,const JitEntry &e)
{
    const JitKey &k=e.key;
    const Prefix pre={(Uint8)(k.prefix&15),(Uint8)((k.prefix>>4)&15),
        (Uint8)((k.prefix>>8)&1),(Uint8)((k.prefix>>9)&1),(Uint8)((k.prefix>>10)&1)};
    if(!Decode(p,k.op,e.guest,e.bytes,k.pc,pre,k.initial,k.fetch,k.budget,k.fetch,k.fast,
        k.ready&1,k.ready&2,k.ready&4,e.count,k.delay,k.ready&8))return false;
    return p.count==e.count && (e.chainSlot==0xffff?p.bytes<=e.bytes:p.bytes==e.bytes) && p.cost==e.cost && p.last==e.last &&
        p.next==e.next && p.pendingEnd==e.pendingEnd && !memcmp(&p.end,&e.end,sizeof(Prefix)) &&
        (e.staticExit==2 ? (p.flow>=6 && p.flow<=0x0f && p.target==e.otherNextPc) :
            (!p.writesR14 && (p.flow==0 || p.flow==5))==bool(e.staticExit)) &&
        (!e.staticExit || (p.flow==5?p.target:p.pc)==e.staticNextPc);
}

static __attribute__((noinline)) SNGSU_COLD_TEXT bool CompileChain(JitEntry &a,const JitEntry &b,
                                                   unsigned slot,Layout layout)
{
    if(((a.requirements|b.requirements)&32) || a.count+b.count>MaxOps)return false;
    if(jitChainUsed+MaxWords>JitChainWords) {
        if(SNGSU_JIT_AGG || !ChainResetDue())return false;
        ResetJitChainGeneration();
    }
    static Plan p,q;
    if(!ReconstructPlan(p,a) || !ReconstructPlan(q,b))return false;
    // A's static or guarded conditional successor, prefixes and latched
    // opcode have already been matched to B's key. Every subsequent
    // PC operand is known on the joined path.
    static Plan sideExit;sideExit=p;
    memcpy(p.ops+p.count,q.ops,q.count*sizeof(Op));
    p.count+=q.count;p.cost+=q.cost;p.last=q.last;
    p.end=q.end;p.next=q.next;p.pc=q.pc;p.flow=q.flow;p.target=q.target;
    p.usesRam|=q.usesRam;p.writesRam|=q.writesRam;
    p.usesRom|=q.usesRom;p.usesPlot|=q.usesPlot;p.pendingEnd=q.pendingEnd;
    // A conditional side exit observes all A flags even when B would
    // overwrite them. Keep each leaf's independent liveness in that case.
    if(a.staticExit!=2) {
        unsigned live=AllFlags;
        for(int i=p.count-1;i>=0;--i) {
            Op &o=p.ops[i];o.live=o.flags&live;live=(live&~o.flags)|o.reads;
        }
    }
    static Compiler assembler(layout);assembler=Compiler(layout);
    if(!assembler.finish(p,a.key.fetch+4,false,a.staticExit==2?&sideExit:nullptr,b.key.pc))return false;
    const unsigned aligned=(assembler.size+3u)&~3u; // 16B leaf alignment: 64B wasted I-cache
    if(jitChainUsed+aligned>JitChainWords) {
        if(SNGSU_JIT_AGG || !ChainResetDue() || aligned>JitChainWords)return false;
        ResetJitChainGeneration();
    }
    Uint32 *code=jitChainArena+jitChainUsed;
    memcpy(code,assembler.code,assembler.size*4);
#if !SNGSU_JIT_TEST
    SyncDCache(code,code+assembler.size);FlushCache(2);
#endif
    a.chainOffset=jitChainUsed;jitChainUsed+=aligned;
    a.chainWords=assembler.size;a.chainCost=p.cost;a.chainTargetOffset=b.codeOffset;
    a.chainSlot=slot; // publish only after executable words and metadata
    return true;
}

}

static void AdvanceJitValidationEpoch()
{
    if(++jitValidationEpoch==0) {
        for(auto &set:jitCache)for(auto &entry:set)entry.validationEpoch=0;
        jitValidationEpoch=1;
    }
}

#if !SNGSU_JIT_TEST
static void ResetNativeCache()
{
    ResetJitGeneration();
    memset(jitBranchHot,0,sizeof(jitBranchHot));
}
#endif
// Only cached, non-repeating leaves with static or guarded conditional
// successors can form the first half.
// No PLOT or ROM bus events: both halves' buffered RAM timing is handled
// by the same emitted IR, with the exact pending delay at the join.
SNGSU_ALWAYS_INLINE void SNGSU::PublishJitPrefix(Uint32 packed, Uint8 withBit)
{
    typedef Uint32 __attribute__((may_alias)) PrefixWord;
    PrefixWord *const word=reinterpret_cast<PrefixWord *>(&m_Sreg);
    if(*word!=packed)*word=packed;
    if(m_bB!=withBit)m_bB=withBit;
}

// Lazy link: when a proven leaf repeatedly exits to a successor that
// was never admitted on its own (too short for the standalone profit
// gate, or never observed at a slice boundary), compile that successor
// on demand from the already-validated cache window and link it. The
// joined A+B code then runs without returning to the dispatcher. The
// successor keeps the full entry contract (key, byte proof, epoch,
// line mask) so every existing guard still applies, and it is also
// hinted for standalone entry. Returns the successor slot+1, or 0.
__attribute__((noinline)) SNGSU_COLD_TEXT unsigned SNGSU::CompileLazySuccessor(void *entry,Int32 remaining,unsigned clock)
{
    JitEntry &a=*static_cast<JitEntry *>(entry);
    const Uint16 pc=a.staticNextPc;
    const Uint16 off=(Uint16)(pc-m_CBR);
    if(off>=512 || a.count+5>MaxOps || !Eligible(a.next) || a.next==0 || a.next==2)
        return 0;
    if(!(m_CacheValid&(1u<<(off>>4))))return 0;
    unsigned available=16-(off&15);
    while(available<MaxBytes && off+available<512 &&
          (m_CacheValid&(1u<<((off+available)>>4))))available+=16;
    if(available>MaxBytes)available=MaxBytes;
    if(available<3)return 0;
    const Uint8 *bytes=m_Cache+off;
    const Int32 budgetLeft=remaining-a.cost;
    if(budgetLeft<16 && !SNGSU_JIT_AGG)return 0;
    unsigned budget=SNGSU_JIT_AGG?240:(budgetLeft>=128?128:budgetLeft>=64?64:budgetLeft>=32?32:
        budgetLeft>=24?24:16);
    // Keep the joined trace inside MaxOps: each op costs at least one
    // cached fetch, so capping the budget caps the successor length.
    const unsigned opCap=(MaxOps-a.count)*clock;
    if(budget>opCap)budget=opCap;
    if(budget<8)return 0;
    const bool readyRam=m_pRamFast && m_uRamMask &&
        !(reinterpret_cast<uintptr_t>(m_pRamFast)&1);
    Uint8 ready=(readyRam && (!a.pendingEnd || m_RamBufValid)?1:0) |
        (!m_RomDelay && m_RomBufValid ? 2:0);
    if((ready&1) && !m_RomDelay)ready|=4;
    const Uint32 prefix=a.end.s|(a.end.d<<4)|(a.end.a1<<8)|(a.end.a2<<9)|(a.end.b<<10);
    Uint32 sig=(Uint32)bytes[0]|((Uint32)bytes[1]<<8)|((Uint32)bytes[2]<<16);
    if(available>=4)sig|=(Uint32)bytes[3]<<24;
    JitKey key={prefix,pc,(Uint16)clock,
        a.next,(Uint8)clock,a.key.fast,a.pendingEnd,sig,(Uint16)budget,(Uint8)available,ready};
    Uint32 hash=sig^(sig>>16)^((Uint32)pc*0x9e3779b1u)^
        (prefix*0x85ebca6bu)^(a.next*17u)^(clock*97u)^key.initial^(a.pendingEnd*193u);
    unsigned set=(hash^(hash>>13))&(JitSets-1);
    JitEntry *e=nullptr;
    for(unsigned i=0;i<JitWays;++i) {
        JitEntry &c=jitCache[set][i];
        if(Usable(c,key,bytes,SNGSU_JIT_AGG?1<<20:budgetLeft)) { e=&c; break; }
        if(c.status==3 && EqualKey(c.key,key) && memcmp(c.guest,bytes,c.bytes)==0)
            return 0; // known rejected variant: respect it
    }
    if(!e) {
        for(unsigned i=0;i<JitWays;++i)
            if(SNGSU_JIT_AGG_FULL_PROTECT==1 ? jitCache[set][i].status<=1
                                          : jitCache[set][i].status!=2){e=&jitCache[set][i];break;}
        if(!e)return 0; // never evict a compiled leaf for a lazy link
        e->key=key;e->status=1;e->seen=JitWarm;
        // Chained entry avoids the dispatcher, so a shorter successor
        // still profits; standalone admission keeps its stricter gate.
        if(!CompileEntry(e,bytes,clock,{offsetof(SNGSU,m_R),offsetof(SNGSU,m_ZS),
            offsetof(SNGSU,m_bCY),offsetof(SNGSU,m_bOV),offsetof(SNGSU,m_uRamMask),
            offsetof(SNGSU,m_RAMBR),offsetof(SNGSU,m_LastRamAddr),offsetof(SNGSU,m_RomBuffer),
            offsetof(SNGSU,m_Color),offsetof(SNGSU,m_POR),offsetof(SNGSU,m_RamDelay),
            offsetof(SNGSU,m_RamBufValid),offsetof(SNGSU,m_RamPendingAddr),offsetof(SNGSU,m_RamPendingData),
            offsetof(SNGSU,m_SCMR),offsetof(SNGSU,m_PixColor),offsetof(SNGSU,m_PixFlags),
            offsetof(SNGSU,m_RomDelay),offsetof(SNGSU,m_RomBufValid),offsetof(SNGSU,m_bRomRead),
            offsetof(SNGSU,m_RomPendingAddr),offsetof(SNGSU,m_RomPendingBank),offsetof(SNGSU,m_ROMBR)},5))
            return 0;
#if SNDBG_LOG
        ++m_JitCompiles;m_JitWords+=e->words;
#endif
    }
    e->cacheOff=off;
    e->validationEpoch=jitValidationActive?jitValidationEpoch:0;
    const unsigned first=off>>4,last=(off+e->bytes-1)>>4;
    e->lineMask=((~0u>>(31-last)) & (~0u<<first));
    const unsigned slot=(unsigned)(e-&jitCache[0][0]+1);
    if(e->cost<=255)
        RememberJitHint(pc,slot|((Uint32)e->key.op<<13)|((Uint32)e->cost<<21)|
            ((Uint32)(e->requirements&7)<<29));
    return slot;
}

__attribute__((noinline)) SNGSU_HOT_TEXT_N(1) Int32 SNGSU::TryNativeChain(void *entry,Int32 remaining,Uint32 &retired)
{
    JitEntry &a=*static_cast<JitEntry *>(entry);
    const unsigned clock=2-(m_CLSR&1);
    if(!jitValidationActive || a.validationEpoch!=jitValidationEpoch ||
       a.cacheOff==0xffff || a.key.fetch!=clock || m_RomDelay ||
       m_RamDelay!=a.key.delay || (a.key.delay && !m_RamBufValid))
        return remaining;
    unsigned slot=a.chainSlot;
    if(!slot) {
        a.chainProbe=63;
        Uint32 hint=LookupJitHint(a.staticNextPc,a.next,remaining-a.cost);
        if(!hint && a.staticExit==2)
            hint=LookupJitHint(a.otherNextPc,a.next,remaining-a.cost);
        if(!hint && SNGSU_JIT_LINK) {
            slot=CompileLazySuccessor(&a,remaining,clock);
            if(!slot)return remaining;
        } else {
            if(!hint)return remaining;
            slot=hint&8191u;
        }
    }
    bool relinked=false;
  retryLink:
    if(!slot || slot>JitSets*JitWays)return remaining;
    JitEntry &b=jitCache[(slot-1)/JitWays][(slot-1)&(JitWays-1)];
    if(&a==&b || b.status!=2 || (a.chainSlot && b.codeOffset!=a.chainTargetOffset)) {
        a.chainSlot=0;a.chainProbe=63;return remaining;
    }
    // A link must survive validation-epoch advances (cache mutation,
    // CBR move, another chip instance): re-prove the successor's bytes
    // once per epoch instead of silently dropping the chain until B
    // happens to be entered standalone.
    if(b.validationEpoch!=jitValidationEpoch) {
        const Uint16 boff=(Uint16)(b.key.pc-m_CBR);
        if(boff<512 && b.bytes<=512-boff) {
            const unsigned first=boff>>4,last=(boff+b.bytes-1)>>4;
            const Uint32 mask=((~0u>>(31-last)) & (~0u<<first));
            if((m_CacheValid&mask)==mask && SameBytes(b.guest,m_Cache+boff,b.bytes)) {
                b.cacheOff=boff;b.lineMask=mask;
                b.validationEpoch=jitValidationEpoch;
            }
        }
    }
    const unsigned prefix=a.end.s|(a.end.d<<4)|(a.end.a1<<8)|(a.end.a2<<9)|(a.end.b<<10);
    if(b.repeat || b.terminal || (b.requirements&48) || (b.key.pc!=a.staticNextPc && (a.staticExit!=2 || b.key.pc!=a.otherNextPc)) ||
       b.key.op!=a.next || b.key.initial!=a.key.fetch || b.key.fetch!=clock ||
       b.key.fast!=a.key.fast || b.key.prefix!=prefix || b.key.delay!=a.pendingEnd ||
       (!SNGSU_JIT_AGG && b.cost>remaining-a.cost) || b.cacheOff==0xffff ||
       b.cacheOff!=(Uint16)(b.key.pc-m_CBR) ||
       b.validationEpoch!=jitValidationEpoch || (m_CacheValid&b.lineMask)!=b.lineMask ||
       ((a.requirements|b.requirements)&1 && (!m_pRamFast || !m_uRamMask ||
         (reinterpret_cast<uintptr_t>(m_pRamFast)&1)))) {
        // Linked successor too long for this slice: lazily compile a
        // budget-capped variant and relink instead of dropping to
        // A-alone + interpreted B.
        if(SNGSU_JIT_LINK && !relinked && a.chainSlot &&
           b.cost>remaining-a.cost && remaining-a.cost>=16) {
            relinked=true;
            a.chainSlot=0;a.chainWords=0;a.chainCost=0;a.chainTargetOffset=0;
            slot=CompileLazySuccessor(&a,remaining,clock);
            if(slot)goto retryLink;
        }
        return remaining;
    }
    // ROM-read leaves may chain: no R14 write is admitted (req 16 stays
    // excluded), m_RomDelay==0 above, and the latch must be valid.
    if(((a.requirements|b.requirements)&2) && !m_RomBufValid)
        return remaining;
    // PLOT leaves may chain under one combined geometry guard: R1/R2 are
    // untouched by non-PLOT ops in each leaf (Decode xyDirty), so the
    // joined run plots a.plotCount+b.plotCount consecutive pixels and may
    // complete the 8-pixel line only on the very last one.
    if((a.requirements|b.requirements)&8) {
        const unsigned x=m_R[1]&255,y=m_R[2]&255;
        const unsigned plots=(a.requirements&8?(a.plotCount?a.plotCount:1):0)+
                             (b.requirements&8?(b.plotCount?b.plotCount:1):0);
        const unsigned mask=plots>=8?0xffu:(((1u<<plots)-1)<<(x&7));
        if(plots>8 || (x&7)+plots>8 || m_PixOffset[0]!=(y*32+(x>>3)) ||
           ((m_PixFlags[0]|mask)==255 &&
            ((m_PixFlags[0]|(mask&~(1u<<((x&7)+plots-1))))==255 ||
             m_PixFlags[1])))
            return remaining;
    }
    const unsigned count=a.count+b.count;
#if SNDBG_LOG
    if((retired<=2000000u && count>2000000u-retired) ||
       count>0xffffffffu-retired)return remaining;
#endif
    if(!a.chainSlot) {
        if(!CompileChain(a,b,slot,{offsetof(SNGSU,m_R),offsetof(SNGSU,m_ZS),
            offsetof(SNGSU,m_bCY),offsetof(SNGSU,m_bOV),offsetof(SNGSU,m_uRamMask),
            offsetof(SNGSU,m_RAMBR),offsetof(SNGSU,m_LastRamAddr),offsetof(SNGSU,m_RomBuffer),
            offsetof(SNGSU,m_Color),offsetof(SNGSU,m_POR),offsetof(SNGSU,m_RamDelay),
            offsetof(SNGSU,m_RamBufValid),offsetof(SNGSU,m_RamPendingAddr),offsetof(SNGSU,m_RamPendingData),
            offsetof(SNGSU,m_SCMR),offsetof(SNGSU,m_PixColor),offsetof(SNGSU,m_PixFlags)}))
            return remaining;
#if SNDBG_LOG
        ++m_JitChainCompiles;
#endif
    }
#if SNGSU_JIT_TEST
    const Uint32 result=ExecuteWords(jitChainArena+a.chainOffset,a.chainWords,this,sizeof(*this),m_pRamFast,m_uRamSize,1);
#else
    typedef Uint32 (*NativeLeaf)(SNGSU *,Uint8 *,unsigned);
    const Uint32 result=reinterpret_cast<NativeLeaf>(jitChainArena+a.chainOffset)(this,m_pRamFast,1);
#endif
    // No ROM event is pending and any RAM event is emitted in the joined
    // plan. A's intermediate pipeline and flags have no external observer.
    const bool completed=a.staticExit!=2 || result!=0;
    if(a.staticExit==2) {
        // Wrong-path backoff: a conditional link that usually side-exits
        // pays guard+commit for nothing. After 8 net wrong outcomes,
        // disable chaining for this leaf (staticExit=3) until recompile.
        if(completed) { if(a.chainScore>=2)a.chainScore-=2; }
        else if((a.chainScore+=8)>=16) a.staticExit=3; // wrong-path link pays guard+commit: park it fast
    }
    const JitEntry &end=completed?b:a;
    const unsigned actualCount=completed?count:a.count;
    // A completing PLOT (joined last plot, or A's last on a side exit)
    // moves primary->secondary exactly as the standalone leaf path does.
    if(SNGSU_JIT_FULL && ((a.requirements|(completed?b.requirements:0))&8) &&
       m_PixFlags[0]==0xff)
        PixMovePrimaryToSecondary();
    m_Pipeline=end.next;m_PipelineFetchClocks=end.key.fetch;m_LastStepClocks=end.last;
    { typedef Uint32 __attribute__((may_alias)) PrefixWord; PublishJitPrefix(*reinterpret_cast<const PrefixWord *>(&end.end),end.end.b); }
#if SNDBG_LOG
    retired+=actualCount;m_JitRetired+=actualCount;++m_JitRuns;
    ++m_JitRunBuckets[actualCount<8?0:actualCount<12?1:actualCount<20?2:actualCount<32?3:4];
    if(completed){++m_JitChainRuns;m_JitChainRetired+=actualCount;}
    else ++m_JitChainSideExits;
    if((a.requirements|(completed?b.requirements:0))&1)++m_JitRamRuns;
    if(a.key.delay||(completed && b.key.delay))++m_JitPendingRuns;
#endif
    return remaining-(completed?a.chainCost:a.cost);
}

// Unlike separately linked leaves, the direct trace uses the existing
// entry's expanded validated byte window. No successor hint is needed.
SNGSU_ALWAYS_INLINE Int32 SNGSU::TryDirectTrace(void *entry,Int32 remaining,Uint32 &retired)
{
    JitEntry &e=*static_cast<JitEntry *>(entry);
    if((!SNGSU_JIT_AGG && remaining<e.chainCost) || e.cacheOff==0xffff || m_RomDelay ||
       m_RamDelay!=e.key.delay || (e.key.delay && !m_RamBufValid) ||
       (e.chainProbe&0x80) || ((e.chainProbe&1) && (!m_pRamFast || !m_uRamMask ||
       (reinterpret_cast<uintptr_t>(m_pRamFast)&1))))return remaining;
    const unsigned meta=e.chainTargetOffset;
    const unsigned both=e.count+((meta>>19)&31);
#if SNDBG_LOG
    if((retired<=2000000u && both>2000000u-retired) || both>0xffffffffu-retired)return remaining;
#endif
#if SNGSU_JIT_TEST
    const Uint32 result=ExecuteWords(jitChainArena+e.chainOffset,e.chainWords,this,sizeof(*this),m_pRamFast,m_uRamSize,1);
#else
    typedef Uint32 (*Leaf)(SNGSU *,Uint8 *,unsigned);
    const Uint32 result=reinterpret_cast<Leaf>(jitChainArena+e.chainOffset)(this,m_pRamFast,1);
#endif
    const bool completed=result!=0;
    if(completed) {
        m_Pipeline=(Uint8)meta;m_LastStepClocks=meta>>24;
        { const Uint32 packed=((meta>>8)&15)|(((meta>>12)&15)<<8)|
              (((meta>>16)&1)<<16)|(((meta>>17)&1)<<24);
          PublishJitPrefix(packed,(meta>>18)&1); }
        // Gradually forgive incorrect path predictions.
        if(e.chainProbe>=2)e.chainProbe-=2;
    } else {
        m_Pipeline=e.next;m_LastStepClocks=e.last;
        { typedef Uint32 __attribute__((may_alias)) PrefixWord; PublishJitPrefix(*reinterpret_cast<const PrefixWord *>(&e.end),e.end.b); }
        // After 32 net wrong-path outcomes, keep the original leaf rather
        // than repeatedly paying for an unprofitable guard. Cache reset
        // clears this host-only preference.
        e.chainProbe+=16; // park wrong-path direct traces after ~8 misses
    }
    m_PipelineFetchClocks=e.key.fetch;
#if SNDBG_LOG
    const unsigned count=completed?both:e.count;
    retired+=count;m_JitRetired+=count;++m_JitRuns;
    ++m_JitRunBuckets[count<8?0:count<12?1:count<20?2:count<32?3:4];
    if(completed){++m_JitChainRuns;m_JitChainRetired+=count;++m_JitDirectRuns;}
    else {++m_JitChainSideExits;++m_JitDirectSideExits;}
    if(e.chainProbe&1)++m_JitRamRuns;
    if(e.key.delay)++m_JitPendingRuns;
#endif
    return remaining-(completed?e.chainCost:e.cost);
}

#if SNGSU_JIT_AGG_INLINE_EXEC
SNGSU_ALWAYS_INLINE
#else
__attribute__((noinline))
#endif
SNGSU_HOT_TEXT_N(1) Int32 SNGSU::ExecuteNativeBlock(void *entry,Int32 remaining,Uint32 &retired)
{
    JitEntry &e=*static_cast<JitEntry *>(entry);
    // Profit gate for already-compiled short leaves: without repeat or a
    // linked successor, dispatch costs more than interpreting them.
    if((!SNGSU_JIT_FORCE && !SNGSU_JIT_FULL && e.count<10 && !e.repeat && !e.chainSlot && !(e.requirements&25)) ||
       (SNGSU_JIT_AGG && e.count<SNGSU_JIT_AGG_MIN_EXEC && !e.repeat && !e.chainSlot &&
        !(SNGSU_JIT_AGG_EXPENSIVE_SHORT && e.count>=4 &&
          (e.requirements&5)))) {
        e.guardPark=SNGSU_JIT_AGG?255:31; // recheck when a chain/repeat successor exists
#if SNDBG_LOG
        ++m_JitShortParks;
#endif
#if SNGSU_JIT_AGG && SNGSU_JIT_AGG_UNHINT_SHORT
        // A parked short leaf otherwise burns one dispatcher entry per
        // flow boundary for 255 visits (measured 227-743 guard-parks/f).
        // Drop its hint and cool the PC down; the periodic cold re-probe
        // still rechecks for a chain/repeat successor.
        {
            const unsigned slot=(unsigned)(&e-&jitCache[0][0]+1);
            if((jitHint[JitPcSlot(e.key.pc)]&8191u)==slot)
                jitHint[JitPcSlot(e.key.pc)]=0;
            jitCooldown[JitPcSlot(e.key.pc)]=255;
        }
#endif
        return remaining;
    }
    // FULL terminal instructions may incur live bus latency not known
    // when decoding a leaf. Admit them only if the complete leaf fits.
    // RPIX drains both pixel rows and the buffered RAM write before its
    // read; use a safe upper bound (PLOT can dirty a row inside the leaf).
    if (e.terminal == 5 || e.terminal == 6) {
        const Int32 latency = 6 - (m_CLSR & 1);
        Int32 extra = latency; // ROMB may wait for a new R14 request.
        if (e.terminal == 6) {
            const Int32 rows = (e.requirements & 8) ? 2 :
                (m_PixFlags[0] != 0) + (m_PixFlags[1] != 0);
            const Int32 bpp = ScreenBpp();
            extra = (m_RamDelay > 0 ? m_RamDelay : 0) +
                    latency * (bpp + rows * (bpp + 1));
        }
        if (remaining < (Int32)e.cost + extra) return remaining;
    }
    if(SNGSU_JIT_DIRECT_TRACE && e.chainSlot==0xffff) {
        const Int32 next=TryDirectTrace(&e,remaining,retired);
        if(next!=remaining)return next;
    } else if(e.staticExit && e.staticExit!=3 && !e.repeat && !(e.requirements&48) && e.cacheOff!=0xffff &&
       jitValidationActive && (SNGSU_JIT_AGG || remaining>=e.cost+((e.chainSlot && e.chainCost<=(unsigned)remaining)?e.chainCost-e.cost:16))) {
        // A failed cold link is retried only once per 64 useful entries.
        // Existing compiled links need only live guards and one leaf call.
        if(e.chainSlot || !e.chainProbe) {
            if(!e.chainSlot)e.chainProbe=63;
            const Int32 next=TryNativeChain(&e,remaining,retired);
            if(next!=remaining)return next;
        } else --e.chainProbe;
    }
    if(e.requirements&8) {
        const unsigned x=m_R[1]&255,y=m_R[2]&255;
        const unsigned plots=e.plotCount?e.plotCount:1;
        const unsigned mask=((1u<<plots)-1)<<(x&7);
        // FULL may complete the 8-pixel line only on the leaf's last PLOT
        // (dispatcher moves primary->secondary after the leaf); completing
        // earlier would start a fresh primary for the remaining PLOTs.
        if((x&7)+plots>8 || m_PixOffset[0]!=(y*32+(x>>3)) ||
           ((m_PixFlags[0]|mask)==255 &&
            (!SNGSU_JIT_FULL || (m_PixFlags[0]|(mask&~(1u<<((x&7)+plots-1))))==255 ||
             // Completing the line moves primary->secondary in Step,
             // flushing the old secondary to RAM first. That flush
             // charges bus clocks the leaf cost does not model and
             // must not be deferred past the leaf's own accesses.
             m_PixFlags[1]))) {
#if SNDBG_LOG
            ++m_JitPlotRefused;
#endif
            e.guardPark=SNGSU_JIT_AGG?SNGSU_JIT_AGG_GUARD_PARK:3; // transient geometry: park, do not drop the hint
            return remaining;
        }
    }
    unsigned iterations=1;
    // The entry budget already covers one iteration. Avoid the repeat
    // checks entirely when a second iteration cannot fit.
    if(e.repeat && ((Uint32)remaining>=2u*e.cost || SNGSU_JIT_AGG) &&
       !m_RomDelay && m_RamDelay==e.key.delay &&
       (e.repeat!=1 || m_R[13]==e.key.pc)) {
        iterations=RepeatQuotient((Uint32)(remaining+(SNGSU_JIT_AGG?SNGSU_JIT_AGG_REPEAT_OVERSHOOT:0)),e.cost,e.repeatReciprocal);
        if(!iterations)iterations=1;
        if(e.repeat==1) {
            const unsigned count=m_R[12]?m_R[12]:65536u;
            if(iterations>count)iterations=count;
        }
    }
#if SNDBG_LOG
    if(retired<=2000000u && iterations*e.count>2000000u-retired)
        iterations=(2000000u-retired)/e.count;
    if(iterations*e.count>0xffffffffu-retired)
        iterations=(0xffffffffu-retired)/e.count;
    if(!iterations)return remaining;
#endif
    const Uint16 terminalSource15=m_R[15];
    Uint8 *memory=m_pRamFast;
    unsigned argument=iterations;
#if SNGSU_JIT_TEST
    unsigned memorySize=m_uRamSize;
#endif
    if(SNGSU_JIT_ROM_REGION && (e.requirements&32)) {
        const FastRomBank &map=m_FastRomBank[m_ROMBR];
        memory=const_cast<Uint8 *>(map.base);argument=map.mask;
#if SNGSU_JIT_TEST
        memorySize=map.mask+1;
#endif
    }
#if SNGSU_JIT_TEST
    const Uint32 leafResult=ExecuteWords(jitArena+e.codeOffset,e.words,this,sizeof(*this),memory,memorySize,argument);
#else
    typedef Uint32 (*NativeLeaf)(SNGSU *,Uint8 *,unsigned);
    const Uint32 leafResult=reinterpret_cast<NativeLeaf>(jitArena+e.codeOffset)(this,memory,argument);
#endif
    // Conditional self-loop leaves return the unused iteration budget;
    // every other leaf's return value is ignored.
    if(e.repeat==3)iterations=argument-(leafResult<=argument?leafResult:argument);
    const unsigned consumed=e.cost*iterations;
    if(!(e.requirements&(4|32)))AdvanceFetchEvents(consumed);
    if(e.requirements&16)UpdateRomBuffer();
    if(m_Pipeline!=e.next)m_Pipeline=e.next;
    if(m_PipelineFetchClocks!=e.key.fetch)m_PipelineFetchClocks=e.key.fetch;
    if(m_LastStepClocks!=e.last)m_LastStepClocks=e.last;
    static_assert(offsetof(Prefix, b) == sizeof(Uint32), "packed JIT prefix");
    static_assert(offsetof(SNGSU, m_bB) - offsetof(SNGSU, m_Sreg) == sizeof(Uint32),
                  "packed GSU prefix");
    { typedef Uint32 __attribute__((may_alias)) PrefixWord; PublishJitPrefix(*reinterpret_cast<const PrefixWord *>(&e.end),e.end.b); }
    // A completing PLOT moves primary->secondary at its own retirement
    // in Step, before any terminal op that follows it in the leaf.
    if(SNGSU_JIT_FULL && (e.requirements&8) && m_PixFlags[0]==0xff)
        PixMovePrimaryToSecondary();
    Int32 terminalExtra=0;
    if(e.terminal) {
        // Step debits each instruction's own prefetched-byte fetch clocks
        // (instructionClocks=pipelineClocks at fetch_normal), which is
        // exactly the leaf cost model: initial + subsequent op fetches,
        // e.last for the terminal op. Only bank/RPIX sync adds clocks.
        m_LastStepClocks=e.last;
        // The terminal op's own fetch drains pending events in Step;
        // leaves with requirements&4 skip the whole-leaf advance above.
        if((e.terminal==1) && m_RamDelay>0) {
            m_LastStepClocks=(Int32)e.last+m_RamDelay;
            m_RamDelay-=(Int32)e.last;
            if(m_RamDelay<=0){m_RamDelay=0;if(m_RamBufValid && m_pRamFast)m_pRamFast[m_RamPendingAddr&m_uRamMask]=m_RamPendingData;m_RamBufValid=FALSE;}
        }
        const Uint16 src=e.terminalArg==15?terminalSource15:m_R[e.terminalArg];
        switch(e.terminal) {
        case 1: // STOP
            m_bGo=FALSE; if(!(m_CFGR&0x80))m_bIrq=TRUE; m_POR=0; m_Pipeline=1;
#if SNDBG_LOG
            m_Diag.Stops++;
#endif
            break;
        case 2: { // CACHE
            const Uint16 next=(Uint16)(e.staticNextPc&0xfff0);
            if(next!=m_CBR){m_CBR=next;FlushCodeCache();}
            break; }
        case 3: // LJMP: R15 already holds target, terminalArg reg holds bank
            m_PBR=(Uint8)(src&0x7f); BindProgramBank();
            m_CBR=(Uint16)(m_R[15]&0xfff0); FlushCodeCache();
            break;
        case 4: // RAMB: the leaf cost already charged the buffered
            // write latency (Decode writing extra), so committing the
            // residual pending write here must not charge it again.
            m_RamDelay=e.pendingEnd; if(e.pendingEnd)m_RamBufValid=TRUE;
            SyncRamBuffer(); terminalExtra=0;
            m_RAMBR=(Uint8)(src&1); break;
        case 5: // ROMB
            m_LastStepClocks=0; SyncRomBuffer(); terminalExtra=m_LastStepClocks;
            m_ROMBR=(Uint8)(src&0x7f); break;
        case 6: { // RPIX
            m_LastStepClocks=0; const Uint16 px=Rpix(); terminalExtra=m_LastStepClocks;
            if(e.terminalArg==15)m_R[15]=px;
            else { m_R[e.terminalArg]=px; if(e.terminalArg==14)UpdateRomBuffer(); }
            SetZSfromWord(px); break; }
        default: break; // 7: R15 already published by leaf exit
        }
        if(e.terminal>=4 && e.terminal<=6)m_LastStepClocks=(Int32)e.last+terminalExtra;
    }
#if SNDBG_LOG
    retired+=e.count*iterations;m_JitRetired+=e.count*iterations;++m_JitRuns;
    ++m_JitRunBuckets[e.count<8?0:e.count<12?1:e.count<20?2:e.count<32?3:4];
    if(e.terminal)++m_JitTerminalRuns;
    if(e.cacheOff==0xffff)m_OutsideFetches+=e.bytes;
    if(e.requirements&1)++m_JitRamRuns;
    if(e.key.delay)++m_JitPendingRuns;
#if SNGSU_JIT_ROM_REGION
    if(e.requirements&32){++m_JitRomRegionRuns;m_JitRomRegionRetired+=e.count;}
#endif
    if(e.requirements&8)++m_JitPlotRuns;
    if(iterations>1){++m_JitRepeatRuns;m_JitRepeatOps+=(iterations-1)*e.count;}
#endif
    return remaining-consumed-terminalExtra;
}

// Program ROM bytes may be inspected across a buffered RAM write only
// if the actual host mappings are disjoint. Keep the original restrictions
// for program RAM, unusual/aliased cartridge mappings and test fixtures.
SNGSU_ALWAYS_INLINE bool SNGSU::ImmutableProgramROM() const
{
    if(!SNGSU_JIT_WIDE || m_PBR>=0x60 || !m_pRomFast || !m_CodeFast.base)return false;
    if(!m_pRam || !m_uRamSize)return true;
    const uintptr_t rom=reinterpret_cast<uintptr_t>(m_pRom);
    const uintptr_t ram=reinterpret_cast<uintptr_t>(m_pRam);
    return ram>=rom ? ram-rom>=m_uRomSize : rom-ram>=m_uRamSize;
}

SNGSU_ALWAYS_INLINE bool SNGSU::CanNativeRomRegion(unsigned clock) const
{
    return SNGSU_JIT_ROM_REGION && m_pRomFast && m_ROMBR<0x60 &&
        !m_RamDelay && m_RomDelay>=0 && (unsigned)m_RomDelay<=clock+4 &&
        (m_RomDelay ? (m_bRomRead && m_RomPendingBank==m_ROMBR) :
                      (!m_bRomRead && m_RomBufValid));
}

#if SNGSU_JIT_COMPACT_DISPATCH
__attribute__((noinline))
#else
SNGSU_ALWAYS_INLINE
#endif
SNGSU_HOT_TEXT_N(1) Int32 SNGSU::TryNativeBlock(Int32 remaining, Uint32 &retired, bool allowCold, Uint32 token, bool hot)
{
    const Uint16 pc=m_R[15];
    const unsigned hint=token&8191u;
    if(hot) {
        JitEntry &e=jitCache[(hint-1)/JitWays][(hint-1)&(JitWays-1)];
        typedef Uint32 __attribute__((may_alias)) PrefixWord;
        const Uint32 prefix=*reinterpret_cast<const PrefixWord *>(&m_Sreg);
        const unsigned clock=2-(m_CLSR&1);
        const Uint16 off=(Uint16)(pc-m_CBR);
#if SNGSU_JIT_FORCE
        const bool current = e.status==2 && e.key.pc==pc &&
            e.cost<=remaining && e.key.op==m_Pipeline;
#else
        // Production never evicts compiled entries. The hint proves
        // the slot, opcode, and cost until the whole cache is reset;
        // with hashed hint tables a collision can name another PC's
        // leaf, so the entry PC is re-checked here.
        const bool current = e.key.pc==pc && e.status==2;
#endif
        if(current && e.guardPark) { --e.guardPark;
#if SNDBG_LOG
            ++m_JitGuardParks;
#endif
            return remaining; }
        if(current && e.key.initial==m_PipelineFetchClocks &&
           e.hotPrefix==prefix && ((e.key.prefix>>10)&1)==m_bB &&
           e.key.fast==((m_CFGR&0x20)!=0)) {
            // The previous proof covers the cache offset, validity mask
            // and all fetched bytes. Keep the live speed and pending-event
            // guards: neither is a cache mutation.
            const bool proved = jitValidationActive && e.cacheOff!=0xffff &&
                e.validationEpoch==jitValidationEpoch && e.cacheOff==off &&
                (m_CacheValid&e.lineMask)==e.lineMask &&
                e.key.fetch==clock && !(m_RomDelay && m_RamDelay);
            const Uint8 *bytes=nullptr;
            if(!proved) {
                if(off<512) {
                    if(off==e.cacheOff && e.key.fetch==clock &&
                       (m_CacheValid&e.lineMask)==e.lineMask && !(m_RomDelay && m_RamDelay))
                        bytes=m_Cache+off;
                } else if(e.cacheOff==0xffff && e.key.fetch==clock+4 && m_CodeFast.base &&
                          ((e.key.ready&8) ? (ImmutableProgramROM() && !(m_RomDelay && m_RamDelay))
                                           : !(m_RomDelay|m_RamDelay))) {
                    const unsigned index=pc&m_CodeFast.mask;
                    if(e.bytes<=m_CodeFast.mask+1-index && e.bytes<=65536u-pc && e.bytes<=65536u-off)
                        bytes=m_CodeFast.base+index;
                }
            }
            if((proved || bytes) && (!(e.requirements&1) || (m_pRamFast && m_uRamMask &&
                   !(reinterpret_cast<uintptr_t>(m_pRamFast)&1) &&
                   m_RamDelay==e.key.delay && (!e.key.delay || m_RamBufValid))) &&
               (!(e.requirements&2) || (!m_RomDelay && m_RomBufValid)) &&
               (!(e.requirements&4) || !m_RomDelay) &&
               (!(e.requirements&32) || (CanNativeRomRegion(clock) && m_RomDelay==((e.key.ready>>4)&7))) &&
               (proved || SameBytes(e.guest,bytes,e.bytes))) {
                if(e.cacheOff!=0xffff && jitValidationActive && !proved)
                    e.validationEpoch=jitValidationEpoch;
#if SNDBG_LOG
                if(proved)++m_JitValidatedHits;
#endif
                const Int32 next=ExecuteNativeBlock(&e,remaining,retired);
#if SNDBG_LOG
                if(next!=remaining)++m_JitHotHits;
#endif
                return next;
            }
        }
    }
    if (hot) {
        JitEntry &e=jitCache[(hint-1)/JitWays][(hint-1)&(JitWays-1)];
        if(e.key.pc==pc && e.status==2) {
            // Transient guard failure (prefix/initial/fetch/delay/bytes):
            // entries are never evicted, so park this entry briefly and
            // let the cold path bind a sibling variant instead of
            // destroying the hint and ping-ponging cold probes.
            if(!e.guardPark) e.guardPark=SNGSU_JIT_AGG?SNGSU_JIT_AGG_GUARD_PARK:3;
        } else if(jitHint[JitPcSlot(pc)]==token) {
            jitHint[JitPcSlot(pc)]=0; // truly stale: hash collision or reset
        }
    }
    if (!allowCold) return remaining;
#if !SNGSU_JIT_FORCE && (!SNGSU_JIT_FULL || (SNGSU_JIT_AGG && (!SNGSU_JIT_AGG_FULL || SNGSU_JIT_AGG_FULL_COOLDOWN)))
    // Negative admissions may be extremely frequent. Retry periodically per
    // guest PC, never on every failed lookup. Hot leaves bypass this gate.
    if(jitCooldown[JitPcSlot(pc)]){
        --jitCooldown[JitPcSlot(pc)];
#if SNDBG_LOG
        ++m_JitThrottled;
#endif
        return remaining;
    }
    // No generic preset: FindNativeBlock sets the cooldown from the actual
    // probe outcome (warming=0, ineligible=7, short=63, rejected=255...).
    if(m_Pipeline==0 || m_Pipeline==2) {
        jitCooldown[JitPcSlot(pc)]=15;
#if SNDBG_LOG
        ++m_JitThrottled;
#endif
        return remaining;
    }
#endif
#if SNDBG_LOG
    ++m_JitColdProbes;
#endif
    return FindNativeBlock(remaining,retired);
}

Int32 SNGSU::RunNativeBlock(Int32 remaining,Uint32 &retired) {
    const Uint32 token=LookupJitHint(m_R[15],m_Pipeline,remaining);
    return TryNativeBlock(remaining, retired, true, token, token!=0);
}

__attribute__((noinline)) SNGSU_COLD_TEXT Int32 SNGSU::FindNativeBlock(Int32 remaining, Uint32 &retired)
{
    using namespace GsuJit;
    if(remaining<4 || !Eligible(m_Pipeline) || m_PipelineFetchClocks<=0 ||
       m_PipelineFetchClocks>remaining) {
#if !SNGSU_JIT_FORCE
        jitCooldown[JitPcSlot(m_R[15])]=7; // ineligible entry opcode / tiny budget
#endif
        return remaining;
    }
    if(jitSelfState!=1) {
        if(!jitSelfState) {
            jitSelfState=NativeSelfTest()?1:2;
#if SNDBG_LOG
            DLog("[snes-gsu-jit-selftest] %s",jitSelfState==1?"PASS":"FAIL: interpreter fallback");
#endif
        }
        if(jitSelfState!=1){jitCooldown[JitPcSlot(m_R[15])]=255;return remaining;}
    }
    const Uint16 pc=m_R[15],off=(Uint16)(pc-m_CBR);
    const unsigned clock=2-(m_CLSR&1);
    unsigned fetch,available;
    bool immutable=false;
    const Uint8 *bytes;
    if(off<512) {
        if(!(m_CacheValid&(1u<<(off>>4)))){jitCooldown[JitPcSlot(pc)]=7;return remaining;}
        // The test harness can alias ROM and RAM. Two events may then
        // observe one another in an opcode-dependent order.
        if(m_RomDelay && m_RamDelay){jitCooldown[JitPcSlot(pc)]=7;return remaining;}
        available=16-(off&15);
        while(available<MaxBytes && off+available<512 &&
              (m_CacheValid&(1u<<((off+available)>>4))))available+=16;
        if(available>MaxBytes)available=MaxBytes;
        bytes=m_Cache+off;fetch=clock;
        // Cache fetches cannot observe a pending SRAM write. ROM/RAM
        // completion has no ALU side effect and can be committed in order
        // once, after the native leaf.
    } else {
        immutable=ImmutableProgramROM();
        if(!m_CodeFast.base || (immutable ? (m_RomDelay && m_RamDelay) : (m_RomDelay|m_RamDelay))){jitCooldown[JitPcSlot(pc)]=7;return remaining;}
        const unsigned index=pc&m_CodeFast.mask;
        available=m_CodeFast.mask+1-index;
        if(available>65536u-pc)available=65536u-pc;
        if(available>65536u-off)available=65536u-off; // next byte enters CBR
        if(available>MaxBytes)available=MaxBytes;
        bytes=m_CodeFast.base+index;fetch=clock+4;
    }
    if(available<3 || remaining<m_PipelineFetchClocks+(Int32)(fetch*2)){jitCooldown[JitPcSlot(pc)]=7;return remaining;}
    // Stable budget classes avoid compiling a variant for every cycle.
    // Hint tokens pack leaf cost in 8 bits (cost<<21, readiness<<29),
    // so a leaf must never cost more than 255 clocks or the token
    // truncates and the leaf can overshoot its slice budget.
    unsigned budget=SNGSU_JIT_AGG ? 240 : SNGSU_JIT_FULL
        ? (remaining>=240?240:remaining>=128?128:remaining>=64?64:remaining>=32?32:remaining>=16?16:remaining>=8?8:4)
        : (remaining>=128?128:remaining>=64?64:remaining>=32?32:
        remaining>=24?24:remaining>=16?16:remaining>=8?8:4);
    if(budget<(unsigned)m_PipelineFetchClocks+2*fetch){jitCooldown[JitPcSlot(pc)]=7;return remaining;}
    Uint32 sig=(Uint32)bytes[0]|((Uint32)bytes[1]<<8)|((Uint32)bytes[2]<<16);
    if(available>=4)sig|=(Uint32)bytes[3]<<24;
    const Uint32 prefix=m_Sreg|(m_Dreg<<4)|(m_bAlt1<<8)|(m_bAlt2<<9)|(m_bB<<10);
    const bool readyRam=m_pRamFast && m_uRamMask && !(reinterpret_cast<uintptr_t>(m_pRamFast)&1);
    const Uint8 delay=(readyRam && (off<512 || immutable) && !m_RomDelay && m_RamBufValid &&
                       m_RamDelay>0 && m_RamDelay<=clock+4)?(Uint8)m_RamDelay:0;
    Uint8 ready=(readyRam && (!m_RamDelay || delay)?1:0) | (!m_RomDelay && m_RomBufValid ? 2:0);
    if((ready&1) && !m_RomDelay)ready|=4;
    if(immutable)ready|=8;
    if((off<512 || immutable) && CanNativeRomRegion(clock))ready|=0x80|(m_RomDelay<<4);
    JitKey key={prefix,pc,(Uint16)m_PipelineFetchClocks,
        m_Pipeline,(Uint8)fetch,(Uint8)((m_CFGR&0x20)!=0),delay,sig,(Uint16)budget,(Uint8)available,ready};
    Uint32 hash=sig^(sig>>16)^((Uint32)pc*0x9e3779b1u)^
        (prefix*0x85ebca6bu)^(m_Pipeline*17u)^(fetch*97u)^key.initial^(delay*193u);
    unsigned set=(hash^(hash>>13))&(JitSets-1);
#if SNGSU_JIT_FORCE || SNGSU_JIT_FULL
    if(jitUsed+MaxWords>JitArenaWords && !SNGSU_JIT_AGG) ResetJitGeneration();
#endif
    JitEntry *e=nullptr;
    unsigned hint=LookupJitHint(pc,m_Pipeline,remaining)&8191u;
    if(hint) {
        --hint;
        JitEntry &fast=jitCache[hint/JitWays][hint&(JitWays-1)];
        if(Usable(fast,key,bytes,SNGSU_JIT_AGG?1<<20:remaining))e=&fast;
    }
    if(!e) {
        JitEntry *candidate=nullptr;bool rejected=false;
        for(unsigned i=0;i<JitWays;++i) {
            JitEntry &c=jitCache[set][i];
            if(Usable(c,key,bytes,SNGSU_JIT_AGG?1<<20:remaining)) {
                if(!e || c.cost>e->cost)e=&c;
            } else if(c.status==1 && EqualKey(c.key,key))candidate=&c;
            else if(c.status==3 && EqualKey(c.key,key) && memcmp(c.guest,bytes,c.bytes)==0) {
                rejected=true;
            }
        }
        if(!e && rejected) {
#if !SNGSU_JIT_FORCE && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
            jitCooldown[JitPcSlot(pc)]=SNGSU_JIT_AGG?255:15; // known unprofitable or unsupported variant
#endif
#if SNDBG_LOG
            ++m_JitRejected;
#endif
            return remaining;
        }
        if(!e)e=candidate;
    }
    if(!e) {
#if SNDBG_LOG
        ++m_JitMisses;
#endif
        // Admit a leaf only after repeated observation. Prefer empty or
        // uncompiled ways so cold code cannot evict all compiled leaves.
        for(unsigned i=0;i<JitWays;++i)if(!jitCache[set][i].status){e=&jitCache[set][i];break;}
        // Compiled entries are never evicted mid-session; admission uses
        // the other way, avoiding repeated compilation/whole I-cache flushes.
        if(!e) {
            for(unsigned i=0;i<JitWays;++i) {
                JitEntry &c=jitCache[set][(i+jitVictim[set])&(JitWays-1)];
                if(SNGSU_JIT_AGG_FULL_PROTECT==1 ? c.status==1 : c.status!=2){e=&c;break;}
            }
            ++jitVictim[set];
        }
#if (SNGSU_JIT_FORCE || SNGSU_JIT_FULL) && !SNGSU_JIT_AGG_FULL_PROTECT
        if(!e)e=&jitCache[set][jitVictim[set]++&(JitWays-1)];
#endif
        if(!e) {
#if !SNGSU_JIT_FORCE && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
            jitCooldown[JitPcSlot(pc)]=SNGSU_JIT_AGG?255:7; // all ways already hold compiled leaves
#endif
            return remaining;
        }
        // Sibling variants of the same PC/opcode share observation credit:
        // a budget/prefix sibling of an already-warm leaf need not restart
        // the warm-up from zero.
        unsigned siblingSeen=0;
        for(unsigned i=0;i<JitWays;++i) {
            const JitEntry &c=jitCache[set][i];
            if(&c!=e && c.key.pc==pc && c.key.op==key.op && c.status==1 && c.seen>siblingSeen)
                siblingSeen=c.seen;
            if(&c!=e && c.key.pc==pc && c.key.op==key.op && c.status==2)
                siblingSeen=JitWarm-1;
        }
        e->key=key;e->status=1;
        e->seen=(Uint8)(siblingSeen<JitWarm-1?siblingSeen+1:JitWarm-1);
#if !SNGSU_JIT_FORCE && !SNGSU_JIT_FULL
        jitCooldown[JitPcSlot(pc)]=3; // warming: re-probe soon, not every slice
        return remaining;
#endif
        if(SNGSU_JIT_AGG_FULL_WARM && e->seen<SNGSU_JIT_AGG_FULL_WARM) {
            jitCooldown[JitPcSlot(pc)]=3; // warming under FULL: prove hot first
            return remaining;
        }
    }
    if(e->status==1) {
        if(SNGSU_JIT_AGG_FULL_WARM && ++e->seen<SNGSU_JIT_AGG_FULL_WARM) {
            jitCooldown[JitPcSlot(pc)]=3;
            return remaining;
        }
#if !SNGSU_JIT_FORCE && !SNGSU_JIT_FULL
        if(++e->seen<JitWarm) {
            for(unsigned i=0;i<JitWays;++i) {
                JitEntry &c=jitCache[set][i];
                if(&c!=e && c.status==1 && c.key.pc==pc && c.key.op==key.op && c.seen<e->seen)
                    c.seen=e->seen;
            }
            jitCooldown[JitPcSlot(pc)]=3;
            return remaining;
        }
#endif
#if SNDBG_LOG && !SNGSU_JIT_TEST
        const Uint32 compileStart=ProfCtrGetCycle();
#endif
        const bool compiled=CompileEntry(e,bytes,clock,{offsetof(SNGSU,m_R),offsetof(SNGSU,m_ZS),
            offsetof(SNGSU,m_bCY),offsetof(SNGSU,m_bOV),offsetof(SNGSU,m_uRamMask),
            offsetof(SNGSU,m_RAMBR),offsetof(SNGSU,m_LastRamAddr),offsetof(SNGSU,m_RomBuffer),
            offsetof(SNGSU,m_Color),offsetof(SNGSU,m_POR),offsetof(SNGSU,m_RamDelay),
            offsetof(SNGSU,m_RamBufValid),offsetof(SNGSU,m_RamPendingAddr),offsetof(SNGSU,m_RamPendingData),
            offsetof(SNGSU,m_SCMR),offsetof(SNGSU,m_PixColor),offsetof(SNGSU,m_PixFlags),
            offsetof(SNGSU,m_RomDelay),offsetof(SNGSU,m_RomBufValid),offsetof(SNGSU,m_bRomRead),
            offsetof(SNGSU,m_RomPendingAddr),offsetof(SNGSU,m_RomPendingBank),offsetof(SNGSU,m_ROMBR)});
#if SNDBG_LOG && !SNGSU_JIT_TEST
        m_JitCompileTicks+=(Uint32)(ProfCtrGetCycle()-compileStart);
#endif
        if(!compiled) {
#if !SNGSU_JIT_FORCE && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
            // By outcome: too-short may grow with a bigger budget class,
            // decode/emit refusals are structural, arena waits for reset.
            jitCooldown[JitPcSlot(pc)]=SNGSU_JIT_AGG?255:(jitCompileReject==5?0:jitCompileReject==2?15:31);
#endif
#if SNDBG_LOG
            ++m_JitRejected;
#endif
            return remaining;
        }
#if SNDBG_LOG
        ++m_JitCompiles;m_JitWords+=e->words;
        if(SNGSU_JIT_DIRECT_TRACE && e->chainSlot==0xffff){++m_JitChainCompiles;m_JitWords+=e->chainWords;}
#endif
    }
    if(!SNGSU_JIT_AGG && e->cost>remaining){jitCooldown[JitPcSlot(pc)]=3;return remaining;}
    bool preferOld=false;
#if SNGSU_JIT_WIDE
    const unsigned original=jitHint[JitPcSlot(pc)]&8191u;
    if(original) {
        const JitEntry &old=jitCache[(original-1)/JitWays][(original-1)&(JitWays-1)];
        // Prefer the longer translation only when it has the same
        // live entry contract and still matches all fetched bytes.
        // A different prefix/clock/mapping must replace it instead.
        preferOld=old.status==2 && old.cost>e->cost && EqualBase(old.key,key) &&
            old.cacheOff==(off<512?off:0xffff) && old.bytes<=available &&
            LiveReady(old,key) &&
            SameBytes(old.guest,bytes,old.bytes);
    }
#endif
    jitCooldown[JitPcSlot(pc)]=0;
    RememberJitHint(pc,(Uint32)(e-&jitCache[0][0]+1)|
        ((Uint32)e->key.op<<13)|((Uint32)e->cost<<21)|((Uint32)(e->requirements&7)<<29),preferOld);
    e->cacheOff=off<512?off:0xffff;
    // The cold search/compilation has matched the actual guest bytes.
    // Rebinding must never preserve a proof for another location.
    e->validationEpoch=off<512 && jitValidationActive ? jitValidationEpoch : 0;
    if(off<512) {
        const unsigned first=off>>4,last=(off+e->bytes-1)>>4;
        e->lineMask=((~0u>> (31-last)) & (~0u<<first));
    }
    return ExecuteNativeBlock(e,remaining,retired);
}
#endif



SNGSU_HOT_TEXT_N(1) Int32 SNGSU::RunActiveCycles(Int32 remaining)
{
#if SNDBG_LOG
    ++m_RunActiveCalls;
#endif
#if SNDBG_LOG && SNESTICLE_ROMLAB && SNGSU_ISLAND_KERNEL && !SNDBG_DEEP
    // Audit: slice entries inside the island loop, by rotation
    // k=R15-base (0=delay PLOT canonical, 1=MERGE, ...). Slot 36
    // counts canonical entries a slice-entry admission would refuse.
    for (Uint32 k = 0; k <= 10; ++k)
    {
        const Uint16 base = (Uint16)(m_R[15] - k);
        const Uint32 off = (Uint16)(base - m_CBR);
        if (off > 501) continue;
        for (int v = 0; v < 2; ++v)
        {
            if (!IsIslandLoop(off, v != 0)) continue;
            const Uint8 expect = k == 0 ? 0x4c : m_Cache[off + k - 1];
            if (m_Pipeline != expect) continue;
            ++m_Audit[25 + k];
            if (k == 0 && (m_bAlt1 || !m_pRomFast || m_ROMBR > 0x5f ||
                           m_PipelineFetchClocks != 2 - (m_CLSR & 1) ||
                           remaining < (v ? 13 : 11) * (2 - (m_CLSR & 1))))
                ++m_Audit[36];
            k = 11; break;
        }
    }
#endif
    // CLSR is written by the S-CPU between slices. Every fetch in this
    // slice uses the same cache latency even when its instruction stalls.
    const Int32 cacheClocks = 2 - (m_CLSR & 1);
#if SNGSU_JIT_ACTIVE
    if (jitValidationOwner != this) {
        jitValidationOwner = this;
        AdvanceJitValidationEpoch();
    }
    jitValidationActive=true;
    jitPendingToken=0;
#if SNGSU_JIT_WIDE
    jitBranchAdmission=false;
#endif
#endif
    // Both callers guarantee a positive budget and GO at entry.
#if SNGSU_ISLAND_KERNEL && SNGSU_ISLAND_ENTRY && !SNDBG_DEEP && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
    // Island-loop entry at a slice boundary: delay PLOT in the
    // pipeline with R15 at MERGE (phase 0), or MERGE in the pipeline
    // (phase 2). Other rotations reach the MERGE admission in Step
    // within one partial iteration. ALT1 would make the delay slot
    // RPIX, and a dirty prefix would redirect MERGE, so both refuse.
    if ((m_Pipeline == 0x4c || m_Pipeline == 0x70) &&
        m_PipelineFetchClocks == cacheClocks &&
        remaining >= 12 * cacheClocks && m_pRomFast && m_ROMBR <= 0x5f &&
        (m_Pipeline == 0x4c ? !m_bAlt1
                            : !(m_Sreg | m_Dreg | m_bAlt1 | m_bAlt2 | m_bB)))
    {
        const Uint16 base = (Uint16)(m_R[15] - (m_Pipeline == 0x70));
        const Uint32 proof = IslandProof(base);
        const Bool variant = proof == 2;
        if (proof)
        {
#if SNDBG_LOG
            const Uint32 entryRetired0 = m_Runaway;
#endif
            const Int32 tail = RunIslandLoop(remaining, (Uint32)cacheClocks,
                                             base, variant,
                                             m_Pipeline == 0x70 ? 2 : 0);
#if SNDBG_LOG
            if (tail != remaining)
            {
                ++m_IslandEntryRuns;
                m_IslandEntryRetired += m_Runaway - entryRetired0;
            }
#endif
            remaining = tail;
        }
    }
#endif
#if SNGSU_CACHED_BLOCKS && (!SNGSU_JIT_FULL || SNGSU_JIT_AGG)
    // Reject short/near-terminal slices before touching cache metadata.
    if (remaining >= 12 && (Uint16)(m_R[12] - 1) >= 2)
    {
        const Uint8 op = m_Pipeline;
        const Uint16 distance = (Uint16)(m_R[15] - m_R[13]);
        if (distance <= 7)
        {
            const Uint32 clock = (Uint32)cacheClocks;
            const Uint16 off = (Uint16)(m_R[13] - m_CBR);
            if (m_PipelineFetchClocks == (Int32)clock && off < 512 &&
                (m_CacheValid & (1u << (off >> 4))))
            {
                const Int32 initial = remaining;
                if (distance <= 3 && ((op >= 0x30 && op <= 0x3c) ||
                                      op == 0xd1 || op == 0x4c
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
                                      || (!distance && op>=0xd0 && op<=0xdb)
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
                                      || (!distance && op == 0xda) ||
                                      (distance == 1 && op == 0x41)
#endif
                                      ))
                    remaining = RunExactCachedKernel(remaining, off, distance, clock);
                if (remaining == initial)
                    remaining = TryCachedBlocks(remaining, distance, clock, op);
            }
        }
    }
#endif
#if SNGSU_REGISTER_SPAN && !SNDBG_DEEP && !SNGSU_JIT_FULL
    if (remaining >= 4 && GSURegisterClass[m_Pipeline])
        remaining = RunRegisterSpan(remaining);
#endif
    // These diagnostics have no guest observer during a slice; keep
    // retirement/fusion resident in host temporaries, then publish once.
    Uint32 retired = m_Runaway, fused = 0;
#if SNGSU_JIT_ACTIVE
    // Try a cold lookup once, at the start of a slice with enough GSU
    // clocks for a useful block. Short slices can still use proven hints.
    bool allowCold = SNGSU_JIT_FULL ? remaining >= 4 :
        remaining >= (SNGSU_JIT_WIDE ? 32 : 48) ||
        (SNGSU_JIT_WIDE && remaining >= 24 && jitBranchHot[JitPcSlot(m_R[15])]>=8);
#endif
    while (remaining > 0)
    {
#if SNGSU_JIT_ACTIVE
        // Exact loops still run first. Re-enter compiled blocks at proven
        // hot branch targets without adding a lookup to every guest opcode.
        const Uint16 pc=m_R[15];
        const Uint32 token=jitPendingToken ? jitPendingToken :
            (remaining>=(SNGSU_JIT_FULL?4:24) ? LookupJitHint(pc,m_Pipeline,remaining) : 0);
        jitPendingToken=0;
        bool hot=token!=0;
#if SNGSU_JIT_AGG && SNGSU_JIT_AGG_MISS_PROBE_SHIFT<31
        // Block exits are flow boundaries too: sampled cold admission
        // here reaches PCs the Step retire_flow sampler rarely sees
        // (hint-miss 885-1489/f measured 2026-12-24).
        if(!hot && !allowCold && remaining>=24 && m_Pipeline!=0 && m_Pipeline!=2 &&
           ((++jitMissProbeTick)&((1u<<SNGSU_JIT_AGG_MISS_PROBE_SHIFT)-1u))==0)
            allowCold=true;
#endif
#if !SNGSU_JIT_FORCE && (!SNGSU_JIT_FULL || (SNGSU_JIT_AGG && (!SNGSU_JIT_AGG_FULL || SNGSU_JIT_AGG_FULL_COOLDOWN)))
        // Known negative cold admissions vastly outnumber real probes in
        // Star Fox. Consume their cooldown here, before entering the
        // native dispatcher or sampling the profiling counter. A matching
        // hot hint must still get all normal live-state guards.
        if(allowCold && !hot && jitCooldown[JitPcSlot(pc)]) {
            --jitCooldown[JitPcSlot(pc)];
            allowCold=false;
#if SNDBG_LOG
            ++m_JitProbes;
            ++m_JitThrottled;
#endif
        }
#endif
        if (allowCold || hot) {
#if SNDBG_LOG
            ++m_JitProbes;
#if !SNGSU_JIT_TEST
            const bool sampled=(m_JitProbes&255u)==((m_JitProbes>>8)&255u);
            const Uint32 t=sampled?ProfCtrGetCycle():0;
#endif
#endif
            const Int32 next=TryNativeBlock(remaining, retired, allowCold, token, hot);
            allowCold = SNGSU_JIT_FULL && (!SNGSU_JIT_AGG || (SNGSU_JIT_AGG_FULL && !SNGSU_JIT_AGG_FULL_SAMPLE)); // FULL re-probes; AGG: sampled admission only
#if SNDBG_LOG && !SNGSU_JIT_TEST
            if(sampled) {
                const Uint32 ticks=ProfCtrGetCycle()-t;
                ++m_JitSamples;m_JitSampleTicks+=ticks;
                if(next!=remaining){++m_JitHitSamples;m_JitHitTicks+=ticks;}
            }
#endif
            if(next!=remaining){remaining=next;if(!m_bGo)break;continue;}
        }
#endif
#if SNDBG_LOG
        ++m_StepCalls;
#endif
#if SNDBG_LOG && SNESTICLE_ROMLAB
        const Uint32 auditRetired0=retired; const Int32 auditBudget0=remaining;
#endif
        const Bool running = Step(remaining, retired, fused, cacheClocks);
#if SNDBG_LOG && SNESTICLE_ROMLAB
        { const Uint32 d=retired-auditRetired0; // 16..20 slice retired buckets, 21 budget<=2, 22 zero-retired slice
          ++m_Audit[d<=1?16:d<=8?17:d<=32?18:d<=128?19:20];
          if(auditBudget0<=2)++m_Audit[21];
          if(!d)++m_Audit[22];
          m_Audit[23]+=d; }
#endif
#if SNGSU_JIT_ACTIVE && SNGSU_JIT_WIDE
        allowCold=(SNGSU_JIT_FULL && (!SNGSU_JIT_AGG || (SNGSU_JIT_AGG_FULL && !SNGSU_JIT_AGG_FULL_SAMPLE))) || jitBranchAdmission;
        jitBranchAdmission=false;
#endif
        if (m_LastStepClocks <= 0) break;
        remaining -= m_LastStepClocks;
        if (!running) break;
    }
#if SNDBG_LOG
    m_Runaway = retired;
    m_FusedInstructions += fused;
#endif
#if SNGSU_JIT_ACTIVE
    jitValidationActive=false;
#endif
    return remaining;
}

// A CPU quantum may not delay an unmasked GSU STOP interrupt. Prove
// a STOP-free horizon using the *live* cache and pipeline, rather than
// predicting a game PC or running the GSU ahead of S-CPU bus accesses.
// Every complete taken iteration of these loops is flow-safe. We use
// minimum fetch/bus costs, never the remaining scheduler budget.
Int32 SNGSU::StopFreeClocks() const
{
    const Uint16 distance = (Uint16)(m_R[15] - m_R[13]);
    if (distance > 3 || !m_bGo || m_bIrq ||
        m_PipelineFetchClocks != 2 - (m_CLSR & 1)) return 0;
    const Uint32 taken = (Uint16)(m_R[12] - 1);
    if (taken < 3) return 0;
    const Uint32 off = (Uint16)(m_R[13] - m_CBR);
    if (off > 510 || !(m_CacheValid & (1u << (off >> 4)))) return 0;
    const Uint8 *c = m_Cache + off;
    const Int32 clock = m_PipelineFetchClocks;
#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
    // A fully verified two-colour raster LOOP is STOP-free, including
    // the first three slice-entry rotations. Keep the prefix clean:
    // dirty ALT1 can turn PLOT into RPIX, and WITH can make FROM write
    // a destination register (possibly PC). The delay PLOT, COLOR,
    // PLOT and FROM R4 then follow the live cache without a branch
    // until LOOP. The initial distance is subtracted from the lower
    // bound; a taken LOOP always returns to the delay PLOT. Bus waits
    // can only lengthen this bound, not bring STOP/IRQ forward.
    if (!m_Sreg && !m_Dreg && !m_bAlt1 && !m_bAlt2 && !m_bB &&
        IsDoomPlotLoop(off) &&
        m_Pipeline == (distance ? c[distance - 1] : 0x4c))
    {
        return ((Int32)taken * 6 - (Int32)distance) * clock;
    }
#endif
    if (off <= 508 && (m_CacheValid & (1u << ((off + 3) >> 4))) &&
        c[0] == 0x31 && c[1] == 0xd1 && c[2] == 0x3c && c[3] == 0xd1 &&
        m_Pipeline == c[(distance + 3) & 3])
    {
        // Even if an incoming ALT1 makes the first store byte-wide,
        // every subsequent complete iteration contains one word store.
        // Shared RAM bus drains can eliminate waits, but not that
        // word's minimum low-byte latency.
        return (Int32)taken * 4 * clock + (Int32)(taken - 1) * (clock + 4);
    }
    if (distance <= 1 && c[0] == 0x3c &&
        (m_CacheValid & (1u << ((off + 1) >> 4))) &&
        m_Pipeline == c[distance ? 0 : 1])
    {
        const Uint8 slot = c[1];
        // If entering from a dirty PLOT delay slot, ALT1 is RPIX and can
        // write R15. Refuse that state. Ordinary stores cannot change PC.
        if ((slot == 0x4c && (distance || !m_bAlt1)) ||
            (slot >= 0x30 && slot <= 0x3b) || slot == 1 ||
            (slot >= 0xd0 && slot <= 0xdb))
            return (Int32)taken * 2 * clock;
    }
    return 0;
}

void SNGSU::RunCycles(Int32 nClocks)
{
    if (nClocks <= 0) return;
    const Int32 remaining = m_nCycleBudget + nClocks;
    if (remaining <= 0) { m_nCycleBudget = remaining; return; }
    if (m_bGo) RunActiveBudget(remaining);
    else RunIdleBudget(remaining);
}

void SNGSU::RunIdleBudget(Int32 remaining)
{
    AdvanceClocks(remaining);
    m_nCycleBudget = 0;
}

static inline Int32 GoPollPrefixClocks(Int32 ops, Int32 load, Int32 alu, Int32 period)
{
    const Int32 tail = ops % 3;
    return (ops / 3) * period + (tail ? load : 0) + (tail == 2 ? alu : 0);
}

Int32 SNGSU::RunGoPollBatch(Int32 loops, Int32 load, Int32 alu, Int32 branch)
{
    return RunGoPollSpan(loops * 3, 0, load, alu, branch);
}

Int32 SNGSU::RunGoPollSpan(Int32 count, Int32 first, Int32 load, Int32 alu, Int32 branch,
                            Int32 knownMasterSpan, Int32 debtClocks,
                            Int32 capClocks)
{
    // Caller guarantees no CPU-side event in these native WRAM polling
    // operations except GSU STOP. Partial iterations use the same time
    // origin as complete ones, including their initial clock remainder.
    // On the common complete span, the scheduler has already computed
    // the exact total. Defer prefix/period math to legacy callers and STOP.
    Int32 maxMaster = knownMasterSpan;
    if (maxMaster < 0)
    {
        const Int32 period = load + alu + branch;
        const Int32 prefix = first == 0 ? 0 : first == 1 ? load : load + alu;
        maxMaster = GoPollPrefixClocks(first + count, load, alu, period) - prefix;
    }
#if SNESTICLE_ROMLAB
    const Int32 checkPeriod = load + alu + branch;
    const Int32 checkPrefix = first == 0 ? 0 : first == 1 ? load : load + alu;
    ASSERT(maxMaster == GoPollPrefixClocks(first + count, load, alu, checkPeriod) - checkPrefix);
#endif
    // Same unit as RunMasterCycles and individual instruction costs.
    // CLSR affects the cost of each fetch/event, not the incoming budget.
    // debtClocks is lazy-sync debt fused as a prefix and capClocks
    // bounds the GSU advance at the line-end clamp, exactly as in
    // RunBitPollSpan: STOP inside the debt is returned at the first
    // poll opcode, so the caller asserts IRQ after that opcode --
    // the same boundary the one-opcode fallback sync would assert
    // it at, never before the LDA.
    const Int32 totalMaster = debtClocks + maxMaster;
    const Int32 masterAdvance = capClocks >= 0 && capClocks < totalMaster
        ? capClocks : totalMaster;
    Int32 remaining = m_nCycleBudget + masterAdvance;
    if (remaining > 0 && m_bGo) remaining = RunActiveCycles(remaining);
    if (m_bGo)
    {
        m_nCycleBudget = remaining;
        return count;
    }
    Int32 master;
    Int32 ops;
    {
        const Int32 period = load + alu + branch;
        const Int32 prefix = first == 0 ? 0 : first == 1 ? load : load + alu;
        // Invert the instruction-entry rule: overshoot belongs to the
        // boundary that started STOP, not its nominal completion time.
        // STOP inside the fused debt maps to the first opcode.
        const Int32 required = masterAdvance - remaining - m_LastStepClocks + 1;
        const Int32 need = prefix + (required - debtClocks > 1
            ? required - debtClocks : 1);
        const Int32 before = (need - 1) / period;
        const Int32 within = need - before * period;
        const Int32 phase = within <= load ? 1 : within <= load + alu ? 2 : 3;
        ops = before * 3 + phase - first;
        master = before * period + (phase == 1 ? load :
                                   phase == 2 ? load + alu : period) - prefix;
#if SNGSU_JIT_AGG
        // AGG overshoot: STOP may retire past this poll span. The CPU
        // still consumes only the span; STOP is observed at its end
        // (late), never by inventing poll opcodes past the span.
        if (ops > count) { ops = count; master = maxMaster; }
#endif
        // Idle clocks only up to that opcode's end, never past the cap.
        const Int32 idleTarget = debtClocks + master < masterAdvance
            ? debtClocks + master : masterAdvance;
        remaining -= masterAdvance - idleTarget;
        if (remaining > 0)
        {
            AdvanceClocks(remaining);
            remaining = 0;
        }
    }
    m_nCycleBudget = remaining;
    return ops;
}

Int32 SNGSU::RunBitPollSpan(Int32 count, Int32 first, Int32 lda, Int32 bit,
                            Int32 branch, Int32 ioCycle,
                            Int32 knownMasterSpan, Bool *observedGo,
                            Int32 debtClocks, Int32 capClocks)
{
    // Sequence: LDA(0) once, then BIT(odd)/BNE(even) forever. The caller
    // ends the span on a BIT so the final SFR high-byte flags/open-bus are
    // the values at that BIT's own high read.
    auto opCost = [&](Int32 op) -> Int32 {
        return op == 0 ? lda : (op & 1) ? bit : branch;
    };
    Int32 maxMaster = knownMasterSpan;
    if (maxMaster < 0)
    {
        maxMaster = 0;
        for (Int32 i = 0; i < count; ++i) maxMaster += opCost(first + i);
    }
    // debtClocks is lazy-sync debt fused as a prefix: the GSU timeline
    // starts debtClocks before the first poll opcode, so STOP inside
    // the debt is observed by the first BIT exactly as the separate
    // debt sync + interpreter BIT would observe it.
    // capClocks bounds the GSU advance itself (line-end clamp): the
    // interpreter BIT that crosses the line end traps with SyncGSUTo
    // clamped to the limit, so GO is observed as of the limit and the
    // clocks past it are paid by the next line's syncs. The CPU still
    // consumes the whole span; only the GSU advance stops at the cap.
    const Int32 totalMaster = debtClocks + maxMaster;
    const Int32 masterAdvance = capClocks >= 0 && capClocks < totalMaster
        ? capClocks : totalMaster;
    Int32 remaining = m_nCycleBudget + masterAdvance;
    if (remaining > 0 && m_bGo) remaining = RunActiveCycles(remaining);
    if (m_bGo)
    {
        m_nCycleBudget = remaining;
        *observedGo = TRUE;
        return maxMaster;
    }
    // STOP started at this master-clock offset (same inversion as
    // RunGoPollSpan). A BIT observes GO in its low-byte read, ioCycle
    // clocks before the opcode completes; find the first BIT whose low
    // read is at/after the STOP start. If STOP began after the last
    // low read, that BIT still saw GO set and the loop iterates once
    // more in the interpreter.
    const Int32 required = masterAdvance - remaining - m_LastStepClocks + 1;
    Int32 elapsed = maxMaster;
    *observedGo = TRUE;
    Int32 cumulative = debtClocks;
    for (Int32 i = 0; i < count; ++i)
    {
        const Int32 op = first + i;
        cumulative += opCost(op);
        // With a cap, the low read observes the GSU as of the cap when
        // its nominal clock is past it (the clamped trap sync).
        const Int32 lowRead = cumulative - ioCycle < masterAdvance
            ? cumulative - ioCycle : masterAdvance;
        if ((op & 1) && lowRead >= required)
        {
            elapsed = cumulative - debtClocks;
            *observedGo = FALSE;
            break;
        }
    }
    // Idle clocks only up to the observing BIT's end, and never past
    // the cap: clocks past the line end drain on the next line.
    const Int32 idleTarget = debtClocks + elapsed < masterAdvance
        ? debtClocks + elapsed : masterAdvance;
    remaining -= masterAdvance - idleTarget;
    if (remaining > 0)
    {
        AdvanceClocks(remaining);
        remaining = 0;
    }
    m_nCycleBudget = remaining;
    return elapsed;
}

Int32 SNGSU::RunPollIterationSpan(const Int32 *iterCosts,
                                  const Int32 *readOffsets, Int32 iters,
                                  Bool *observedStop, Int32 debtClocks,
                                  Int32 capClocks)
{
    // Same debt/cap/inversion contract as RunBitPollSpan, at whole
    // iteration granularity: the caller only exits the loop on the
    // BNE after an SFR read that observed GO clear, so no partial
    // iteration state ever needs materializing mid-span.
    Int32 maxMaster = 0;
    for (Int32 i = 0; i < iters; ++i) maxMaster += iterCosts[i];
    const Int32 totalMaster = debtClocks + maxMaster;
    const Int32 masterAdvance = capClocks >= 0 && capClocks < totalMaster
        ? capClocks : totalMaster;
    Int32 remaining = m_nCycleBudget + masterAdvance;
    if (remaining > 0 && m_bGo) remaining = RunActiveCycles(remaining);
    *observedStop = FALSE;
    if (m_bGo)
    {
        m_nCycleBudget = remaining;
        return iters;
    }
    const Int32 required = masterAdvance - remaining - m_LastStepClocks + 1;
    Int32 done = iters;
    Int32 elapsed = maxMaster;
    Int32 cumulative = debtClocks;
    for (Int32 i = 0; i < iters; ++i)
    {
        if (readOffsets[i] >= 0)
        {
            const Int32 read = cumulative + readOffsets[i] < masterAdvance
                ? cumulative + readOffsets[i] : masterAdvance;
            if (read >= required)
            {
                done = i + 1;
                elapsed = cumulative - debtClocks + iterCosts[i];
                *observedStop = TRUE;
                break;
            }
        }
        cumulative += iterCosts[i];
    }
    const Int32 idleTarget = debtClocks + elapsed < masterAdvance
        ? debtClocks + elapsed : masterAdvance;
    remaining -= masterAdvance - idleTarget;
    if (remaining > 0)
    {
        AdvanceClocks(remaining);
        remaining = 0;
    }
    m_nCycleBudget = remaining;
    return done;
}

#undef SNGSU_ALWAYS_INLINE

