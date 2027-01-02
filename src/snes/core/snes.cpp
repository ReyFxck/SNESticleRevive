/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snes behavior for the SNES emulation core.
 */

#ifndef SNGSU_STOP_FREE_QUANTUM
#define SNGSU_STOP_FREE_QUANTUM 1
#endif

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "types.h"
#include "snes.h"
#include "snst010.h"
extern "C" {
#include "sncpu_c.h"
}

/* Match the SNES cartridge address-line mirroring for non-power-of-two ROMs. */
static Uint32 SnesSuperFXMirrorRomOffset(Uint32 uSize, Uint32 uPos)
{
	Uint32 uMask;
	if (uSize && !(uSize & (uSize - 1))) return uPos & (uSize - 1);
	if (uSize == 0 || uPos < uSize)
		return (uSize == 0) ? 0 : uPos;
	uMask = 0x80000000u;
	while (!(uPos & uMask)) uMask >>= 1;
	if (uSize <= (uPos & uMask))
		return SnesSuperFXMirrorRomOffset(uSize, uPos - uMask);
	return uMask + SnesSuperFXMirrorRomOffset(uSize - uMask, uPos - uMask);
}

static Uint8 SnesSuperFXSnoozeVector(Uint32 uAddr)
{
	switch (uAddr & 0x0F)
	{
	case 0x0: case 0x2: case 0x6: case 0x8: case 0xC: return 0x00;
	case 0x4: return 0x04;
	case 0xA: return 0x08;
	case 0xE: return 0x0C;
	default:  return 0x01;
	}
}


#include "rendersurface.h"
#include "mixbuffer.h"
#include "console.h"
#include "prof.h"
#include "sntiming.h"
#include "sndebug.h"
#include "sndbglog.h"
#include "sntargetprofile.h"
#include "snppubglinecache.h"
#include "snppuvramstamp.h"

#if SNES_TARGET_PROFILE
SnesTargetProfileFrameT g_SnesTargetProfile;
Bool g_SnesTargetProfileEnabled = FALSE;
#endif

#ifndef SNESTICLE_ROMLAB
#define SNESTICLE_ROMLAB 0
#endif

#if SNESTICLE_ROMLAB
// Trace runs keep every instruction; the ROM Lab differential test opts in.
Bool g_RomLabSCPUPollFastPath = FALSE;
Bool g_RomLabSA1ROMPollOnly = FALSE;
Bool g_RomLabWRAMPollFastPath = TRUE;
Uint64 g_RomLabWRAMPollSkipped = 0;
Uint64 g_RomLabBlockMoveBytes = 0;
Uint64 g_RomLabAPUPollReads = 0;
Uint64 g_RomLabSCPUPollSkipped = 0;
Uint64 g_RomLabSCPUPollExecuted = 0;
extern "C" void SnesRomLabTraceCpuHandledOpcode(SNCpuT *pCpu, Uint32 uPC, Uint8 uOpcode);
extern "C" void SnesRomLabTraceUnhandledAccess(SNCpuT *pCpu,
    Uint32 uAddr, Uint8 uValue, Uint8 uFlags);
#define ROMLAB_UNHANDLED(_cpu, _addr, _value, _flags) \
    SnesRomLabTraceUnhandledAccess((_cpu), (_addr), (_value), (_flags))
#else
#define ROMLAB_UNHANDLED(_cpu, _addr, _value, _flags) ((void)0)
#endif

// --- diagnostico de TIMING (ver sndbglog.h) ---
#if SNDBG_LOG
SnesDbgHUDT g_SnesDbgHUD;
static Uint32 g_TmgFrameStart = 0;   // COP0 cycle no inicio do frame
static Uint32 g_TmgWinFrames  = 0;   // frames acumulados na janela
static Uint64 g_TmgWinSumCyc  = 0;   // 64-bit: nao transborda em jogos travados
static Uint32 g_TmgWinMinCyc  = 0xFFFFFFFFu;
static Uint32 g_TmgWinMaxCyc  = 0;   // pior frame (ciclos) na janela
static Uint32 g_TmgWinSlowFrames = 0;
// Two buckets of actual pad-1 direction state, sampled once per frame.
// No extra cycle reads or opcode instrumentation are needed.
struct GSUMotionWindow {
    Uint32 frames, slow, maxTicks;
    Uint64 core, gsu, ppu, retired, outside, fills;
};
static GSUMotionWindow g_GSUMotion[2] = {};

static Uint64 g_TmgWinSumM7   = 0;   // soma de ciclos do Mode-7 na janela
static Uint64 g_TmgWinSumObj  = 0;   // soma de ciclos de sprites na janela
static Uint64 g_TmgWinSumPPU  = 0;
static Uint64 g_TmgWinSumCPU  = 0;
static Uint64 g_TmgWinSumSA1  = 0;
// Sample 1/64 of advancing SA-1 syncs; avoid 3 extra Count reads per slice.
static Uint32 g_SA1SyncCalls = 0, g_SA1SyncNoAdvance = 0, g_SA1SyncSamples = 0;
static Uint64 g_SA1SampleBus = 0, g_SA1SampleStep = 0, g_SA1SampleIRQ = 0;

enum SA1SyncSource {
    SA1SyncScanline, SA1SyncRegisters, SA1SyncIRAMRead, SA1SyncIRAMWrite,
    SA1SyncBWRAMRead, SA1SyncBWRAMWrite, SA1SyncPoll, SA1SyncSourceCount
};
struct SA1SyncSite {
    Uint32 pc, address, samples;
    Uint64 cycles;
};
struct SA1SyncProfile {
    Uint32 samples, omitted;
    Uint64 cycles;
    SA1SyncSite sites[64];
};
static SA1SyncProfile g_SA1SyncProfile[SA1SyncSourceCount];
static SA1SyncSource g_SA1SyncSource;
static Uint32 g_SA1SyncAddress, g_SA1SyncPC;

struct SA1BWMoveProfile {
    Uint32 moves, sampled, bytes, entryChanges, stepChanges;
    Uint32 movesWithChanges, cc1Changes;
    Uint32 samePC, stopOrWait, pairedMoves, pairedBytes;
};
static SA1BWMoveProfile g_SA1BWMoveProfile;

static void SnesDbgReportSA1BWMove()
{
    const SA1BWMoveProfile &p = g_SA1BWMoveProfile;
    if (!p.sampled && !p.pairedBytes) return;
    DLog("[snes-sa1-bwram-move] moves=%u sampled=%u bytes=%u changed-from-entry=%u changed-at-read=%u moves-with-changes=%u cc1-transitions=%u same-sa1-pc=%u stopped-or-waiting=%u paired-moves=%u paired-bytes=%u",
        (unsigned)p.moves, (unsigned)p.sampled, (unsigned)p.bytes,
        (unsigned)p.entryChanges, (unsigned)p.stepChanges,
        (unsigned)p.movesWithChanges, (unsigned)p.cc1Changes,
        (unsigned)p.samePC, (unsigned)p.stopOrWait,
        (unsigned)p.pairedMoves, (unsigned)p.pairedBytes);
}

static void SnesDbgSampleSA1Sync(Uint32 cycles)
{
    SA1SyncProfile &profile = g_SA1SyncProfile[g_SA1SyncSource];
    ++profile.samples;
    profile.cycles += cycles;
    const Uint32 pc = g_SA1SyncPC & 0xffffffu;
    const Uint32 start = ((pc * 2654435761u) >> 26) & 63u;
    for (Uint32 offset = 0; offset < 64u; ++offset) {
        SA1SyncSite &site = profile.sites[(start + offset) & 63u];
        if (site.samples && site.pc != pc) continue;
        site.pc = pc;
        site.address = g_SA1SyncAddress;
        ++site.samples;
        site.cycles += cycles;
        return;
    }
    ++profile.omitted;
}

static void SnesDbgReportSA1Sync()
{
    static const char *const names[] = {
        "scanline", "registers", "iram-read", "iram-write",
        "bwram-read", "bwram-write", "poll"
    };
    for (Uint32 i = 0; i < SA1SyncSourceCount; ++i) {
        const SA1SyncProfile &profile = g_SA1SyncProfile[i];
        if (!profile.samples) continue;
        const SA1SyncSite *first = NULL;
        const SA1SyncSite *second = NULL;
        for (Uint32 j = 0; j < 64u; ++j) {
            const SA1SyncSite &site = profile.sites[j];
            if (!site.samples) continue;
            if (!first || site.cycles > first->cycles) {
                second = first;
                first = &site;
            } else if (!second || site.cycles > second->cycles) {
                second = &site;
            }
        }
        DLog("[snes-sa1-sync-source] source=%s samples=%u cycles=%llu omitted=%u",
            names[i], (unsigned)profile.samples,
            (unsigned long long)profile.cycles, (unsigned)profile.omitted);
        const SA1SyncSite *top[] = {first, second};
        for (Uint32 j = 0; j < 2u && top[j]; ++j) {
            DLog("[snes-sa1-sync-site] source=%s pc=%06X addr=%06X samples=%u cycles=%llu",
                names[i], (unsigned)top[j]->pc, (unsigned)top[j]->address,
                (unsigned)top[j]->samples, (unsigned long long)top[j]->cycles);
        }
    }
}

static Uint32 g_WRAMPollSkipped = 0, g_HVBJOYPollSkipped = 0;
static Uint32 g_CPUBlockMoveBytes = 0, g_CPUAPUPollReads = 0;
static Uint32 g_SCPUPollVBlank = 0, g_SCPUPollIRAM = 0, g_SCPUPollIRAMExecuted = 0, g_SCPUPollWordReads = 0, g_SCPUPollROM = 0;
static Uint32 g_SA1PairedAttempts=0, g_SA1PairedBlocks=0, g_SA1PairedSyncs=0, g_SA1PairedReads=0;
static Uint64 g_SA1PairedCycles=0, g_SA1StatusCycles=0;
static Uint32 g_SA1StatusAttempts=0, g_SA1StatusEligible=0, g_SA1StatusBlocks=0, g_SA1StatusReads=0, g_SA1StatusNativeWords=0;
static Uint32 g_GSUPollOps = 0, g_GSUPollBatchedOps = 0;
static Uint32 g_DbgGSUSyncCalls[2] = {}, g_DbgGSUBatchCalls = 0;
static Uint32 g_DbgGSUStopFreeRuns = 0, g_DbgGSUStopFreeClocks = 0;
static Uint32 g_DbgGSURomMapped = 0, g_DbgGSURomRevoked = 0;
static Uint32 g_DbgGSURamMapped = 0, g_DbgGSURamRevoked = 0;
static Uint64 g_DbgGSUSyncTicks[2] = {}, g_DbgGSUBatchTicks = 0;
// Entry sampling (not retired-opcode counts), one every 32 advancing
// active slices. No instrumentation in the instruction interpreter.
static Uint32 g_DbgGSUSampleCounter = 0, g_DbgGSUSampleCount = 0;
static Uint32 g_DbgGSUSampleCache = 0, g_DbgGSUSampleRom = 0, g_DbgGSUSampleRam = 0;
static Uint32 g_DbgGSUSampleOps[256] = {};
static Uint32 g_DbgGSUOutsideOps[256] = {};
static Uint32 g_DbgGSUOutsideSamples = 0, g_DbgGSUFillSamples = 0;
static Uint32 g_DbgGSUPairOps[2][256] = {};
static Uint32 g_GSUSliceSamples[4] = {};
static Uint64 g_GSUSliceSampleTicks[4] = {};
static Uint64 g_GSUSliceSampleInstructions[4] = {};
static Uint32 g_GSULoopDistance[4] = {};
// Bounded sampled signature table (not a decoder and never used to alter
// emulation). Preserve actual bytes to guide the next hotpath specialization.
struct GSULoopTraceSample { Uint64 bytes; Uint32 count; Uint16 target; Uint8 width, bank; };
static GSULoopTraceSample g_GSULoopTraces[64] = {};
static Uint32 g_GSULoopTraceUnknown = 0, g_GSULoopTraceOverflow = 0;
static void SampleGSULoopTrace(const SNGSU &gsu)
{
    Uint8 code[8];
    const Uint8 width = gsu.SampleLoopTrace(code);
    if (!width) { ++g_GSULoopTraceUnknown; return; }
    Uint64 bytes = 0;
    Uint32 hash = 2166136261u ^ width;
    for (unsigned i = 0; i < width; ++i)
    {
        bytes |= (Uint64)code[i] << (i * 8);
        hash = (hash ^ code[i]) * 16777619u;
    }
    for (unsigned i = 0; i < 64; ++i)
    {
        GSULoopTraceSample &slot = g_GSULoopTraces[(hash + i) & 63u];
        if (!slot.count)
        {
            slot.bytes = bytes;
            slot.width = width;
            slot.target = gsu.GetReg(13);
            slot.bank = gsu.GetProgramBank();
            slot.count = 1;
            return;
        }
        if (slot.width == width && slot.bytes == bytes) { ++slot.count; return; }
    }
    ++g_GSULoopTraceOverflow;
}
// 0: no pending/cache hit; 1: RAM pending; 2: ROM pending; 3: cache miss.
// An entry bucket does not claim to classify all instructions in a span.
static __attribute__((noinline)) Int32 SampleGSUSliceFull(const SNGSU &gsu)
{
    ++g_DbgGSUSampleCount;
    const Uint8 op = gsu.GetPipeline();
    ++g_DbgGSUSampleOps[op];
    const Bool cacheHit = gsu.SampleNextCacheHit();
    g_DbgGSUSampleCache += cacheHit;
    if (!cacheHit)
    {
        if (gsu.SampleNextOutsideCache())
        {
            ++g_DbgGSUOutsideSamples;
            ++g_DbgGSUOutsideOps[op];
        }
        else ++g_DbgGSUFillSamples;
    }
    if (cacheHit && (op == 0xD1 || op == 0x3C))
        ++g_DbgGSUPairOps[op == 0x3C][gsu.SampleNextCachedByte()];
    g_DbgGSUSampleRom += gsu.SampleRomPending();
    g_DbgGSUSampleRam += gsu.SampleRamPending();
    if (op == 0xD1 || op == 0x3C)
    {
        const Uint16 dist = gsu.SampleLoopDistance();
        ++g_GSULoopDistance[dist == 1 ? 0 : dist <= 8 ? 1 : dist <= 32 ? 2 : 3];
        SampleGSULoopTrace(gsu);
    }
    const Int32 group = !cacheHit ? 3 : gsu.SampleRomPending() ? 2 :
                        gsu.SampleRamPending() ? 1 : 0;
    ++g_GSUSliceSamples[group];
    return group;
}
static inline Int32 SampleGSUSlice(const SNGSU &gsu)
{
    return (++g_DbgGSUSampleCounter & 31u) ? -1 : SampleGSUSliceFull(gsu);
}
static Uint64 g_TmgWinSumGSU  = 0;
static Uint64 g_TmgWinSumMDMA = 0;
static Uint64 g_TmgWinSumHDMA = 0;
static Uint64 g_TmgWinSumAPU  = 0;
static Uint64 g_TmgWinSumMix  = 0;
static Uint64 g_TmgWinSumBlend = 0;
static Uint64 g_TmgWinSumPPUSync = 0;
static Uint64 g_TmgWinSumBGInfo = 0;
static Uint64 g_TmgWinSumBGOffset = 0;
static Uint64 g_TmgWinSumBGMap = 0;
static Uint64 g_TmgWinSumBGChr = 0;
static Uint64 g_TmgWinSumBGLineValidate = 0;
static Uint64 g_TmgWinSumBGLineRestore = 0;
static Uint64 g_TmgWinSumBGLineStore = 0;
static Uint64 g_TmgWinSumBGMain = 0;
static Uint64 g_TmgWinSumBGSub = 0;
static Uint64 g_TmgWinSumColorMath = 0;
static Uint64 g_TmgWinSumObjUpdate = 0;
static Uint64 g_TmgWinSumObjFetch = 0;
static Uint64 g_TmgWinSumObjDraw = 0;
static Uint64 g_TmgWinSumHDMAData = 0;
static Uint64 g_TmgWinSumHDMATable = 0;
// Nested SyncPPU cycles, attributed to the caller without extra Count reads.
static Uint64 g_TmgWinSumCPUSync = 0, g_TmgWinSumCPUAPU = 0;
static Uint64 g_TmgWinSumHDMASync = 0;
static Uint32 g_TmgCycCPUSync = 0, g_TmgCycCPUAPU = 0;
static Uint32 g_TmgCycHDMASync = 0;
static Int32  g_TmgIrqLineMin = 9999;
static Int32  g_TmgIrqLineMax = -1;
static Uint32 g_TmgIrqCount   = 0;   // total de H-IRQs na janela
static Uint32 g_TmgIrqRearms  = 0;   // timer H/V reprogramado na linha ativa
static Uint32 g_TmgIrqInstant = 0;   // novo compare ja ficou atras do feixe
static Uint32 g_TmgFrameNo    = 0;
// acumuladores por frame (externados, alimentados em snppurender8.cpp)
Uint32 g_TmgCycM7  = 0;
Uint32 g_TmgCycObj = 0;
Uint32 g_TmgCycPPU = 0;
Uint32 g_TmgCycCPU = 0;
Uint32 g_TmgCycSA1 = 0;
Uint32 g_TmgCycGSU = 0;
Uint32 g_TmgCycMDMA = 0;
Uint32 g_TmgCycHDMA = 0;
Uint32 g_TmgCycAPU = 0;
Uint32 g_TmgCycMix = 0;
Uint32 g_TmgCycBlend = 0;
Uint32 g_DbgFrameBlendTicks[6] = {};
Uint32 g_DbgFrameModes[8] = {};
Uint32 g_TmgCycPPUSync = 0;
Uint32 g_TmgCycBGInfo = 0;
Uint32 g_TmgCycBGOffset = 0;
Uint32 g_TmgCycBGMap = 0;
Uint32 g_TmgCycBGChr = 0;
Uint32 g_TmgCycBGLineValidate = 0;
Uint32 g_TmgCycBGLineRestore = 0;
Uint32 g_TmgCycBGLineStore = 0;
Uint32 g_TmgCycBGMain = 0;
Uint32 g_TmgCycBGSub = 0;
Uint32 g_TmgCycColorMath = 0;
Uint32 g_TmgCycObjUpdate = 0;
Uint32 g_TmgCycObjFetch = 0;
Uint32 g_TmgCycObjDraw = 0;
Uint32 g_TmgCycHDMAData = 0;
Uint32 g_TmgCycHDMATable = 0;

Uint32 g_DbgOAMWrites = 0;
Uint32 g_DbgOAMBlockFast = 0;
Uint32 g_DbgOAMBlockBytes = 0;
Uint32 g_DbgOAMBlockIdentical = 0;
Uint32 g_DbgVRAMWrites = 0;
Uint32 g_DbgVRAMIdenticalBytes = 0;
Uint32 g_DbgVRAMIdenticalBlocks = 0;
Uint32 g_DbgCGRAMWrites = 0;
Uint32 g_DbgCGRAMCommits = 0;
Uint32 g_DbgCGRAMUnchanged = 0;
Uint32 g_DbgCGRAMBackdropDirect = 0, g_DbgCGRAMBackdropRedirect = 0;
Uint32 g_DbgCGRAMBackdropRepairs = 0;
Uint32 g_DbgCGRAMBackdropLastHV = 0, g_DbgCGRAMBackdropLastAddr = 0;
Uint32 g_DbgVideoRenderedFrames = 0;
Uint32 g_DbgVideoSkippedFrames = 0;
Uint32 g_DbgHostRefreshHz = 60;
Uint32 g_DbgFrameReportCycles = 0;
Uint32 g_DbgFrameCoreCycles = 0;
Uint32 g_DbgSessionId = 0;
Uint32 g_DbgObjEnabledLines = 0;
Uint32 g_DbgObjOamRefs = 0;
Uint32 g_DbgObjTiles = 0;
Uint32 g_DbgObjCacheHits = 0;
Uint32 g_DbgObjCacheMisses = 0;
Uint32 g_DbgObjCacheInvalidations = 0;
Uint32 g_DbgAudioSamples = 0;
Uint32 g_DbgAudioMixCalls = 0;
Uint32 g_DbgAudioZeroMixes = 0;
Uint32 g_DbgAudioMinSamples = 0xFFFFFFFFu;
Uint32 g_DbgAudioMaxSamples = 0;
Uint32 g_DbgObjOpaqueTiles = 0;
Uint32 g_DbgObjCandidatePixels = 0;
Uint32 g_DbgObjDrawnPixels = 0;
Uint32 g_DbgObjClippedTiles = 0;
Uint32 g_DbgObjEmptyLines = 0;
Uint32 g_DbgObjRangeLimitLines = 0;
Uint32 g_DbgObjLimitLines = 0;
Uint8  g_DbgObjOBSEL = 0;
Uint8  g_DbgObjTM = 0;
Uint8  g_DbgObjTS = 0;
Uint16 g_DbgObjPriority = 0;
Uint32 g_DbgPPUSyncCalls = 0;
Uint32 g_DbgPPURenderLines = 0;
Uint32 g_DbgDMAStarts = 0;
Uint32 g_DbgDMAReadBytes = 0;
Uint32 g_DbgDMAOAMBytes = 0;
Uint32 g_DbgDMAVRAMBytes = 0;
Uint32 g_DbgMDMAZeroCopyBytes = 0;
Uint32 g_DbgMDMAOtherZeroCopyBytes = 0;
Uint32 g_DbgMDMAWorkRAMBytes = 0;
Uint32 g_DbgDMACGRAMBytes = 0;
Uint32 g_DbgDMAOtherBytes = 0;
Uint32 g_DbgDMAWraps = 0;
Uint32 g_DbgDMAMaxBytes = 0;
Uint32 g_DbgDMALargeCGRAMStarts = 0;
Uint32 g_DbgDMAFixedTrapBytes = 0;
Uint32 g_DbgDMAModes[8] = {0,0,0,0,0,0,0,0};
Uint32 g_DbgHDMAScrollBytes = 0;
Uint32 g_DbgHDMACGRAMBytes = 0;
Uint32 g_DbgHDMACGRAMFastBytes = 0;
Uint32 g_DbgHDMACGADDFastBytes = 0;
Uint32 g_DbgHDMAGroupBytes = 0;
Uint32 g_DbgHDMAScrollDirectBytes = 0;
Uint32 g_DbgHDMAOtherDirectBytes = 0;
static Uint32 g_DbgPPUQueueOnlySyncs = 0;
static Uint64 g_DbgPPUQueueOnlyTicks = 0;
Uint32 g_DbgHDMAPairedWrites = 0;
Uint32 g_DbgHDMAWindowColorBytes = 0;
Uint32 g_DbgHDMAOtherBytes = 0;
Uint32 g_DbgPPUQueuedWrites = 0;
Uint32 g_DbgPPUAppliedWrites = 0;
Uint32 g_DbgPPUQueueFull = 0;
Uint32 g_DbgHDMALines = 0;
Uint32 g_DbgHDMAActiveChannels = 0;
Uint32 g_DbgHDMATransferChannels = 0;
Uint32 g_DbgBGActiveLayers = 0;
Uint32 g_DbgBGMapReloads = 0;
Uint32 g_DbgBGChrRows = 0;
Uint32 g_DbgBGChrBlankRows = 0;
Uint32 g_DbgBGChrRepeatRows = 0;
Uint32 g_DbgBGChrRowsByDepth[3] = {0,0,0};
Uint32 g_DbgBGChrCacheHits = 0;
Uint32 g_DbgBGChrCacheMisses = 0;
Uint32 g_DbgBGChrCacheBypasses = 0;
Uint32 g_DbgBGChrCacheInvalidations = 0;
Uint32 g_DbgBGLineCacheHits = 0;
Uint32 g_DbgBGLineEarlyHits = 0;
Uint32 g_DbgBGLineBorrowed = 0;
Uint32 g_DbgMode2Cache[2][4] = {};
Uint32 g_DbgOptMapHits = 0, g_DbgOptMapBypass = 0;
Uint32 g_DbgBGLineCacheMisses = 0;
Uint32 g_DbgBGLineCacheScrolls = 0;
Uint32 g_DbgBGLineCacheBypasses = 0;
Uint32 g_DbgBGLineMaskFastBlank = 0;
Uint32 g_DbgBGLineMaskFastPriZero = 0;
Uint32 g_DbgBGLineMaskFastPriSame = 0;
Uint32 g_DbgBGLineMaskFastMixed = 0;
Uint32 g_DbgHiresLineCacheHits = 0;
Uint32 g_DbgHiresLineCacheMisses = 0;
Uint32 g_DbgHiresLineCacheBypasses = 0;
Uint32 g_DbgPPUModeLines[8] = {0,0,0,0,0,0,0,0};
Uint32 g_DbgPPUModeChanges = 0;
Uint8  g_DbgPPULastMode = 0xFF;
Uint32 g_DbgPPUMainLayerLines[4] = {0,0,0,0};
Uint32 g_DbgPPUSubLayerLines[4] = {0,0,0,0};
Uint32 g_DbgPPUFetchLayerLines[4] = {0,0,0,0};
Uint32 g_DbgPPUForcedBlankLines = 0;
Uint32 g_DbgPPUMosaicLines = 0;
Uint32 g_DbgPPUOffsetLines = 0;
Uint32 g_DbgPPUWindowLines = 0;
Uint32 g_DbgPPUColorMathLines = 0;
Uint32 g_DbgWindowMaskCacheHits = 0;
Uint32 g_DbgWindowMaskCacheMisses = 0;
Uint32 g_DbgWindowMaskCacheBypasses = 0;
Uint32 g_DbgColorAttrCacheHits = 0;
Uint32 g_DbgColorAttrCacheMisses = 0;
Uint32 g_DbgColorAttrCacheBypasses = 0;
Uint32 g_DbgPPUDirectColorLines = 0;
Uint32 g_DbgPPUInterlaceLines = 0;
Uint32 g_DbgPPUObjInterlaceLines = 0;
Uint32 g_DbgPPUOverscanLines = 0;
Uint32 g_DbgPPUHiresLines = 0;
Uint32 g_DbgPPUExtBGLines = 0;
Uint32 g_DbgChipReads[SNDBG_CHIP_COUNT] = {0,0,0,0,0,0};
Uint32 g_DbgChipWrites[SNDBG_CHIP_COUNT] = {0,0,0,0,0,0};
Uint32 g_DbgSDD1DmaTransfers = 0;
Uint32 g_DbgSDD1DecompressedBytes = 0;
Uint32 g_DbgSDD1Remaps = 0;
Uint32 g_DbgSDD1SourceFailures = 0;
Bool   g_DbgCaptureActive = FALSE;
Uint32 g_DbgCaptureFrameNo = 0;
Uint32 g_DbgCaptureReasons = 0;
#if SNDBG_DEEP
Uint32 g_DbgCapturePendingReasons = 0;
Uint32 g_DbgPPURegWrites[0x40] = {0};
static Uint32 g_DbgCaptureCooldown = 0;
static Uint32 g_DbgCaptureSessionFrame = 0;
#endif
// contagem de acessos ao DSP por janela (diagnostico de carga)
static Uint32 g_ST010Ops[9]={}, g_ST010RasterHits=0;
static Uint64 g_ST010Cycles[9]={};
static Uint32 g_TmgDspRd = 0;
static Uint32 g_TmgDspWr = 0;
static Uint64 g_TmgDSP4Ticks = 0;
static Uint32 g_TmgDSP4Data = 0, g_TmgDSP4Samples = 0;

#if SNDBG_DEEP
// Bases por frame para detectar o instante em que os sprites colapsam sem
// despejar uma linha de log a cada frame.
static Uint32 g_DbgFrameBaseOAM = 0;
static Uint32 g_DbgFrameBaseVRAM = 0;
static Uint32 g_DbgFrameBaseCGRAM = 0;
static Uint32 g_DbgFrameBaseEnabled = 0;
static Uint32 g_DbgFrameBaseRefs = 0;
static Uint32 g_DbgFrameBaseTiles = 0;
static Uint32 g_DbgFrameBaseOpaque = 0;
static Uint32 g_DbgFrameBaseCandidate = 0;
static Uint32 g_DbgFrameBaseDrawn = 0;
static Uint32 g_DbgPrevObjDrawn = 0;
static Uint32 g_DbgPrevObjCandidate = 0;
static Uint32 g_DbgObjEventCooldown = 0;

static Uint32 SnesDbgHash32(const void *pData, Uint32 nBytes)
{
	const Uint8 *p = (const Uint8 *)pData;
	Uint32 h = 2166136261u;
	while (nBytes--)
	{
		h ^= *p++;
		h *= 16777619u;
	}
	return h;
}
#endif

/* A report window and a game session have different lifetimes. Keeping the
   reset policy in one place prevents a newly loaded ROM from inheriting the
   previous game's counters, capture cooldown or last PPU mode. */
static void SnesDbgResetWindow(void)
{
	g_TmgWinFrames = 0;
	g_TmgWinSumCyc = 0;
	g_TmgWinMinCyc = 0xFFFFFFFFu;
	g_TmgWinMaxCyc = 0;
	g_TmgWinSlowFrames = 0;
    memset(g_GSUMotion, 0, sizeof(g_GSUMotion));
	g_TmgWinSumM7 = 0;
	g_TmgWinSumObj = 0;
	g_TmgWinSumPPU = 0;
	g_TmgWinSumCPU = 0;
	g_TmgWinSumSA1 = 0;
	g_SA1SyncCalls = g_SA1SyncNoAdvance = g_SA1SyncSamples = 0;
	g_SA1SampleBus = g_SA1SampleStep = g_SA1SampleIRQ = 0;
    memset(g_SA1SyncProfile, 0, sizeof(g_SA1SyncProfile));
    memset(&g_SA1BWMoveProfile, 0, sizeof(g_SA1BWMoveProfile));
	g_WRAMPollSkipped = g_HVBJOYPollSkipped = 0;
	g_CPUBlockMoveBytes = g_CPUAPUPollReads = 0;
	g_SNCPUPlainWordReads = g_SNCPUPlainWordWrites = 0;
	g_SCPUPollVBlank = g_SCPUPollIRAM = g_SCPUPollIRAMExecuted = g_SCPUPollWordReads = g_SCPUPollROM = 0;
	g_SA1PairedAttempts=g_SA1PairedBlocks=g_SA1PairedSyncs=g_SA1PairedReads=0; g_SA1PairedCycles=0;
    g_SA1StatusAttempts=g_SA1StatusEligible=g_SA1StatusBlocks=g_SA1StatusReads=g_SA1StatusNativeWords=0; g_SA1StatusCycles=0;
	g_GSUPollOps = g_GSUPollBatchedOps = 0;
    memset(g_DbgGSUSyncCalls, 0, sizeof(g_DbgGSUSyncCalls));
    g_DbgGSUStopFreeRuns = g_DbgGSUStopFreeClocks = 0;
    memset(g_DbgGSUSyncTicks, 0, sizeof(g_DbgGSUSyncTicks));
    g_DbgGSUBatchCalls = 0;
    g_DbgGSURomMapped = g_DbgGSURomRevoked = 0;
    g_DbgGSURamMapped = g_DbgGSURamRevoked = 0;
    g_DbgGSUBatchTicks = 0;
    g_DbgGSUSampleCounter = g_DbgGSUSampleCount = 0;
    g_DbgGSUSampleCache = g_DbgGSUSampleRom = g_DbgGSUSampleRam = 0;
    memset(g_DbgGSUSampleOps, 0, sizeof(g_DbgGSUSampleOps));
    memset(g_DbgGSUOutsideOps, 0, sizeof(g_DbgGSUOutsideOps));
    g_DbgGSUOutsideSamples = g_DbgGSUFillSamples = 0;
    memset(g_DbgGSUPairOps, 0, sizeof(g_DbgGSUPairOps));
    memset(g_GSUSliceSamples, 0, sizeof(g_GSUSliceSamples));
    memset(g_GSUSliceSampleTicks, 0, sizeof(g_GSUSliceSampleTicks));
    memset(g_GSUSliceSampleInstructions, 0, sizeof(g_GSUSliceSampleInstructions));
    memset(g_GSULoopDistance, 0, sizeof(g_GSULoopDistance));
    memset(g_GSULoopTraces, 0, sizeof(g_GSULoopTraces));
    g_GSULoopTraceUnknown = g_GSULoopTraceOverflow = 0;
	g_TmgWinSumGSU = 0;
	g_TmgWinSumMDMA = 0;
	g_TmgWinSumHDMA = 0;
	g_TmgWinSumAPU = 0;
	g_TmgWinSumMix = 0;
	g_TmgWinSumBlend = 0;
	g_TmgWinSumPPUSync = 0;
	g_TmgWinSumBGInfo = 0;
	g_TmgWinSumBGOffset = 0;
	g_TmgWinSumBGMap = 0;
	g_TmgWinSumBGChr = 0;
	g_TmgWinSumBGLineValidate = 0;
	g_TmgWinSumBGLineRestore = 0;
	g_TmgWinSumBGLineStore = 0;
	g_TmgWinSumBGMain = 0;
	g_TmgWinSumBGSub = 0;
	g_TmgWinSumColorMath = 0;
	g_TmgWinSumObjUpdate = 0;
	g_TmgWinSumObjFetch = 0;
	g_TmgWinSumObjDraw = 0;
	g_TmgWinSumHDMAData = 0;
	g_TmgWinSumHDMATable = 0;
	g_TmgWinSumCPUSync = g_TmgWinSumHDMASync = g_TmgWinSumCPUAPU = 0;
	g_TmgDspRd = 0;
	g_TmgDspWr = 0;
    memset(g_ST010Ops,0,sizeof(g_ST010Ops));
    memset(g_ST010Cycles,0,sizeof(g_ST010Cycles));
    g_ST010RasterHits=0;
	g_TmgDSP4Ticks = 0;
	g_TmgDSP4Data = g_TmgDSP4Samples = 0;
	g_TmgIrqCount = 0;
	g_TmgIrqRearms = 0;
	g_TmgIrqInstant = 0;
	g_TmgIrqLineMin = 9999;
	g_TmgIrqLineMax = -1;
	g_DbgOAMWrites = 0;
	g_DbgOAMBlockFast = g_DbgOAMBlockBytes = g_DbgOAMBlockIdentical = 0;
	g_DbgVRAMWrites = 0;
	g_DbgVRAMIdenticalBytes = 0;
	g_DbgVRAMIdenticalBlocks = 0;
	g_DbgCGRAMWrites = 0;
	g_DbgCGRAMCommits = 0;
	g_DbgCGRAMUnchanged = 0;
	g_DbgCGRAMBackdropDirect = g_DbgCGRAMBackdropRedirect = g_DbgCGRAMBackdropRepairs = 0;
	g_DbgCGRAMBackdropLastHV = g_DbgCGRAMBackdropLastAddr = 0;
	g_DbgVideoRenderedFrames = 0;
	g_DbgVideoSkippedFrames = 0;
	g_DbgObjEnabledLines = 0;
	g_DbgObjOamRefs = 0;
	g_DbgObjTiles = 0;
	g_DbgObjCacheHits = 0;
	g_DbgObjCacheMisses = 0;
	g_DbgObjCacheInvalidations = 0;
	g_DbgAudioSamples = 0;
	g_DbgAudioMixCalls = 0;
	g_DbgAudioZeroMixes = 0;
	g_DbgAudioMinSamples = 0xFFFFFFFFu;
	g_DbgAudioMaxSamples = 0;
	g_DbgObjOpaqueTiles = 0;
	g_DbgObjCandidatePixels = 0;
	g_DbgObjDrawnPixels = 0;
	g_DbgObjClippedTiles = 0;
	g_DbgObjEmptyLines = 0;
	g_DbgObjRangeLimitLines = 0;
	g_DbgObjLimitLines = 0;
	g_DbgPPUSyncCalls = 0;
	g_DbgPPURenderLines = 0;
	g_DbgDMAStarts = 0;
	g_DbgDMAReadBytes = 0;
	g_DbgDMAOAMBytes = 0;
	g_DbgDMAVRAMBytes = 0;
	g_DbgMDMAZeroCopyBytes = 0;
    g_DbgMDMAOtherZeroCopyBytes = 0;
    g_DbgMDMAWorkRAMBytes = 0;
	g_DbgDMACGRAMBytes = 0;
	g_DbgDMAOtherBytes = 0;
	g_DbgDMAWraps = 0;
	g_DbgDMAMaxBytes = 0;
	g_DbgDMALargeCGRAMStarts = 0;
	g_DbgDMAFixedTrapBytes = 0;
	memset(g_DbgDMAModes, 0, sizeof(g_DbgDMAModes));
	g_DbgHDMAScrollBytes = 0;
	g_DbgHDMACGRAMBytes = 0;
	g_DbgHDMACGRAMFastBytes = 0;
    g_DbgHDMACGADDFastBytes = 0;
    g_DbgHDMAGroupBytes = 0;
    g_DbgHDMAScrollDirectBytes = 0;
    g_DbgHDMAOtherDirectBytes = 0;
    g_DbgPPUQueueOnlySyncs = 0;
    g_DbgPPUQueueOnlyTicks = 0;
	g_DbgHDMAPairedWrites = 0;
	g_DbgHDMAWindowColorBytes = 0;
	g_DbgHDMAOtherBytes = 0;
	g_DbgPPUQueuedWrites = 0;
	g_DbgPPUAppliedWrites = 0;
	g_DbgPPUQueueFull = 0;
	g_DbgHDMALines = 0;
	g_DbgHDMAActiveChannels = 0;
	g_DbgHDMATransferChannels = 0;
	g_DbgBGActiveLayers = 0;
	g_DbgBGMapReloads = 0;
	g_DbgBGChrRows = 0;
	g_DbgBGChrBlankRows = 0;
	g_DbgBGChrRepeatRows = 0;
	memset(g_DbgBGChrRowsByDepth, 0, sizeof(g_DbgBGChrRowsByDepth));
	g_DbgBGChrCacheHits = 0;
	g_DbgBGChrCacheMisses = 0;
	g_DbgBGChrCacheBypasses = 0;
	g_DbgBGChrCacheInvalidations = 0;
	g_DbgBGLineCacheHits = 0;
	g_DbgBGLineEarlyHits = 0;
	g_DbgBGLineBorrowed = 0;
	memset(g_DbgMode2Cache, 0, sizeof(g_DbgMode2Cache));
    g_DbgOptMapHits = g_DbgOptMapBypass = 0;
	g_DbgBGLineCacheMisses = 0;
	g_DbgBGLineCacheScrolls = 0;
	g_DbgBGLineCacheBypasses = 0;
	g_DbgBGLineMaskFastBlank = 0;
	g_DbgBGLineMaskFastPriZero = 0;
	g_DbgBGLineMaskFastPriSame = 0;
	g_DbgBGLineMaskFastMixed = 0;
	g_DbgHiresLineCacheHits = 0;
	g_DbgHiresLineCacheMisses = 0;
	g_DbgHiresLineCacheBypasses = 0;
	memset(g_DbgPPUModeLines, 0, sizeof(g_DbgPPUModeLines));
	g_DbgPPUModeChanges = 0;
	memset(g_DbgPPUMainLayerLines, 0, sizeof(g_DbgPPUMainLayerLines));
	memset(g_DbgPPUSubLayerLines, 0, sizeof(g_DbgPPUSubLayerLines));
	memset(g_DbgPPUFetchLayerLines, 0, sizeof(g_DbgPPUFetchLayerLines));
	g_DbgPPUForcedBlankLines = 0;
	g_DbgPPUMosaicLines = 0;
	g_DbgPPUOffsetLines = 0;
	g_DbgPPUWindowLines = 0;
	g_DbgPPUColorMathLines = 0;
	g_DbgWindowMaskCacheHits = 0;
	g_DbgWindowMaskCacheMisses = 0;
	g_DbgWindowMaskCacheBypasses = 0;
	g_DbgColorAttrCacheHits = 0;
	g_DbgColorAttrCacheMisses = 0;
	g_DbgColorAttrCacheBypasses = 0;
	g_DbgPPUDirectColorLines = 0;
	g_DbgPPUInterlaceLines = 0;
	g_DbgPPUObjInterlaceLines = 0;
	g_DbgPPUOverscanLines = 0;
	g_DbgPPUHiresLines = 0;
	g_DbgPPUExtBGLines = 0;
	memset(g_DbgChipReads, 0, sizeof(g_DbgChipReads));
	memset(g_DbgChipWrites, 0, sizeof(g_DbgChipWrites));
	g_DbgSDD1DmaTransfers = 0;
	g_DbgSDD1DecompressedBytes = 0;
	g_DbgSDD1Remaps = 0;
	g_DbgSDD1SourceFailures = 0;
#if SNDBG_DEEP
	memset(g_DbgPPURegWrites, 0, sizeof(g_DbgPPURegWrites));
#endif
}

static void SnesDbgResetSession(void)
{
    memset(&g_SnesDbgHUD, 0, sizeof(g_SnesDbgHUD));
	g_DbgSessionId++;
	if (!g_DbgSessionId)
		g_DbgSessionId = 1;
	SnesDbgResetWindow();
	g_TmgFrameStart = 0;
	g_DbgHostRefreshHz = 60;
	g_DbgObjOBSEL = 0;
	g_DbgObjTM = 0;
	g_DbgObjTS = 0;
	g_DbgObjPriority = 0;
	g_DbgPPULastMode = 0xFF;
	g_DbgCaptureActive = FALSE;
	g_DbgCaptureFrameNo = 0;
	g_DbgCaptureReasons = 0;
#if SNDBG_DEEP
	g_DbgCapturePendingReasons = 0;
	g_DbgCaptureCooldown = 0;
	g_DbgCaptureSessionFrame = 0;
	g_DbgFrameBaseOAM = 0;
	g_DbgFrameBaseVRAM = 0;
	g_DbgFrameBaseCGRAM = 0;
	g_DbgFrameBaseEnabled = 0;
	g_DbgFrameBaseRefs = 0;
	g_DbgFrameBaseTiles = 0;
	g_DbgFrameBaseOpaque = 0;
	g_DbgFrameBaseCandidate = 0;
	g_DbgFrameBaseDrawn = 0;
	g_DbgPrevObjDrawn = 0;
	g_DbgPrevObjCandidate = 0;
	g_DbgObjEventCooldown = 0;
#endif
}

#endif

#define SNES_SYNCPPUEVERYLINE (CODE_DEBUG && 0)

void SnesSystem::SyncSPC(Int32 uExtra)
{
	Int32 nCycles;

    Uint32 CpuTime = (Uint32)SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_TOTAL);
    Uint32 SpcTime = (Uint32)SNSPCGetCounter(&m_Spc, SNSPC_COUNTER_TOTAL);

    // Per-frame counter resets drop the outstanding sub-instruction phase.
    // The monotonic master clocks preserve that phase across frame boundaries.
    nCycles = (Int32)(CpuTime - SpcTime) - m_Spc.Cycles;
    nCycles += uExtra;
    if (nCycles > (SNSPC_CYCLE * SNES_SPCMINCYCLES))
    {
        PROF_ENTER("SNSpcExecute");
#if SNDBG_LOG
        Uint32 _tAPU = ProfCtrGetCycle();
#endif
        SNTARGET_BEGIN(_targetSPC);
        SNSPCExecute(&m_Spc, nCycles);
        SNTARGET_END(SPC, _targetSPC);
#if SNDBG_LOG
        g_TmgCycAPU += ProfCtrGetCycle() - _tAPU;
#endif
        PROF_LEAVE("SNSpcExecute");

		/* Commit CPU input latches whose master timestamp has been reached. */
        m_SpcIO.SyncCpuPorts((Uint32)SNSPCGetCounter(
            &m_Spc, SNSPC_COUNTER_TOTAL));
    }
    else
    {
        m_SpcIO.SyncCpuPorts((Uint32)SNSPCGetCounter(
            &m_Spc, SNSPC_COUNTER_TOTAL));
    }

}

#if SNDBG_LOG
#define SN_PROFILE_SA1_SYNC(source, address, pc, call) do { \
    g_SA1SyncSource = source; \
    g_SA1SyncAddress = address; \
    g_SA1SyncPC = pc; \
    call; \
    g_SA1SyncSource = SA1SyncScanline; \
} while (0)
#else
#define SN_PROFILE_SA1_SYNC(source, address, pc, call) call
#endif

void SnesSystem::SyncSA1To(Int32 nClock)
{
	if (!m_bSA1)
		return;

	if (nClock < 0)
		nClock = 0;
	if (nClock > SNES_CYCLESPERLINE)
		nClock = SNES_CYCLESPERLINE;
	if (nClock <= m_nSA1LineClock)
	{
#if SNDBG_LOG
		g_SA1SyncNoAdvance++;
#endif
		return;
	}

#if SNDBG_LOG
	const Bool bSample = ((g_SA1SyncCalls++ & 63u) == 0);
	Uint32 uSA1Start = ProfCtrGetCycle();
#endif
#if SNDBG_LOG
	Uint32 uBusCycles = 0;
	m_SA1.StepMasterCycles(nClock - m_nSA1LineClock, nClock,
	                      bSample ? &uBusCycles : NULL);
#else
	m_SA1.StepMasterCycles(nClock - m_nSA1LineClock, nClock);
#endif
#if SNDBG_LOG
	Uint32 uStepEnd = ProfCtrGetCycle();
	g_TmgCycSA1 += uStepEnd - uSA1Start;
#endif
	m_nSA1LineClock = nClock;
	RefreshSCPUIRQ();
#if SNDBG_LOG
	if (bSample)
	{
		Uint32 uIRQEnd = ProfCtrGetCycle();
		g_SA1SyncSamples++;
		g_SA1SampleBus += uBusCycles;
		g_SA1SampleStep += (uStepEnd - uSA1Start) - uBusCycles;
		g_SA1SampleIRQ += uIRQEnd - uStepEnd;
        if (g_SA1SyncSource == SA1SyncScanline) {
            g_SA1SyncPC = m_Cpu.Regs.rPC;
            g_SA1SyncAddress = 0;
        }
        SnesDbgSampleSA1Sync(uIRQEnd - uSA1Start);
	}
#endif
}

inline void SnesSystem::SyncSA1()
{
	const Int32 nClock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
	if (nClock <= m_nSA1LineClock)
	{
#if SNDBG_LOG
		g_SA1SyncNoAdvance++;
#endif
		return;
	}
	SyncSA1To(nClock);
}

void SnesSystem::SyncGSUTo(Int32 nClock)
{
    if (!m_bSuperFX)
        return;
    if (nClock > m_nGSULineLimit) nClock = m_nGSULineLimit;
    // The line cursor starts at zero and only advances. Negative CPU
    // timestamps cannot pass this gate.
    if (nClock <= m_nGSULineClock)
        return;
    const Int32 elapsed = nClock - m_nGSULineClock;
    m_nGSULineClock = nClock;
#if SNDBG_LOG
    Uint32 uStart = ProfCtrGetCycle();
#endif
#if SNDBG_LOG
    Bool wasRunning = m_GSU.IsRunning();
    const Int32 sampleGroup = wasRunning ? SampleGSUSlice(m_GSU) : -1;
    const Uint32 sampleBefore = sampleGroup >= 0 ? m_GSU.WindowInstructions() : 0;
#endif
    m_GSU.RunMasterCycles(elapsed);
#if SNDBG_LOG
    const Uint32 ticks = ProfCtrGetCycle() - uStart;
    g_TmgCycGSU += ticks;
    const Uint32 active = wasRunning ? 1u : 0u;
    ++g_DbgGSUSyncCalls[active];
    g_DbgGSUSyncTicks[active] += ticks;
    if (sampleGroup >= 0) {
        g_GSUSliceSampleTicks[sampleGroup] += ticks;
        g_GSUSliceSampleInstructions[sampleGroup] += (Uint32)(m_GSU.WindowInstructions() - sampleBefore);
    }
    if (wasRunning && !m_GSU.IsRunning()) TraceGSUJob("stop");
#endif
    if (m_GSU.IrqPending()) RefreshSCPUIRQ();
}

void SnesSystem::SyncGSU()
{
    SyncGSUTo(SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE));
}

void SnesSystem::RefreshSCPUIRQ()
{
	Bool bPending = (m_IO.m_Regs.timeup & 0x80) ? TRUE : FALSE;
	if (m_bSuperFX && m_GSU.IrqPending())
		bPending = TRUE;
	if (m_bSA1 && m_SA1.SCPUIRQPending())
		bPending = TRUE;
	/* The deasserted path of SNCPUSignalIRQ only clears these two fields.
	   Preserve both operations if needed, and never skip an asserted IRQ:
	   it can abort a running S-CPU interpreter to service the interrupt. */
	if (!bPending && !(m_Cpu.uSignal & SNCPU_SIGNAL_IRQ) && !m_Cpu.uIrqPending)
		return;
	SNCPUSignalIRQ(&m_Cpu, bPending ? 1 : 0);
}

Uint32 SnesSystem::GetSCPUMasterClock() const
{
	return (Uint32)SNCPUGetCounter((SNCpuT *)&m_Cpu, SNCPU_COUNTER_TOTAL);
}

Uint32 SnesSystem::GetSCPULineClock() const
{
	Int32 nClock = SNCPUGetCounter((SNCpuT *)&m_Cpu, SNCPU_COUNTER_LINE);
	if (nClock < 0)
		return 0;
	if (nClock >= SNES_CYCLESPERLINE)
		return SNES_CYCLESPERLINE - 1;
	return (Uint32)nClock;
}

void SnesSystem::AssertTimerIRQ()
{
	if (!(m_IO.m_Regs.timeup & 0x80))
		m_uIrqFlagSetClock = GetSCPUMasterClock();
	m_IO.m_Regs.timeup |= 0x80;
	SNCPUSetIRQDelay(&m_Cpu, 0);
	RefreshSCPUIRQ();
}

inline void SnesSystem::SyncPPU()
{
	if (!m_PPU.NeedsSync(m_uLine)) return;
#if SNDBG_LOG
    const Bool queueOnly = !m_PPU.HasPendingLines(m_uLine);
	Uint32 _tSync = ProfCtrGetCycle();
	g_DbgPPUSyncCalls++;
#endif
	// sync ppu to current line
	m_PPU.Sync(m_uLine);
#if SNDBG_LOG
    const Uint32 elapsed = ProfCtrGetCycle() - _tSync;
	g_TmgCycPPUSync += elapsed;
    if (queueOnly) {
        ++g_DbgPPUQueueOnlySyncs;
        g_DbgPPUQueueOnlyTicks += elapsed;
    }
#endif
}

#if SNES_DEBUG
Uint8 SNCPU_TRAPFUNC SnesSystem::Read2000Debug(SNCpuT *pCpu, Uint32 uAddr)
{
    Uint8 uData = Read2000(pCpu, uAddr);
    if (Snes_bDebugIO)
        SnesDebugReadData(uAddr, uData);
    return uData;
}
#endif

Uint8 SNCPU_TRAPFUNC SnesSystem::Read2000(SNCpuT *pCpu, Uint32 uAddr)
{
    SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;

    uAddr &= 0xFFFF;


	/* The APU/PPU ranges are disjoint from cartridge devices. Decode
	   these frequent 5A22 I/O reads first (including SPC polling), with
	   unchanged synchronization, open-bus and beam latch semantics. */
	// APUIO0-3 mirror every four bytes through $217F; polling needs both bytes.
	if (uAddr >= 0x2140 && uAddr <= 0x217F)
	{
		pSnes->SyncSPC();
		return pSnes->m_SpcIO.m_Regs.apu_r[uAddr & 3];
	}

	/* Every address in $2100-$213F is decoded by the PPU. Most are
	   write-only, but their reads still have defined PPU1/CPU open-bus
	   behavior and must not be reported as missing MMIO. */
	if (uAddr >= 0x2100 && uAddr <= 0x213F)
	{
		Bool bCounterLatchEnabled =
			(pSnes->m_IO.m_Regs.wrio & 0x80) ? TRUE : FALSE;

		/* Data ports and the Mode-7 product observe all writes queued before
		   the current scanline. Counter/status ports use the live beam state. */
		if ((uAddr >= 0x2134 && uAddr <= 0x2136) ||
		    (uAddr >= 0x2138 && uAddr <= 0x213B))
		{
#if SNPPU_WRITEQUEUE
			pSnes->SyncPPU();
#endif
		}

		if (uAddr == 0x2137 && bCounterLatchEnabled)
		{
			pSnes->m_PPU.LatchCounters(
				(Uint16)((SNCPUGetCounter(&pSnes->m_Cpu,
				 SNCPU_COUNTER_LINE) + 14) >> 2),
				(Uint16)pSnes->m_uLine);
		}

		/* Write-only PPU ports expose the byte currently retained by the 5A22
		   CPU data bus. PPU1/PPU2 keep their own independent retained buses. */
		Uint8 uData = pSnes->m_PPU.ReadTimed(
			uAddr, pCpu->uOpenBus, bCounterLatchEnabled,
			pSnes->m_uLine, pSnes->GetSCPULineClock());
#if SNESTICLE_ROMLAB && ROMLAB_TRACE_HANDLED_IO
		static Uint32 s_uTracePPUReads = 0;
		if (s_uTracePPUReads++ < 512)
			fprintf(stderr, "ppu-read pc=%06X addr=%04X data=%02X\n",
				(unsigned)pCpu->Regs.rPC, (unsigned)uAddr,
				(unsigned)uData);
#endif
		return uData;
	}

	if(uAddr>=0x2000&&uAddr<=0x2007&&pSnes->m_MSU1.Enabled())
        return pSnes->m_MSU1.Read(uAddr);

    // SA-1 registers and 2 KiB I-RAM share the existing PPU0 trap page.
	if (pSnes->m_bSA1)
	{
		if (uAddr >= 0x2200 && uAddr <= 0x23FF)
		{
			SN_PROFILE_SA1_SYNC(SA1SyncRegisters, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
			g_DbgChipReads[SNDBG_CHIP_SA1]++;
#endif
			return pSnes->m_SA1.ReadSCPURegister((Uint16)uAddr, pCpu->uOpenBus);
		}
		if (uAddr >= 0x3000 && uAddr <= 0x3FFF)
		{
			SN_PROFILE_SA1_SYNC(SA1SyncIRAMRead, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
			g_DbgChipReads[SNDBG_CHIP_SA1]++;
#endif
			// S-CPU sees the same 4 KiB decode window: $3000-$37FF is
			// physical I-RAM, while $3800-$3FFF reads as zero.
			return (uAddr < 0x3800) ?
			       pSnes->m_SA1.ReadIRAM((Uint16)(uAddr - 0x3000)) : 0;
		}
	}

	// S-RTC: relogio em $2800 (leitura)
	if (pSnes->m_bSRTC && uAddr == 0x2800)
	{
		#if SNDBG_LOG
		g_DbgChipReads[SNDBG_CHIP_SRTC]++;
		#endif
		return pSnes->m_SRTC.ReadReg();
	}

	// SuperFX/GSU: registradores em $3000-34FF.  Roteados aqui (dentro do
	// handler do PPU0) porque a granularidade de trap e' 8KB e a pagina
	// $2000-3FFF e' compartilhada com o PPU -- um trap proprio em $3000
	// atropelaria o PPU. Sincroniza o GSU antes de observar seus registradores.
	if (pSnes->m_bSuperFX && uAddr >= 0x3000 && uAddr <= 0x34FF)
	{
		#if SNDBG_LOG
		g_DbgChipReads[SNDBG_CHIP_GSU]++;
		#endif
		pSnes->SyncGSU();
		#if SNDBG_LOG
        Bool irqBefore = pSnes->m_GSU.IrqPending();
#endif
        Uint8 v = pSnes->m_GSU.ReadReg((Uint16)uAddr);
#if SNDBG_LOG
        if (irqBefore && !pSnes->m_GSU.IrqPending() && pSnes->m_uGSUIRQTrace++ < 24)
            pSnes->TraceGSUJob("irq-ack");
#endif
		// Recompute the shared S-CPU IRQ line instead of clearing another
		// coprocessor's pending source by accident.
		pSnes->RefreshSCPUIRQ();
		return v;
	}


	if(uAddr>=0x3800 && uAddr<=0x3804 && pSnes->m_ST018.Ready()) {
		return pSnes->m_ST018.ReadPort(uAddr);
	}

	switch (uAddr)
	{
	case 0x2180:	// WMDATA
		{
			Uint8 uData;
			// read from ram
			uData = pSnes->m_Ram[pSnes->m_IO.m_Regs.wmadd];
			// increment memory address
			pSnes->m_IO.m_Regs.wmadd++;
			pSnes->m_IO.m_Regs.wmadd &= 0x1FFFF;
			return uData;
		}

	default:
		/* $2181-$21FF has no readable B-bus register.  The WRAM address
		   ports and the undecoded tail both expose the retained CPU bus. */
		if (uAddr >= 0x2181 && uAddr <= 0x21FF)
			return pCpu->uOpenBus;

		/* The remaining $2000-$3FFF area is genuinely open bus on a base
		   console.  Cartridge devices which own part of it (SA-1, S-RTC and
		   SuperFX above, or their dedicated map handlers) must be dispatched
		   before this fallback. */
		return pCpu->uOpenBus;
	}
}

#define SNES_SPCWRITE_LATENCY (0)

#if SNES_DEBUG
void SNCPU_TRAPFUNC SnesSystem::Write2000Debug(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
    if (Snes_bDebugIO)
        SnesDebugWrite(uAddr, uData);
    Write2000(pCpu, uAddr, uData);
}
#endif

void SNCPU_TRAPFUNC SnesSystem::Write2000(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
    SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;

    uAddr &= 0xFFFF;


    /* CGDATA is a particularly frequent HDMA target. Keep the exact same
       queue barrier and H/V clock calculation, without the generic port switch. */
    if (uAddr == 0x2122)
    {
#if SNPPU_WRITEQUEUE
        pSnes->SyncPPU();
#endif
        pSnes->m_PPU.WriteCGRAMTimed(uData, pSnes->m_uLine,
                                    pSnes->GetSCPULineClock());
        return;
    }

	/* PPU ports are the frequent CPU/HDMA writes and are disjoint from
	   every cartridge device window below. Preserve their original queue,
	   bus timing and side effects before testing unrelated chip state. */
	if (uAddr >= 0x2100 && uAddr < 0x2140)
	{
		/* Memory data ports need the live H/V position. Flush older queued
		   control/address writes, then perform this bus transaction now so
		   active-display restrictions are decided at the original access. */
		if (uAddr == 0x2104 || uAddr == 0x2116 || uAddr == 0x2117 ||
		    uAddr == 0x2118 || uAddr == 0x2119)
		{
#if SNPPU_WRITEQUEUE
			pSnes->SyncPPU();
#endif
			pSnes->m_PPU.WriteTimed(
				uAddr, uData, pSnes->m_uLine, pSnes->GetSCPULineClock());
		}
		else
		{
			/* Other decoded PPU writes keep the low-cost scanline queue. */
#if SNPPU_WRITEQUEUE
			while (!pSnes->m_PPU.EnqueueWrite(pSnes->m_uLine, uAddr, uData))
				pSnes->SyncPPU();
#else
			pSnes->SyncPPU();
			pSnes->m_PPU.Write8(uAddr, uData);
#endif
		}
		return;
	}

	if(uAddr>=0x2000&&uAddr<=0x2007&&pSnes->m_MSU1.Enabled()){
        pSnes->m_MSU1.Write(uAddr,uData);return;
    }

    if (pSnes->m_bSA1)
	{
		if (uAddr >= 0x2200 && uAddr <= 0x23FF)
		{
			SN_PROFILE_SA1_SYNC(SA1SyncRegisters, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
			g_DbgChipWrites[SNDBG_CHIP_SA1]++;
#endif
			pSnes->m_SA1.WriteSCPURegister((Uint16)uAddr, uData);
			if (uAddr >= 0x2220 && uAddr <= 0x2223)
				pSnes->RemapSA1ROM((Uint32)(uAddr - 0x2220), uData);
			pSnes->RefreshSCPUIRQ();
			return;
		}
		if (uAddr >= 0x3000 && uAddr <= 0x3FFF)
		{
			SN_PROFILE_SA1_SYNC(SA1SyncIRAMWrite, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
			g_DbgChipWrites[SNDBG_CHIP_SA1]++;
#endif
			// $3800-$3FFF is decoded but has no backing I-RAM.
			if (uAddr < 0x3800)
				pSnes->m_SA1.WriteIRAM((Uint16)(uAddr - 0x3000), uData);
			return;
		}
	}

	// S-RTC: relogio em $2801 (escrita)
	if (pSnes->m_bSRTC && uAddr == 0x2801)
	{
		#if SNDBG_LOG
		g_DbgChipWrites[SNDBG_CHIP_SRTC]++;
		#endif
		if (pSnes->m_SRTC.WriteReg(uData))
			pSnes->m_SRTC.SaveBattery(pSnes->m_SRam + pSnes->m_uSramSize);
		return;
	}

	// SuperFX/GSU: registradores em $3000-34FF (ver Read2000). Escrever
	// R15.MSB ($301F) liga GO; sincroniza antes de mudar o estado.
	if (pSnes->m_bSuperFX && uAddr >= 0x3000 && uAddr <= 0x34FF)
	{
		#if SNDBG_LOG
		g_DbgChipWrites[SNDBG_CHIP_GSU]++;
		#endif
		pSnes->SyncGSU();
		Bool wasRunning = pSnes->m_GSU.IsRunning();
        const Bool wasMasked = (pSnes->m_GSU.GetConfig() & 0x80) != 0;
		pSnes->m_GSU.WriteReg((Uint16)uAddr, uData);
        // A masked-IRQ quantum or an unmasked STOP-free quantum may
        // be active. Register writes can invalidate the live proof;
        // CFGR unmask always restores per-opcode synchronization.
        if (wasRunning &&
            ((wasMasked && pSnes->m_GSU.IsRunning() &&
              !(pSnes->m_GSU.GetConfig() & 0x80))
#if SNGSU_STOP_FREE_QUANTUM
             || !wasMasked
#endif
            )) {
            SNCPUAbort(pCpu);
        }
		if (!wasRunning && pSnes->m_GSU.IsRunning()) {
            pSnes->RevokeGSUIdleRomPages();
            pSnes->RevokeGSUIdleRamPages();
#if SNDBG_LOG
            pSnes->TraceGSUJob("start");
#endif
            SNCPUAbort(pCpu);
        } else if (pSnes->m_GSU.IrqPending() && pSnes->m_nGSUIdleRamPages) {
            pSnes->RevokeGSUIdleRamPages();
        }
		pSnes->RefreshSCPUIRQ();
		return;
	}

	// APUIO0-3 are mirrored every four bytes through $217F.
	if (uAddr >= 0x2140 && uAddr <= 0x217F)
	{
		/* Catch up before queuing the bus-time input event. The SPC may still
           be inside an instruction, so publication must follow its own clock. */
		pSnes->SyncSPC();
		pSnes->m_SpcIO.WriteCpuPort(
			(Uint32)SNCPUGetCounter(&pSnes->m_Cpu, SNCPU_COUNTER_TOTAL),
			(Uint32)SNSPCGetCounter(&pSnes->m_Spc, SNSPC_COUNTER_TOTAL),
			uAddr & 3u, uData);
		return;
	}

    if(uAddr>=0x3800 && uAddr<=0x3804 && pSnes->m_ST018.Ready()) {
        pSnes->m_ST018.WritePort(uAddr,uData); return;
    }

	switch(uAddr)
	{
		case 0x2180:	// WMDATA
			// write directly to ram
			pSnes->m_Ram[pSnes->m_IO.m_Regs.wmadd] = uData;
			// increment memory address
			pSnes->m_IO.m_Regs.wmadd++;
			pSnes->m_IO.m_Regs.wmadd &= 0x1FFFF;
			break;
		case 0x2181:	// WMADDL
			pSnes->m_IO.m_Regs.wmadd &= ~0x0000FF;
			pSnes->m_IO.m_Regs.wmadd |= (uData & 0xFF) << 0;
			break;

		case 0x2182:	// WMADDM
			pSnes->m_IO.m_Regs.wmadd &= ~0x00FF00;
			pSnes->m_IO.m_Regs.wmadd |= (uData & 0xFF) << 8;
			break;

		case 0x2183:	// WMADDH
			pSnes->m_IO.m_Regs.wmadd &= ~0xFF0000;
			pSnes->m_IO.m_Regs.wmadd |= (uData & 0x01) << 16;
			break;

		default:
			/* $2184-$21FF is unmapped; ignore writes. */
			if (uAddr >= 0x2184 && uAddr <= 0x21FF)
				break;
			/* All other locations in this trap page are base-console open
			   bus/expansion space. Device-owned windows were handled above. */
			break;
	}
}

#if CODE_DEBUG
Uint8 _CPUHackMem[0x10000];
#endif

#if SNES_DEBUG
Uint8 SNCPU_TRAPFUNC SnesSystem::Read4000Debug(SNCpuT *pCpu, Uint32 uAddr)
{
    Uint8 uData = Read4000(pCpu, uAddr);
    if (Snes_bDebugIO)
        SnesDebugReadData(uAddr, uData);
    return uData;
}
#endif

Uint8 SNCPU_TRAPFUNC SnesSystem::Read4000(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	SnesIO *pIO = &pSnes->m_IO;

	uAddr &= 0xFFFF;

	if (uAddr >= 0x4300 && uAddr < 0x4380)
	{
		// read from DMA controller
		return pSnes->m_DMAC.Read8((uAddr>>4) & 7, uAddr & 0xF,
		                              pCpu->uOpenBus);
	} else
	if (pSnes->m_bSPC7110 && uAddr >= 0x4800 && uAddr <= 0x4842)
    {
        if(uAddr>=0x4840)
            return (pSnes->m_pRom->m_Flags&SNROM_FLAG_SPC7110_RTC)?
                pSnes->m_RTC4513.Read(uAddr,pSnes->m_SRam+0x2000,0):pCpu->uOpenBus;
        return pSnes->m_SPC7110.Read(uAddr,pSnes->m_pRom->GetData()+0x100000,
                                    pSnes->m_pRom->GetBytes()-0x100000);
    } else
    if (pSnes->m_bSDD1 && uAddr >= 0x4800 && uAddr <= 0x4807)
	{
		// S-DD1 registradores
		#if SNDBG_LOG
		g_DbgChipReads[SNDBG_CHIP_SDD1]++;
		#endif
		return pSnes->m_SDD1.ReadReg(uAddr);
	} else
	switch (uAddr)
	{
    // 40XX
    case 0x4016:	// serial joystick port
        SNCPUConsumeCycles(&pSnes->m_Cpu, 2);       //access from 4000>41FF is 1.78mhz
        return pIO->ReadSerial0(pIO->IsMiracleMode() ? pSnes->GetSCPUMasterClock() : 0);
    case 0x4017:
        SNCPUConsumeCycles(&pSnes->m_Cpu, 2);       //access from 4000>41FF is 1.78mhz
        return pIO->ReadSerial1();

    // 42XX
    case 0x4210:	// RDNMI
        {
			Uint32 uHClock = pSnes->GetSCPULineClock();
			Uint32 uNmiLine = pSnes->m_PPU.GetFrameVisibleLines() + 1u;
            Uint8 uData = (Uint8)((pIO->m_Regs.rdnmi & 0x82) |
			                      (pCpu->uOpenBus & 0x70));

			/* The 5A22 forces RDNMI high from H=2 through H=5 on the NMI
			   scanline. A read in that four-clock window observes bit 7 but
			   cannot clear it; clearing becomes possible at H=6. */
			if ((pIO->m_Regs.rdnmi & 0x80) &&
			    (pSnes->m_uLine != uNmiLine || uHClock >= 6u))
			{
				pIO->m_Regs.rdnmi &= (Uint8)~0x80;
				SNCPUSignalNMI(pCpu,
					pIO->m_Regs.rdnmi & pIO->m_Regs.nmitimen & 0x80);
			}
            return uData;
        }

    case 0x4211:	// TIMEUP
        {
			Uint32 uNow = pSnes->GetSCPUMasterClock();
            Uint8 uData = (Uint8)((pIO->m_Regs.timeup & 0x80) |
			                      (pCpu->uOpenBus & 0x7F));
			/* TIMEUP is likewise forced high for four master clocks after
			   assertion. Reads during that window do not clear it. */
			if ((pIO->m_Regs.timeup & 0x80) &&
			    (Uint32)(uNow - pSnes->m_uIrqFlagSetClock) >= 4u)
			{
				pIO->m_Regs.timeup &= (Uint8)~0x80;
				pSnes->RefreshSCPUIRQ();
			}
            return uData;
        }
    case 0x4212:	// HVBJOY
        {
			Uint32 uMaster = pSnes->GetSCPUMasterClock();
			Uint32 uHClock = pSnes->GetSCPULineClock();
			Uint32 uNmiLine = pSnes->m_PPU.GetFrameVisibleLines() + 1u;
			Uint8 uData = (Uint8)(pCpu->uOpenBus & 0x3E);
			pIO->ProcessAutoJoypad(uMaster);
			if (pSnes->m_uLine >= uNmiLine)
				uData |= 0x80;
			/* CPU HBLANK status is low from H=4 through H=1096 inclusive. */
			if (uHClock < 4u || uHClock > 1096u)
				uData |= 0x40;
			if (pIO->IsAutoJoypadActive())
				uData |= 0x01;
			return uData;
        }

    case 0x4213:	// RDIO
        return pIO->m_Regs.wrio;

	case 0x4214:	// RDDIVL
	case 0x4215:	// RDDIVH
	case 0x4216:	// RDMPYL
	case 0x4217:	// RDMPYH
		return pIO->ReadALU(pCpu, uAddr);

	case 0x4218:	// JOY1L
	case 0x4219:	// JOY1H
	case 0x421A:	// JOY2L
	case 0x421B:	// JOY2H
	case 0x421C:	// JOY3L
	case 0x421D:	// JOY3H
	case 0x421E:	// JOY4L
	case 0x421F:	// JOY4H
		pIO->ProcessAutoJoypad(pSnes->GetSCPUMasterClock());
		switch (uAddr)
		{
		case 0x4218: return pIO->m_Regs.joy1.b.l;
		case 0x4219: return pIO->m_Regs.joy1.b.h;
		case 0x421A: return pIO->m_Regs.joy2.b.l;
		case 0x421B: return pIO->m_Regs.joy2.b.h;
		case 0x421C: return pIO->m_Regs.joy3.b.l;
		case 0x421D: return pIO->m_Regs.joy3.b.h;
		case 0x421E: return pIO->m_Regs.joy4.b.l;
		default:     return pIO->m_Regs.joy4.b.h;
		}

	default:
		break;
	}
	/* $4200-$420F are decoded write-only CPU registers. Reads expose the
	   byte retained on the CPU data bus. */
	if (uAddr >= 0x4200 && uAddr <= 0x420F)
		return pCpu->uOpenBus;
	/* Undecoded CPU-I/O and expansion locations in this trap page expose
	   the same retained bus. Cartridge devices (such as S-DD1) are above. */
	return pCpu->uOpenBus;
}

#if SNES_DEBUG
void SNCPU_TRAPFUNC SnesSystem::Write4000Debug(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
    if (Snes_bDebugIO)
        SnesDebugWrite(uAddr, uData);

    _CPUHackMem[uAddr & 0xFFFF]= uData;

    Write4000(pCpu, uAddr, uData);
}
#endif

void SNCPU_TRAPFUNC SnesSystem::Write4000(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;

	uAddr &= 0xFFFF;

	if (uAddr >= 0x4300 && uAddr < 0x4380)
	{
		// write to DMA controller
		pSnes->m_DMAC.Write8((uAddr>>4) & 7, uAddr & 0xF, uData);
	} else
	if (pSnes->m_bSPC7110 && uAddr >= 0x4800 && uAddr <= 0x4842)
    {
        if(uAddr>=0x4840) {
            if(pSnes->m_pRom->m_Flags&SNROM_FLAG_SPC7110_RTC)
                pSnes->m_RTC4513.Write(uAddr,uData,pSnes->m_SRam+0x2000,uint32_t(time(0)));
            return;
        }
        unsigned group=uAddr-0x4831;
        unsigned old=pSnes->m_SPC7110.Bank(group);
        pSnes->m_SPC7110.Write(uAddr,uData,pSnes->m_pRom->GetData()+0x100000,
                                  pSnes->m_pRom->GetBytes()-0x100000);
        if(group<3 && old!=pSnes->m_SPC7110.Bank(group))
            pSnes->RemapSPC7110(1u<<group);
    } else
    if (pSnes->m_bSDD1 && uAddr >= 0x4800 && uAddr <= 0x4807)
	{
		// S-DD1 registradores; $4804-$4807 mudam o mapa de bancos $C0-$FF
		#if SNDBG_LOG
		g_DbgChipWrites[SNDBG_CHIP_SDD1]++;
		#endif
		pSnes->m_SDD1.WriteReg(uAddr, uData);
		if (pSnes->m_SDD1.MapDirty())
		{
			/* Each MMC register owns one independent 1 MiB ROM window. */
			pSnes->RemapSDD1(1u << (uAddr & 3u));
			pSnes->m_SDD1.ClearMapDirty();
		}
	} else
	{
		SnesIO *pIO = &pSnes->m_IO;

		switch (uAddr)
		{
        case 0x4016:	// reset serial joystick port?
            SNCPUConsumeCycles(&pSnes->m_Cpu, 2);       //access from 4000>41FF is 1.78mhz
            pIO->WriteSerial(uData, pIO->IsMiracleMode() ? pSnes->GetSCPUMasterClock() : 0);
            break;

        case 0x4200:	// nmitimen
        {
			Uint8 uOldNmitimen = pIO->m_Regs.nmitimen;
			pIO->PrepareAutoJoypadEnableChange(
				pSnes->GetSCPUMasterClock(), (uData & 0x01) ? TRUE : FALSE);
            pIO->m_Regs.nmitimen = uData;

            // Preserve latched RDNMI when NMI enable is cleared.
            if ( !( uData & 0x80 ))
            {
                if ( pIO->m_Regs.rdnmi & 0x80 )
                {
                }
            }

            // have v-en and h-en been set to zero?
            if ( !(uData & (0x20|0x10)) )
            {
                if ( pIO->m_Regs.timeup & 0x80 )
                {
                    // remove timeup bit
                    pIO->m_Regs.timeup &= ~0x80;
                }
                // Clear the timer source, but preserve SA-1/GSU IRQ sources.
                pSnes->RefreshSCPUIRQ();
            }

            // set new nmi signal
            SNCPUSignalNMI(pCpu, pIO->m_Regs.rdnmi & pIO->m_Regs.nmitimen & 0x80);
			if ((uOldNmitimen ^ uData) & 0x30)
				pSnes->RescheduleLineIRQ(TRUE);
            break;
		}

        case 0x4201:	// wrio (programmable i/o port)
			pIO->ProcessAutoJoypad(pSnes->GetSCPUMasterClock());
			/* A high-to-low transition on OUT1 drives the external PPU counter
			   latch, the same latch exposed by a $2137 read while OUT1 is high. */
			if ((pIO->m_Regs.wrio & 0x80) && !(uData & 0x80))
			{
				pSnes->m_PPU.LatchCounters(
					(Uint16)((SNCPUGetCounter(&pSnes->m_Cpu,
					 SNCPU_COUNTER_LINE) + 14) >> 2),
					(Uint16)pSnes->m_uLine);
			}
            pIO->m_Regs.wrio = uData;
            break;

		case 0x4202:	// WRMPYA
		case 0x4203:	// WRMPYB / start multiply
		case 0x4204:	// WRDIVL
		case 0x4205:	// WRDIVH
		case 0x4206:	// WRDIVB / start divide
			pIO->WriteALU(pCpu, uAddr, uData);
			break;

        case 0x4207:	// htmel (video horizontal IRQ beam position)
            pIO->m_Regs.htime.b.l = uData;
			pSnes->RescheduleLineIRQ(FALSE);
            break;
        case 0x4208:	// htmeh (video horizontal IRQ beam position)
            pIO->m_Regs.htime.b.h = uData & 1;
			pSnes->RescheduleLineIRQ(FALSE);
            break;
        case 0x4209:	// vtmel (video vertical IRQ beam position)
            pIO->m_Regs.vtime.b.l = uData;
			pSnes->RescheduleLineIRQ(FALSE);
            break;
        case 0x420A:	// vtmeh (video vertical IRQ beam position)
            pIO->m_Regs.vtime.b.h = uData & 1;
			pSnes->RescheduleLineIRQ(FALSE);
            break;

		case 0x420B:	// mdmaen (DMA enable register)
			pSnes->m_DMAC.SetMDMAEnable(uData);
			if (uData != 0)
			{
                // we've got DMA, so abort execution
                SNCPUSignalDMA(pCpu, 1);
			}
			break;

		case 0x420C:	// hdmaen (HDMA enable register)
			pSnes->m_DMAC.SetHDMAEnable(uData);
			break;

        case 0x420D:	// memsel (cycle speed register)
            if ((pIO->m_Regs.memsel ^ uData) & 1)
            {
                if (uData & 1)
                {
                    pSnes->SetFastRom();
                } else
                {
                    pSnes->SetSlowRom();
                }
                pIO->m_Regs.memsel = uData;
            }
            break;

		case 0x420E: // unused, decoded write-only CPU I/O
		case 0x420F:
			break;

		case 0x4210: // $4210-$421F are read-only
		case 0x4211:
		case 0x4212:
		case 0x4213:
		case 0x4214:
		case 0x4215:
		case 0x4216:
		case 0x4217:
		case 0x4218:
		case 0x4219:
		case 0x421A:
		case 0x421B:
		case 0x421C:
		case 0x421D:
		case 0x421E:
		case 0x421F:
			break;

		default:
			/* Base-console open-bus/expansion space ignores writes.  Any
			   cartridge-owned register range is dispatched before this switch. */
			break;
		}
	}

}


Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSufamiRAM(SNCpuT *cpu,Uint32 addr)
{
    auto *s=(SnesSystem*)cpu->pUserData;
    const unsigned slot=(addr&0x100000)?1:0;
    const unsigned size=s->m_pRom->GetSufamiRAM(slot);
    const unsigned base=slot?s->m_pRom->GetSufamiRAM(0):0;
    const unsigned off=((addr>>16)&3)*0x8000+(addr&0x7fff);
    return size?s->m_SRam[base+off%size]:cpu->uOpenBus;
}
void SNCPU_TRAPFUNC SnesSystem::WriteSufamiRAM(SNCpuT *cpu,Uint32 addr,Uint8 data)
{
    auto *s=(SnesSystem*)cpu->pUserData;
    const unsigned slot=(addr&0x100000)?1:0;
    const unsigned size=s->m_pRom->GetSufamiRAM(slot);
    const unsigned base=slot?s->m_pRom->GetSufamiRAM(0):0;
    const unsigned off=((addr>>16)&3)*0x8000+(addr&0x7fff);
    if(size)s->m_SRam[base+off%size]=data;
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSPC7110Stream(SNCpuT *cpu, Uint32)
{
    auto *s=(SnesSystem *)cpu->pUserData;
    return s->m_SPC7110.Read(0x4800,s->m_pRom->GetData()+0x100000,
                            s->m_pRom->GetBytes()-0x100000);
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSPC7110SRAM(SNCpuT *cpu, Uint32 addr)
{
    auto *s=(SnesSystem *)cpu->pUserData;
    return s->m_SPC7110.SramEnabled()?s->m_SRam[addr&0x1fff]:cpu->uOpenBus;
}
void SNCPU_TRAPFUNC SnesSystem::WriteSPC7110SRAM(SNCpuT *cpu, Uint32 addr, Uint8 data)
{
    auto *s=(SnesSystem *)cpu->pUserData;
    if(s->m_SPC7110.SramEnabled()) s->m_SRam[addr&0x1fff]=data;
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadMem(SNCpuT *pCpu, Uint32 uAddr)
{
	Uint32 uBank = (uAddr >> 16) & 0xFF;
	Uint32 uLow = uAddr & 0xFFFF;

	/* $00-$3F/$80-$BF:6000-$7FFF is the cartridge expansion window.
	   Plain carts leave it open; SA-1/GSU/DSP/CX4/OBC1/SRAM mappings replace
	   this trap when their boards decode it.  Reads by ordinary software are
	   therefore valid open-bus probes, not a missing mapper. */
	if ((uBank <= 0x3F || (uBank >= 0x80 && uBank <= 0xBF)) &&
	    uLow >= 0x6000 && uLow <= 0x7FFF)
		return pCpu->uOpenBus;

	ROMLAB_UNHANDLED(pCpu, uAddr & 0xFFFFFF, 0, 0);
	#if SNES_DEBUG
    if (Snes_bDebugUnhandledIO)
	SnesDebugRead(uAddr);
	#endif
	return pCpu->uOpenBus;
}

void SNCPU_TRAPFUNC SnesSystem::WriteMem(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	Uint32 uBank = (uAddr >> 16) & 0xFF;
	Uint32 uLow = uAddr & 0xFFFF;

	/* Device-less cartridge expansion space ignores writes. Device-backed
	   boards replace this handler during MapMem(). */
	if ((uBank <= 0x3F || (uBank >= 0x80 && uBank <= 0xBF)) &&
	    uLow >= 0x6000 && uLow <= 0x7FFF)
		return;

	ROMLAB_UNHANDLED(pCpu, uAddr & 0xFFFFFF, uData, 1);
	#if SNES_DEBUG
    if (Snes_bDebugUnhandledIO)
        SnesDebugWrite(uAddr, uData);
	#endif
}

// SNCPUReadMem reads every trapped byte of a buffered MDMA burst at
// the same guest clock. For canonical Super FX SRAM, resolve the mapping
// and drain the shared bus once, then borrow only the contiguous span.
const Uint8 *SnesSystem::BorrowCartVRAMSource(SNCpuT *cpu, Uint32 addr, Uint32 bytes)
{
    SnesSystem *snes = (SnesSystem *)cpu->pUserData;
    if (!snes || !snes->m_bSuperFX || !bytes ||
        cpu->Bank[addr >> SNCPU_BANK_SHIFT].pReadTrapFunc != ReadSRAM)
        return NULL;
    const Uint32 size = snes->m_uSramSize;
    if (!size || (size & (size - 1u))) return NULL;
    const Uint32 bank = (addr >> 16) & 0x7f;
    const Uint32 low = addr & 0xffff;
    const Uint32 off = ((bank <= 0x3f && low >= 0x6000 && low <= 0x7fff)
                        ? low & 0x1fff : addr) & (size - 1u);
    // Caller guarantees the CPU page and 16-bit bank boundaries.
    if (bytes > size - off) return NULL;
    snes->SyncGSU();
    if (snes->m_GSU.IsRunning() && !snes->m_GSU.SnesCanAccessRam())
        return NULL;
    snes->m_GSU.SyncSharedRam();
    // A DMA-only page can also be admitted after its first safe borrow.
    snes->AdmitGSUIdleRamPage(addr, off);
    return snes->GetSRAM() + off;
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSRAM(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	if (!pSnes->m_bSuperFX)
        return pSnes->GetSRAM()[uAddr & (pSnes->m_uSramSize-1)];
    {
        pSnes->SyncGSU();
        if (pSnes->m_GSU.IsRunning() && !pSnes->m_GSU.SnesCanAccessRam())
        {
#if SNDBG_LOG
            pSnes->TraceGSUBus("ram-read-denied", uAddr);
#endif
            return pCpu->uOpenBus;
        }
        // Drain the GSU's timed write buffer before exposing shared RAM.
        pSnes->m_GSU.SyncSharedRam();
    }
	Uint8 *pSRAM = pSnes->GetSRAM();
	if (!pSRAM || !pSnes->m_uSramSize) return pCpu->uOpenBus;
	Uint32 uBank = (uAddr >> 16) & 0xFF;
	Uint32 uLow = uAddr & 0xFFFF;
	Uint32 uOffset;
	if ((uBank <= 0x3F || (uBank >= 0x80 && uBank <= 0xBF)) &&
	    uLow >= 0x6000 && uLow <= 0x7FFF)
		uOffset = uLow & 0x1FFF; // 8 KiB low-window mirror of Game Pak RAM
	else
		uOffset = uAddr & (pSnes->m_uSramSize - 1);
	uOffset &= pSnes->m_uSramSize - 1;
    pSnes->AdmitGSUIdleRamPage(uAddr, uOffset);
    return pSRAM[uOffset];
}

/*
 * CPU-side SuperFX ROM bus access. While SCMR.RON is set, the GSU owns the
 * Game Pak ROM bus and the 65816 observes the address-dependent snooze byte
 * rather than the underlying ROM. Keep this callback limited to the ROM
 * windows installed by _MapSuperFXRom; WRAM, vectors and other system space
 * remain on their normal maps.
 */
static Uint8 SuperFXReadPhysicalROM(SnesRom *rom, Uint32 uAddr, Uint8 fallback)
{
    if (!rom) return fallback;
    Uint32 uBank = (uAddr >> 16) & 0xff;
    Uint32 uLow = uAddr & 0xffff;
    Uint32 uOffset, uBytes;
    Uint8 *pData;
	pData = rom->GetData();
	uBytes = rom->GetBytes();
	if (!pData || !uBytes)
		return fallback;

	if (uBank <= 0x3F || (uBank >= 0x80 && uBank <= 0xBF))
	{
		/* LoROM upper half: 32 KiB from each logical bank. */
		uOffset = ((uBank & 0x3F) << 15) | (uLow & 0x7FFF);
	}
	else if ((uBank >= 0x40 && uBank <= 0x5F) ||
	         (uBank >= 0xC0 && uBank <= 0xDF))
	{
		/* SuperFX linear 64 KiB windows and their high-bank mirrors. */
		uOffset = ((uBank & 0x1F) << 16) | uLow;
	}
	else
	{
		return fallback;
	}

	uOffset = SnesSuperFXMirrorRomOffset(uBytes, uOffset);
	if (uOffset >= uBytes)
		return fallback;
	return pData[uOffset];
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSuperFXROM(SNCpuT *pCpu, Uint32 uAddr)
{
    SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
    if (!pSnes) return pCpu->uOpenBus;
    if (pSnes->m_GSU.IsRunning()) pSnes->SyncGSU();
    if (pSnes->m_GSU.IsRunning() && !pSnes->m_GSU.SnesCanAccessRom())
    {
#if SNDBG_LOG
        pSnes->TraceGSUBus("rom-denied", uAddr);
#endif
        return SnesSuperFXSnoozeVector(uAddr);
    }
#if !SNES_DEBUG
    // Power-of-two ROM mirrors have contiguous aligned 8 KiB pages.
    // For irregular images or a full admission list, keep the exact trap.
    // The list is revoked on every GO start (including mirrored registers).
    if (!pSnes->m_GSU.IsRunning() && pSnes->m_pRom &&
        pSnes->m_nGSUIdleRomPages < sizeof(pSnes->m_GSUIdleRomPages) / sizeof(Uint16))
    {
        const Uint32 size = pSnes->m_pRom->GetBytes();
        Uint8 *data = pSnes->m_pRom->GetData();
        const Uint32 bank = (uAddr >> 16) & 0x7f;
        const Uint32 low = uAddr & 0xffff;
        if (data && size >= SNCPU_BANK_SIZE && !(size & (size - 1u)) &&
            ((bank < 0x40 && low >= 0x8000) || (bank >= 0x40 && bank < 0x60)))
        {
            const Uint32 page = (uAddr & 0xffffffu) >> SNCPU_BANK_SHIFT;
            SNCpuBankT &entry = pCpu->Bank[page];
            if (!entry.pMem && entry.pReadTrapFunc == ReadSuperFXROM && !entry.bRAM)
            {
                const Uint32 offset = bank < 0x40 ?
                    (bank << 15) | (low & 0x7fffu) :
                    ((bank & 0x1fu) << 16) | low;
                const Uint32 base = (offset & (size - 1u)) & ~SNCPU_BANK_MASK;
                entry.pMem = data + base - (page << SNCPU_BANK_SHIFT);
                pSnes->m_GSUIdleRomPages[pSnes->m_nGSUIdleRomPages++] = (Uint16)page;
#if SNDBG_LOG
                ++g_DbgGSURomMapped;
#endif
                return data[offset & (size - 1u)];
            }
        }
    }
#endif
    return SuperFXReadPhysicalROM(pSnes->m_pRom, uAddr, pCpu->uOpenBus);
}

void SnesSystem::RevokeGSUIdleRomPages()
{
#if SNDBG_LOG
    g_DbgGSURomRevoked += m_nGSUIdleRomPages;
#endif
    for (Uint32 i = 0; i < m_nGSUIdleRomPages; ++i)
    {
        SNCpuBankT &entry = m_Cpu.Bank[m_GSUIdleRomPages[i]];
        if (entry.pReadTrapFunc == ReadSuperFXROM) entry.pMem = NULL;
    }
    m_nGSUIdleRomPages = 0;
}

void SnesSystem::AdmitGSUIdleRamPage(Uint32 addr, Uint32 offset)
{
#if !SNES_DEBUG
    // Caller already synchronized GSU and drained its shared write buffer.
    // IRQ-pending accesses retain the original sync/IRQ path.
    if (m_GSU.IsRunning() || m_GSU.IrqPending() ||
        m_nGSUIdleRamPages >= sizeof(m_GSUIdleRamPages) / sizeof(Uint16))
        return;
    const Uint32 size = m_uSramSize;
    if (size < SNCPU_BANK_SIZE || (size & (size - 1u)) ||
        size > sizeof(m_SRam))
        return;
    const Uint32 page = (addr & 0xffffffu) >> SNCPU_BANK_SHIFT;
    SNCpuBankT &entry = m_Cpu.Bank[page];
    if (entry.pMem || entry.bRAM || entry.pReadTrapFunc != ReadSRAM ||
        entry.pWriteTrapFunc != WriteSRAM)
        return;
    // Both full-bank and low-window aliases preserve the page offset.
    if ((offset & SNCPU_BANK_MASK) != (addr & SNCPU_BANK_MASK)) return;
    entry.pMem = m_SRam + (offset & ~SNCPU_BANK_MASK) - (page << SNCPU_BANK_SHIFT);
    entry.bRAM = TRUE;
    m_GSUIdleRamPages[m_nGSUIdleRamPages++] = (Uint16)page;
#if SNDBG_LOG
    ++g_DbgGSURamMapped;
#endif
#else
    (void)addr; (void)offset;
#endif
}

void SnesSystem::RevokeGSUIdleRamPages()
{
#if SNDBG_LOG
    g_DbgGSURamRevoked += m_nGSUIdleRamPages;
#endif
    for (Uint32 i = 0; i < m_nGSUIdleRamPages; ++i)
    {
        SNCpuBankT &entry = m_Cpu.Bank[m_GSUIdleRamPages[i]];
        if (entry.pReadTrapFunc == ReadSRAM && entry.pWriteTrapFunc == WriteSRAM)
        {
            entry.bRAM = FALSE;
            entry.pMem = NULL;
        }
    }
    m_nGSUIdleRamPages = 0;
}

#if SNDBG_LOG
Uint8 SnesSystem::PeekGSUCode(Uint32 addr)
{
    addr &= 0xffffff;
    const SNCpuBankT &bank = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    // The generic debugger deliberately returns FF for traps. Resolve only
    // known cartridge callbacks without advancing time or changing bus state.
    if (bank.pReadTrapFunc == ReadSuperFXROM && !bank.pMem)
        return SuperFXReadPhysicalROM(m_pRom, addr, 0xff);
    if (bank.pReadTrapFunc == ReadSRAM && !bank.pMem && m_uSramSize)
    {
        Uint32 uBank = (addr >> 16) & 0x7f;
        Uint32 uLow = addr & 0xffff;
        Uint32 off = (uBank <= 0x3f && uLow >= 0x6000 && uLow <= 0x7fff)
            ? (uLow & 0x1fff) : addr;
        return GetSRAM()[off & (m_uSramSize - 1)];
    }
    return SNCPUPeek8(&m_Cpu, addr);
}

// A state load can occur at a different host-time pad boundary in each
// PCSX2 run. Start a fresh source-frame window after the exact restored
// machine state, rather than mixing pre-load and post-load measurements.
void SnesSystem::RestartGSUDiagnosticWindow()
{
    SnesDbgResetSession();
    m_GSU.ClearDiagWindow();
    m_uGSUJobTrace=m_uGSUBusTrace=m_uGSUIRQTrace=0;
    DLog("[snes-gsu-checkpoint] loaded-frame=%u", (unsigned)m_uFrame);
}

void SnesSystem::TraceGSUJob(const char *event)
{
    if (m_uGSUJobTrace >= 48) return;
    ++m_uGSUJobTrace;
    DLog("[gsu-job] %s line=%u h=%d cpu=%06X p/e=%02X/%u sig=%02X gsu=%02X:%04X sfr=%04X scmr=%02X cfgr=%02X clsr=%u cbr=%04X pipe=%02X rom/ram=%02X/%02X r0/1/2/12/13/14=%04X/%04X/%04X/%04X/%04X/%04X",
         event, (unsigned)m_uLine, (int)SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE),
         (unsigned)m_Cpu.Regs.rPC, (unsigned)m_Cpu.Regs.rP,(unsigned)m_Cpu.Regs.rE,
         (unsigned)m_Cpu.uSignal, (unsigned)m_GSU.GetProgramBank(),
         (unsigned)m_GSU.GetReg(15), (unsigned)m_GSU.GetStatus(),
         (unsigned)m_GSU.GetScreenMode(), (unsigned)m_GSU.GetConfig(),
         (unsigned)m_GSU.GetClockSelect(),(unsigned)m_GSU.GetCacheBase(),
         (unsigned)m_GSU.GetPipeline(),(unsigned)m_GSU.GetRomBank(),(unsigned)m_GSU.GetRamBank(),
         (unsigned)m_GSU.GetReg(0),(unsigned)m_GSU.GetReg(1),(unsigned)m_GSU.GetReg(2),
         (unsigned)m_GSU.GetReg(12),(unsigned)m_GSU.GetReg(13),(unsigned)m_GSU.GetReg(14));
}

void SnesSystem::TraceGSUBus(const char *event, Uint32 addr)
{
    if (m_uGSUBusTrace >= 32) return;
    ++m_uGSUBusTrace;
    DLog("[gsu-bus] %s addr=%06X cpu=%06X gsu=%02X:%04X sfr=%04X scmr=%02X line=%u h=%d",
        event,(unsigned)addr,(unsigned)m_Cpu.Regs.rPC,(unsigned)m_GSU.GetProgramBank(),
        (unsigned)m_GSU.GetReg(15),(unsigned)m_GSU.GetStatus(),
        (unsigned)m_GSU.GetScreenMode(),(unsigned)m_uLine,
        (int)SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE));
}
#endif

void SNCPU_TRAPFUNC SnesSystem::WriteSuperFXROM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	(void)pCpu;
	(void)uAddr;
	(void)uData;
}

void SNCPU_TRAPFUNC SnesSystem::WriteSRAM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	if (!pSnes->m_bSuperFX)
    {
        pSnes->GetSRAM()[uAddr & (pSnes->m_uSramSize-1)] = uData;
        return;
    }
    {
        pSnes->SyncGSU();
        if (pSnes->m_GSU.IsRunning() && !pSnes->m_GSU.SnesCanAccessRam())
        {
#if SNDBG_LOG
            pSnes->TraceGSUBus("ram-write-denied", uAddr);
#endif
            return;
        }
        // Preserve ordering against a GSU write still in its latency buffer.
        pSnes->m_GSU.SyncSharedRam();
    }
	Uint8 *pSRAM = pSnes->GetSRAM();
	if (!pSRAM || !pSnes->m_uSramSize) return;
	Uint32 uBank = (uAddr >> 16) & 0xFF;
	Uint32 uLow = uAddr & 0xFFFF;
	Uint32 uOffset;
	if ((uBank <= 0x3F || (uBank >= 0x80 && uBank <= 0xBF)) &&
	    uLow >= 0x6000 && uLow <= 0x7FFF)
		uOffset = uLow & 0x1FFF; // 8 KiB low-window mirror of Game Pak RAM
	else
		uOffset = uAddr & (pSnes->m_uSramSize - 1);
	uOffset &= pSnes->m_uSramSize - 1;
    pSRAM[uOffset] = uData;
    pSnes->AdmitGSUIdleRamPage(uAddr, uOffset);
}

#ifdef SNES_DSP1

// Decodifica se o endereco do DSP-1 e' o Status Register (SR) ou o Data
// Register (DR).  O bit de selecao DR/SR DEPENDE do mapeamento:
//   - HiROM/$6000:  DR=$6000-$6FFF, SR=$7000-$7FFF  (bit 0x1000)
//   - LoROM/$8000:  DR=$8000-$BFFF, SR=$C000-$FFFF  (bit 0x4000)
// O decode antigo usava (uAddr & 0xE000), que mascara o bit 0x1000 e
// portanto fazia $7000 (SR) cair no caso do DR -> as leituras de status
// do jogo eram servidas como DADOS e AVANCAVAM a FSM do DSP, perdendo
// sincronia (matriz Mode-7 lixo / pista achatada).
static inline Bool _SnesDsp1IsStatus(Uint32 uAddr)
{
	Uint16 a = (Uint16)(uAddr & 0xFFFF);
	if (a < 0x8000)
		return (a & 0x1000) ? TRUE : FALSE;   // $6000=DR  $7000=SR
	else
		return (a & 0x4000) ? TRUE : FALSE;   // $8000=DR  $C000=SR
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadDSP1(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;

	// Guarda anti-crash: se o chip nao esta ligado (ex.: jogo de
	// DSP-3/DSP-4 sem o firmware correspondente), nao ha objeto DSP.
	// Devolve um status "ocupado/sem RQM" e dados 0 em vez de
	// dereferenciar um ponteiro nulo.  (O mapa de memoria normalmente
	// nem mapeia a regiao quando nao ha chip, mas isto e' a rede de
	// seguranca para qualquer caminho residual.)
	if (!pSnes->m_pDsp)
		return _SnesDsp1IsStatus(uAddr) ? 0x80 : 0x00;

	if (_SnesDsp1IsStatus(uAddr))
	{
		Uint8 s = pSnes->m_pDsp->ReadStatus(uAddr);
#if SNDBG_LOG
		g_TmgDspRd++;
		g_DbgChipReads[SNDBG_CHIP_DSP]++;
#endif
		return s;
	}
	else
	{
#if SNDBG_LOG
        const bool sample = pSnes->m_pDsp == &pSnes->m_DSP4 &&
            ((++g_TmgDSP4Data & 63u) == 0);
        const Uint32 start = sample ? ProfCtrGetCycle() : 0;
#endif
		Uint8 d = pSnes->m_pDsp->ReadData(uAddr);
#if SNDBG_LOG
        if (sample) {
            g_TmgDSP4Ticks += Uint32(ProfCtrGetCycle() - start);
            ++g_TmgDSP4Samples;
        }
#endif
#if SNDBG_LOG
		g_TmgDspRd++;
		g_DbgChipReads[SNDBG_CHIP_DSP]++;
#endif
		return d;
	}
}

void SNCPU_TRAPFUNC SnesSystem::WriteDSP1(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;

	// Guarda anti-crash: sem chip DSP ligado, ignora a escrita.
	if (!pSnes->m_pDsp)
		return;

	// Escritas vao para o DR; o SR e' somente leitura.
	if (!_SnesDsp1IsStatus(uAddr))
	{
#if SNDBG_LOG
		g_TmgDspWr++;
		g_DbgChipWrites[SNDBG_CHIP_DSP]++;
#endif
#if SNDBG_LOG
        const bool sample = pSnes->m_pDsp == &pSnes->m_DSP4 &&
            ((++g_TmgDSP4Data & 63u) == 0);
        const Uint32 start = sample ? ProfCtrGetCycle() : 0;
#endif
		pSnes->m_pDsp->WriteData(uAddr, uData);
#if SNDBG_LOG
        if(pSnes->m_pDsp==&pSnes->m_DSP3) {
            Uint8 op;
            if(pSnes->m_DSP3.ConsumeUnsupported(op)) DLog("[dsp3] unsupported or invalid command %02X",(unsigned)op);
        }

        if (sample) {
            g_TmgDSP4Ticks += Uint32(ProfCtrGetCycle() - start);
            ++g_TmgDSP4Samples;
        }
#endif
	}
}

#endif

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadGSU(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipReads[SNDBG_CHIP_GSU]++;
	#endif
	pSnes->SyncGSU();
#if SNDBG_LOG
	Bool irqBefore = pSnes->m_GSU.IrqPending();
#endif
	Uint8 value = pSnes->m_GSU.ReadReg((Uint16)(uAddr & 0xFFFF));
#if SNDBG_LOG
	if (irqBefore && !pSnes->m_GSU.IrqPending() && pSnes->m_uGSUIRQTrace++ < 24)
		pSnes->TraceGSUJob("irq-ack");
#endif
	pSnes->RefreshSCPUIRQ();
	return value;
}

void SNCPU_TRAPFUNC SnesSystem::WriteGSU(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipWrites[SNDBG_CHIP_GSU]++;
	#endif
	pSnes->SyncGSU();
	Bool wasRunning = pSnes->m_GSU.IsRunning();
    const Bool wasMasked = (pSnes->m_GSU.GetConfig() & 0x80) != 0;
	pSnes->m_GSU.WriteReg((Uint16)(uAddr & 0xFFFF), uData);
    if (wasRunning &&
        ((wasMasked && pSnes->m_GSU.IsRunning() &&
          !(pSnes->m_GSU.GetConfig() & 0x80))
#if SNGSU_STOP_FREE_QUANTUM
         || !wasMasked
#endif
        )) {
        SNCPUAbort(pCpu);
    }
	if (!wasRunning && pSnes->m_GSU.IsRunning()) {
        pSnes->RevokeGSUIdleRomPages();
        pSnes->RevokeGSUIdleRamPages();
#if SNDBG_LOG
		pSnes->TraceGSUJob("start");
#endif
		SNCPUAbort(pCpu);
    } else if (pSnes->m_GSU.IrqPending() && pSnes->m_nGSUIdleRamPages) {
        pSnes->RevokeGSUIdleRamPages();
    }
	pSnes->RefreshSCPUIRQ();
}

// The ST010 shares battery-backed RAM with the SNES. Only this cart
// installs these callbacks; no guest cycles or traps change for other carts.
Uint8 SNCPU_TRAPFUNC SnesSystem::ReadST010(SNCpuT *pCpu, Uint32 uAddr)
{
    SnesSystem *s = (SnesSystem *)pCpu->pUserData;
    return s->m_SRam[uAddr & (SNST010::RamBytes-1)];
}
void SNCPU_TRAPFUNC SnesSystem::WriteST010(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
    SnesSystem *s = (SnesSystem *)pCpu->pUserData;
    if(s->m_pRom && (s->m_pRom->m_Flags&SNROM_FLAG_ST011)) {
        s->m_SRam[uAddr & (SNST011::RamBytes-1)]=uData;
        return;
    }
#if SNDBG_LOG
    const bool trigger=(uAddr&(SNST010::RamBytes-1))==SNST010::Status && (uData&0x80);
    const unsigned op=trigger?s->m_SRam[SNST010::Command]:0;
    const Uint32 start=trigger?ProfCtrGetCycle():0;
    if(trigger && op==7 && s->m_ST010Raster.angle==(SNST010::Read16(s->m_SRam,0)>>8))
        ++g_ST010RasterHits;
#endif
    const bool handled = SNST010::Write(s->m_SRam,uAddr,uData,&s->m_ST010Raster);
#if SNDBG_LOG
    if(trigger && op<9) {
        ++g_ST010Ops[op];
        g_ST010Cycles[op]+=Uint32(ProfCtrGetCycle()-start);
    }
#endif
#if SNDBG_LOG
    if (!handled) {
        const Uint8 op=s->m_SRam[SNST010::Command];
        const Uint32 bit=1u << (op < 31 ? op : 31);
        if (!(s->m_ST010Unimplemented & bit)) {
            s->m_ST010Unimplemented |= bit;
            DLog("[st010] unimplemented op=%02X", (unsigned)op);
        }
    }
#else
    (void)handled;
#endif
}
Uint8 SNCPU_TRAPFUNC SnesSystem::ReadST010Port(SNCpuT *pCpu, Uint32 address)
{
    SnesSystem *s = (SnesSystem *)pCpu->pUserData;
    if(s->m_pRom && (s->m_pRom->m_Flags&SNROM_FLAG_ST011))
        return s->m_ST011.Ready() ? s->m_ST011.ReadPort(s->m_SRam,address) : 0;
    // HLE idle/ready response; raw uPD96050 firmware ports not implemented.
    (void)pCpu;
    return 0x80;
}
void SNCPU_TRAPFUNC SnesSystem::WriteST010Port(SNCpuT *pCpu, Uint32 address, Uint8 data)
{
    SnesSystem *s = (SnesSystem *)pCpu->pUserData;
    if(s->m_ST011.Ready()) s->m_ST011.WritePort(s->m_SRam,address,data);
    // HLE has no firmware data-register transfer.
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadOBC1(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipReads[SNDBG_CHIP_OBC1]++;
	#endif
	return pSnes->m_OBC1.Read(uAddr & 0xFFFF);
}

void SNCPU_TRAPFUNC SnesSystem::WriteOBC1(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipWrites[SNDBG_CHIP_OBC1]++;
	#endif
	pSnes->m_OBC1.Write(uAddr & 0xFFFF, uData);
}

// CX4 (Mega Man X2/X3). O chip le dados direto da ROM (vertices, sprites,
// blocos de DMA); o callback resolve um endereco SNES de 24 bits via a CPU.
Uint8 SnesSystem::CX4ReadMem(void *pCtx, Uint32 uAddr)
{
	return SNCPUPeek8((SNCpuT *)pCtx, uAddr);
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadCX4(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipReads[SNDBG_CHIP_CX4]++;
	#endif
	return pSnes->m_CX4.Read(uAddr & 0xFFFF);
}

void SNCPU_TRAPFUNC SnesSystem::WriteCX4(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	#if SNDBG_LOG
	g_DbgChipWrites[SNDBG_CHIP_CX4]++;
	#endif
	pSnes->m_CX4.Write(uAddr & 0xFFFF, uData);
}

Uint8 SNCPU_TRAPFUNC SnesSystem::ReadSA1BWRAM(SNCpuT *pCpu, Uint32 uAddr)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	Uint8 uBank = (Uint8)(uAddr >> 16);
	SN_PROFILE_SA1_SYNC(SA1SyncBWRAMRead, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
	g_DbgChipReads[SNDBG_CHIP_SA1]++;
#endif
	if (uBank >= 0x40 && uBank <= 0x4F)
		return pSnes->m_SA1.ReadSCPUBWRAMDirect(uAddr);
	return pSnes->m_SA1.ReadSCPUBWRAMWindow((Uint16)uAddr);
}

void SNCPU_TRAPFUNC SnesSystem::WriteSA1BWRAM(SNCpuT *pCpu, Uint32 uAddr, Uint8 uData)
{
	SnesSystem *pSnes = (SnesSystem *)pCpu->pUserData;
	Uint8 uBank = (Uint8)(uAddr >> 16);
	SN_PROFILE_SA1_SYNC(SA1SyncBWRAMWrite, uAddr, pCpu->Regs.rPC, pSnes->SyncSA1());
#if SNDBG_LOG
	g_DbgChipWrites[SNDBG_CHIP_SA1]++;
#endif
	if (uBank >= 0x40 && uBank <= 0x4F)
		pSnes->m_SA1.WriteBWRAMDirect(uAddr, uData);
	else
		pSnes->m_SA1.WriteBWRAMWindow((Uint16)uAddr, uData);
}

SnesSystem::SnesSystem()
{
	m_pRom			= NULL;

	// setup cpu
	SNCPUNew(&m_Cpu);
	m_Cpu.pUserData = (void *)this;

	m_uSramSize = 0;
	m_bDynamicHVIRQ = FALSE;
	m_bLineIRQActive = FALSE;
	m_bLineIRQReschedule = FALSE;
	m_bLineIRQFired = FALSE;
	m_bLineIRQInstant = FALSE;
	m_nLineIRQCycle = -1;
	m_nLineIRQClock = 0;
	m_nGSULineClock = 0;
	m_nGSULineLimit = SNES_CYCLESPERLINE;
    m_nGSUIdleRomPages = m_nGSUIdleRamPages = 0;
#if SNDBG_LOG
	m_uGSUJobTrace = m_uGSUBusTrace = m_uGSUIRQTrace = 0;
#endif
	m_uNmiFlagSetClock = 0;
	m_uIrqFlagSetClock = 0;
	m_nSA1LineClock = 0;
	m_bLightGunLatchPending = FALSE;
	m_uLightGunLatchLine = 0;
	m_uLightGunLatchX = 0;
	m_uLightGunLatchY = 0;
	m_nLightGunLatchCycle = -1;

	// setup spc
	SNSPCNew(&m_Spc);
	SNSPCSetTrapFunc(&m_Spc, SNSpcIO::Read8Trap, SNSpcIO::Write8Trap);
	m_Spc.pUserData  = (void *)&m_SpcIO;
	m_SpcIO.SetSpc(&m_Spc);
	m_SpcIO.SetSpcDsp(&m_SpcDsp);

	// link dsp with mixer(s)
	m_SpcDsp.SetMixer(0,&m_SpcDspMixer);
	m_SpcDsp.SetMixer(1,&m_SpcDspSilentMixer);
	m_SpcDspMixer.SetDsp(&m_SpcDsp);
	m_SpcDspSilentMixer.SetDsp(&m_SpcDsp);
	m_SpcDsp.SetMem(m_Spc.Mem);
	m_SpcDsp.SetIPLOverlay(m_Spc.ShadowMem, &m_Spc.bRomEnable);

	// setup dma controller
	m_DMAC.SetCPU(&m_Cpu);
	m_DMAC.SetPPU(&m_PPU);
    m_DMAC.SetCanonicalPPUWrite(Write2000);
    m_DMAC.SetWorkRAMPort(m_Ram, &m_IO.m_Regs.wmadd);
    m_DMAC.SetCartVRAMSource(BorrowCartVRAMSource);
	m_DMAC.SetSDD1(&m_SDD1);
	m_DMAC.SetSA1(&m_SA1);

	m_bSDD1 = FALSE;
    m_bSPC7110 = FALSE;
	m_bSA1 = FALSE;

	// setup ppu
	m_PPURender.SetPPU(&m_PPU);
	m_PPU.SetPPURender(&m_PPURender);

#if SNES_DSP1
	m_pDsp = NULL;
#endif
}

SnesSystem::~SnesSystem()
{
	SetRom(NULL);
	SNCPUDelete(&m_Cpu);
	SNSPCDelete(&m_Spc);
#if SNES_DSP1
	m_pDsp = NULL;
#endif
}

void SnesSystem::Reset()
{
    if(m_MSU1.Enabled())m_MSU1.Reset();
    if(m_ST011.Ready()) m_ST011.Reset();
    if(m_ST018.Ready()) m_ST018.Reset();
	SetSlowRom();

	m_PPU.Reset();
	m_PPU.SetVideoRegion(
		m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL ? TRUE : FALSE);
	m_DMAC.Reset();
	m_IO.Reset();
	m_SpcIO.Reset();
	m_SpcDsp.Reset();
	m_SpcDspMixer.Reset();
	m_SpcDspSilentMixer.Reset();

#ifdef SNES_DSP1
	if (m_pDsp)
	{
		m_pDsp->Reset();
	}
#endif

	m_OBC1.Reset();

	m_CX4.Reset();

	m_GSU.Reset();
	m_SA1.Reset(TRUE);
	m_SA1.SetVideoRegion(
		m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL ? TRUE : FALSE);

	m_SDD1.Reset();
    if(m_bSPC7110) {m_SPC7110.Reset(); m_RTC4513.Reset(); RemapSPC7110();}
	/* Resetting MMC registers must reset the actual bank bindings too.
	   Repeated writes of the default segments no longer rebuild that map. */
	if (m_bSDD1)
		RemapSDD1();

	// Only S-RTC cartridges need the host clock; avoid RTC calls on other boots.
	if (m_bSRTC)
		m_SRTC.Reset();

#if CODE_DEBUG
	memset(_CPUHackMem, 0, sizeof(_CPUHackMem));
#endif

	memset(m_Ram, 0, sizeof(m_Ram));
	memset(m_SRam, 0, sizeof(m_SRam));
	if (m_bSRTC)
		m_SRTC.SaveBattery(m_SRam + m_uSramSize);

	// reset cpu
	SNCPUReset(&m_Cpu, true);
	SNSPCReset(&m_Spc, true);

	m_uFrame=0;
	m_uLine =0;
	m_bLineIRQActive = FALSE;
	m_bLineIRQReschedule = FALSE;
	m_bLineIRQFired = FALSE;
	m_bLineIRQInstant = FALSE;
	m_nLineIRQCycle = -1;
	m_nLineIRQClock = 0;
	m_nGSULineClock = 0;
	m_nGSULineLimit = SNES_CYCLESPERLINE;
#if SNDBG_LOG
	m_uGSUJobTrace = m_uGSUBusTrace = m_uGSUIRQTrace = 0;
#endif
	m_uNmiFlagSetClock = 0;
	m_uIrqFlagSetClock = 0;
	m_nSA1LineClock = 0;
	m_bLightGunLatchPending = FALSE;
	m_uLightGunLatchLine = 0;
	m_uLightGunLatchX = 0;
	m_uLightGunLatchY = 0;
	m_nLightGunLatchCycle = -1;
#if SNDBG_LOG
	SnesDbgResetSession();
	m_GSU.ClearDiagWindow();
#endif
}

void SnesSystem::SoftReset()
{
    if(m_MSU1.Enabled())m_MSU1.Reset();
    if(m_bSPC7110) {m_SPC7110.Reset(); m_RTC4513.Reset(); RemapSPC7110();}
    if(m_ST011.Ready()) m_ST011.Reset();
    if(m_ST018.Ready()) m_ST018.Reset();
	if (m_pDsp == &m_DSP4) m_DSP4.Reset();
    if (m_pDsp == &m_DSP3) m_DSP3.Reset();
	// reset cpu
	SNCPUReset(&m_Cpu, false);
	SNSPCReset(&m_Spc, false);
	if (m_bSA1)
	{
		m_SA1.Reset(FALSE);
		m_SA1.SetVideoRegion(
			m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL ? TRUE : FALSE);
	}
#if SNDBG_LOG
	SnesDbgResetSession();
	m_GSU.ClearDiagWindow();
#endif
}

void SnesSystem::SetRom(class Emu::Rom *pRom)
{
	SetSnesRom((SnesRom *)pRom);
}

void SnesSystem::SetSnesRom(SnesRom *pRom)
{
    m_MSU1.Detach();
    m_ST011.Unload();
    m_ST018.Unload();
    m_bSPC7110=FALSE;
    m_SPC7110.Reset();
    m_RTC4513.Reset();
#if SNDBG_LOG
    m_ST010Unimplemented = 0;
    m_SETALoggedFault = false;
#endif
#if SNDBG_LOG
	SnesDbgResetSession();
	m_GSU.ClearDiagWindow();
#endif
	if (m_pRom)
	{
		// disconnect from current rom
		m_pRom = NULL;
	}
#ifdef SNES_DSP1
	m_pDsp = NULL;
	m_DSP4.Reset();
    m_DSP3.Reset();
	m_DSP1.SetTargetYSubtract(FALSE);
	m_DSP1.SetOriginalDistanceBug(FALSE);
#endif
	m_bDynamicHVIRQ = FALSE;
	// set rom
	m_pRom = pRom;
	m_bSA1 = FALSE;
	SNCPUSA1BusSetHost(NULL);
	if (!m_pRom)
		m_SA1.SetMemory(NULL, 0, NULL, 0);

	if (m_pRom)
	{
		/* DSP-4 racing software also rewrites HTIME inside an IRQ and
		   waits for a second match on the same line before palette DMA.
		   Retain their established CPU slice boundaries; all carts now use
		   the same reschedulable timer. */
		m_bDynamicHVIRQ =
			(m_pRom->m_Flags & (SNROM_FLAG_PILOTWINGS_DYNAMIC_HVIRQ | SNROM_FLAG_DSP4))
				? TRUE : FALSE;
		#ifdef SNES_DSP1
		m_DSP1.SetTargetYSubtract(
			(m_pRom->m_Flags & SNROM_FLAG_DSP1_TARGET_Y_SUBTRACT)
				? TRUE : FALSE);
		m_DSP1.SetOriginalDistanceBug(
			(m_pRom->m_Flags & SNROM_FLAG_DSP1_ORIGINAL_OP28)
				? TRUE : FALSE);
		#endif
		// setup memory mapping for this rom
		MapMem(m_pRom->m_eMapping, m_pRom->m_Flags);
	}
	else
	{
        m_nGSUIdleRomPages = m_nGSUIdleRamPages = 0;
		// reset mapping
		SNCPUSetBank(&m_Cpu, 0, SNCPU_MEM_SIZE, NULL, TRUE);
		SNCPUSetTrap(&m_Cpu, 0, SNCPU_MEM_SIZE, NULL, NULL);
		m_uSramSize = 0;
	}
}

Int32 SnesSystem::CalculateLineIRQCycle()
{
	const Bool bH = (m_IO.m_Regs.nmitimen & 0x10) ? TRUE : FALSE;
	const Bool bV = (m_IO.m_Regs.nmitimen & 0x20) ? TRUE : FALSE;

	if (bV)
	{
		if (m_uLine != m_IO.m_Regs.vtime.w)
			return -1;
		return bH ? SNES_HIRQ_CYCLES(m_IO.m_Regs.htime.w)
		          : SNES_VIRQ_CYCLES;
	}

	return bH ? SNES_HIRQ_CYCLES(m_IO.m_Regs.htime.w) : -1;
}

void SnesSystem::RescheduleLineIRQ(Bool bAllowImmediate)
{
	/* All cartridges can reprogram the H/V compare while a scanline is
	   running. Stop the CPU batch and give its unused clocks back so the
	   new compare can take effect on this scanline. */
	if (!m_bLineIRQActive)
		return;

	m_nLineIRQCycle = CalculateLineIRQCycle();
	m_bLineIRQFired = FALSE;
	m_bLineIRQInstant = bAllowImmediate;
	m_bLineIRQReschedule = TRUE;
#if SNDBG_LOG
	g_TmgIrqRearms++;
#endif
	SNCPUAbort(&m_Cpu);
}

// Recognize one or two LDA/branch pairs in private WRAM. Each shared
// read still runs at its original clock, including arbitration and IRQs.
struct SCPUIRAMPollPair
{
    Uint32 pc, addr, eventPrefix;
    Uint8 loadBytes, branch, rel, speed, loadCost, lastOperand;
};

static Bool DecodeSCPUIRAMPollPair(const SNCpuT &cpu, Uint32 pc,
                                 const Uint8 *code, Uint32 available,
                                 SCPUIRAMPollPair &pair)
{
    if (available < 4) return FALSE;
    Uint32 addr, length;
    switch (code[0]) {
    case 0xA5: // Aligned native direct page: no extra DP cycle.
        if (cpu.Regs.rDP & 0xFF) return FALSE;
        addr = (Uint16)(cpu.Regs.rDP + code[1]); length = 2; break;
    case 0xAD:
        if (available < 5) return FALSE;
        addr = cpu.Regs.rDB | (code[1] | ((Uint32)code[2] << 8)); length = 3; break;
    case 0xAF:
        if (available < 6) return FALSE;
        addr = code[1] | ((Uint32)code[2] << 8) | ((Uint32)code[3] << 16); length = 4; break;
    default: return FALSE;
    }
    if (available <= length+2 || (addr & 0x40F800u) != 0x003000u || addr > 0xFFFFFFu ||
        (code[length] != 0xF0 && code[length] != 0xD0)) return FALSE;
    pair.pc = pc; pair.addr = addr; pair.loadBytes = (Uint8)length;
    pair.branch = code[length]; pair.rel = code[length+1];
    return TRUE;
}

#if defined(__mips__) && !SNESTICLE_ROMLAB
Bool SnesSystem::TryPairedSA1Poll(const SNCPUSA1HostPollPair *pairs, Uint32 count)
{
    if (m_nSA1LineClock<0 || m_Cpu.Cycles<96 || m_bLineIRQReschedule ||
        m_Cpu.uIrqPending || m_Cpu.uNmiDmaDelay || m_Cpu.uSignal ||
        m_Cpu.nAbortCycles || m_nSA1LineClock>SNES_CYCLESPERLINE)
        return FALSE;
    SNCPUSA1PairedResult result;
#if SNDBG_LOG
    ++g_SA1PairedAttempts;
    const Uint32 start=ProfCtrGetCycle();
#endif
    if (!m_SA1.RunPairedHostPoll(&m_Cpu,pairs,count,(Uint32)m_nSA1LineClock,
            SNES_CYCLESPERLINE,&result)) return FALSE;
    m_nSA1LineClock=(Int32)result.endClock;
    RefreshSCPUIRQ();
#if SNDBG_LOG
    ++g_SA1PairedBlocks;
    g_SA1PairedSyncs+=result.syncs;
    g_SA1PairedReads+=result.reads;
    g_DbgChipReads[SNDBG_CHIP_SA1]+=result.reads;
    g_SCPUPollIRAMExecuted+=result.reads;
    g_SCPUPollWordReads+=result.wordReads;
    g_SA1PairedCycles+=(Uint32)(ProfCtrGetCycle()-start);
#endif
    return TRUE;
}
#endif

Bool SnesSystem::TryExecuteSCPUIRAMPoll(Uint32 pc, const SNCpuBankT &bank)
{
    const Uint8 op = bank.pMem[pc];
    if (op != 0xA5 && op != 0xAD && op != 0xAF && op != 0xF0 && op != 0xD0)
        return FALSE;
    if (m_SA1.CanDeferHostPoll()) return FALSE;
    if ((m_Cpu.Regs.rP & SNCPU_FLAG_X) &&
        ((m_Cpu.Regs.rX.w | m_Cpu.Regs.rY.w) & 0xFF00)) return FALSE;
    if (bank.uBankCycle != SNCPU_CYCLE_SLOW) return FALSE;
    const Uint32 page = pc & ~((Uint32)SNCPU_BANK_MASK);
    SCPUIRAMPollPair pairs[2] = {};
    unsigned count = 0, phase = 0;
    // A private WRAM loop may be self-modifying. Recheck every byte the
    // original decoder could inspect, as well as its DP/DB inputs.
    // The memory mapping/timing and IRQ checks below remain per invocation.
    struct PollDecodeCache {
        Uint32 pc, dp, db;
        Uint8 bytes[22];
        SCPUIRAMPollPair pairs[2];
        unsigned count, phase;
    };
    static PollDecodeCache cache[16];
    PollDecodeCache &entry = cache[pc & 15u];
    const Bool cacheable = pc-page >= 10u && pc-page <= SNCPU_BANK_SIZE-12u;
    const Uint8 *window = cacheable ? bank.pMem+pc-10 : NULL;
    const Bool cacheHit = cacheable && entry.count && entry.pc == pc &&
        entry.dp == m_Cpu.Regs.rDP && entry.db == m_Cpu.Regs.rDB &&
        memcmp(entry.bytes,window,sizeof(entry.bytes)) == 0;
    if (cacheHit) {
        count=entry.count; phase=entry.phase;
        memcpy(pairs,entry.pairs,sizeof(pairs));
    }
    // The scheduler can enter at either load or branch of a recognized loop.
    if (!count) for (Uint32 back = 0; back <= 10 && back <= pc-page; ++back) {
        const Uint32 start = pc-back, available = SNCPU_BANK_SIZE-(start-page);
        if (!DecodeSCPUIRAMPollPair(m_Cpu,start,bank.pMem+start,available,pairs[0])) continue;
        const Uint32 next = start+pairs[0].loadBytes+2;
        if ((Int8)pairs[0].rel == -(Int32)(pairs[0].loadBytes+2)) count=1;
        else if ((Int8)pairs[0].rel >= 0 &&
                 DecodeSCPUIRAMPollPair(m_Cpu,next,bank.pMem+next,
                                       available-(next-start),pairs[1]) &&
                 (Int8)pairs[1].rel == -(Int32)(next-start+pairs[1].loadBytes+2) &&
                 (Uint32)pairs[0].rel >= pairs[1].loadBytes+2) count=2;
        else continue;
        for (unsigned i=0; i<count; ++i) {
            if (pc==pairs[i].pc || pc==pairs[i].pc+pairs[i].loadBytes) {
                phase=i; break;
            }
            if (i+1==count) count=0;
        }
        if (count) break;
    }
    if (!count) return FALSE;
    if (cacheable && !cacheHit) {
        entry.pc=pc; entry.dp=m_Cpu.Regs.rDP; entry.db=m_Cpu.Regs.rDB;
        memcpy(entry.bytes,window,sizeof(entry.bytes));
        memcpy(entry.pairs,pairs,sizeof(pairs));
        entry.count=count; entry.phase=phase;
    }
    // These addresses must still use the canonical SA-1 I/O trap.
    for (unsigned i=0;i<count;++i) {
        const SNCpuBankT &mem=m_Cpu.Bank[pairs[i].addr>>SNCPU_BANK_SHIFT];
        if (mem.pMem || mem.pReadTrapFunc!=Read2000) return FALSE;
        pairs[i].speed=mem.uBankCycle;
        pairs[i].loadCost=pairs[i].loadBytes*bank.uBankCycle+mem.uBankCycle;
        pairs[i].lastOperand=bank.pMem[pairs[i].pc+pairs[i].loadBytes-1];
        // This address is immutable for the admitted poll loop. Check
        // the actual tracker mapping once, then append its packed I-RAM
        // read directly at each original bus timestamp.
        const Uint8 type=g_SNCPU_SA1HostBusPage[pairs[i].addr>>SNCPU_BANK_SHIFT];
        pairs[i].eventPrefix=(
            g_SNCPU_SA1BusTrackEnabled && g_SNCPU_SA1BusHostCpu==&m_Cpu &&
            (type==SNCPU_SA1_BUS_IRAM || (type==SNCPU_SA1_BUS_MIX_HIGH &&
                (pairs[i].addr&0xf800u)==0x3000u))) ?
            ((SNCPU_SA1_BUS_IRAM<<19) | (1u<<17) |
                (pairs[i].speed<SNCPU_CYCLE_SLOW ? (1u<<16) : 0)) : 0;
    }
#if defined(__mips__) && !SNESTICLE_ROMLAB
    SNCPUSA1HostPollPair fused[2]={};
    for (unsigned i=0;i<count;++i) {
        const SCPUIRAMPollPair &p=pairs[i];
        fused[i].pc=p.pc; fused[i].addr=p.addr;
        fused[i].target=(p.pc&0xff0000u)|((p.pc+p.loadBytes+2+(Int8)p.rel)&0xffffu);
        fused[i].iramPrefix=p.eventPrefix; fused[i].loadBytes=p.loadBytes;
        fused[i].dataBytes=1; fused[i].fetchSpeed=bank.uBankCycle;
        fused[i].dataSpeed=p.speed; fused[i].mask=SNCPU_FLAG_Z;
        fused[i].want=p.branch==0xf0?SNCPU_FLAG_Z:0; fused[i].rel=p.rel;
    }
    if (TryPairedSA1Poll(fused,count)) return TRUE;
#endif
    m_Cpu.nAbortCycles=0;
    m_Cpu.bRunning=TRUE;
    while (m_Cpu.Cycles>0 && !m_Cpu.uSignal && !m_bLineIRQReschedule) {
        const SCPUIRAMPollPair &pair=pairs[phase];
        if (pc==pair.pc) {
            m_Cpu.Cycles -= pair.loadCost;
            m_Cpu.uCpuCycleCount += pair.loadBytes+1;
            // The admitted $3000-$37FF physical I-RAM read has no
            // other trap side effects. Keep the original bus timestamp,
            // synchronization, chip read accounting and open-bus latch.
            m_Cpu.uOpenBus=pair.lastOperand;
            const Int32 clock=SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
            if (pair.eventPrefix)
                SNCPUSA1BusAppendEvent((Uint32)clock,pair.eventPrefix);
            else SNCPUSA1BusRecord(&m_Cpu,pair.addr,pair.speed,1);
            // Reuse this same timestamp for the actual synchronization.
            SN_PROFILE_SA1_SYNC(SA1SyncPoll, pair.addr, pc, SyncSA1To(clock));
#if SNDBG_LOG
            ++g_DbgChipReads[SNDBG_CHIP_SA1];
#endif
            const Uint8 value=m_SA1.ReadIRAM((Uint16)pair.addr);
            m_Cpu.uOpenBus=value;
            m_Cpu.Regs.rA.b.l=value;
            m_Cpu.Regs.rP=(m_Cpu.Regs.rP & ~(SNCPU_FLAG_N|SNCPU_FLAG_Z)) |
                          (value & SNCPU_FLAG_N) | (value?0:SNCPU_FLAG_Z);
            pc+=pair.loadBytes;
#if SNESTICLE_ROMLAB
            ++g_RomLabSCPUPollExecuted;
#endif
#if SNDBG_LOG
            ++g_SCPUPollIRAMExecuted;
#endif
            if (m_Cpu.Cycles<=0 || m_Cpu.uSignal || m_bLineIRQReschedule) break;
        }
        const Bool taken=(pair.branch==0xF0)==((m_Cpu.Regs.rP & SNCPU_FLAG_Z)!=0);
        m_Cpu.uOpenBus=pair.rel;
        m_Cpu.Cycles-=2*bank.uBankCycle+(taken?SNCPU_CYCLE_FAST:0);
        m_Cpu.uCpuCycleCount+=2+(taken?1:0);
        const Uint32 after=pc+2;
        pc=taken?((pc&0xFF0000u)|((after+(Int8)pair.rel)&0xFFFFu)):after;
        if (pc==pairs[0].pc) phase=0;
        else if (count==2 && pc==pairs[1].pc) phase=1;
        else break;
    }
    m_Cpu.Regs.rPC=pc;
    m_Cpu.bRunning=FALSE;
    if (m_Cpu.nAbortCycles) {
        m_Cpu.Cycles+=m_Cpu.nAbortCycles;
        m_Cpu.nAbortCycles=0;
    }
    return TRUE;
}

// Private WRAM cannot be modified by the SA-1. A ROM LDA dp / BEQ or
// BNE wait can therefore retire without dispatch, provided every ROM
// fetch is still recorded at its original clock for the shared bus.
Bool SnesSystem::TryFastForwardSA1ROMPoll(Uint32 pc, const SNCpuBankT &bank)
{
    if (bank.bRAM || !bank.pMem || !m_pRom || (m_Cpu.Regs.rDP & 0xff) ||
        m_Cpu.nAbortCycles || g_SNCPU_SA1BusHostCpu != &m_Cpu ||
        !g_SNCPU_SA1BusTrackEnabled ||
        g_SNCPU_SA1HostBusPage[pc >> SNCPU_BANK_SHIFT] != SNCPU_SA1_BUS_ROM)
        return FALSE;
    const Uint8 *code = bank.pMem + pc;
    const bool branch = *code == 0xf0 || *code == 0xd0;
    if (branch) {
        if ((pc & SNCPU_BANK_MASK) < 2u) return FALSE;
        pc -= 2; code -= 2;
    }
    if ((pc & SNCPU_BANK_MASK) > SNCPU_BANK_SIZE - 4u ||
        (pc & 0xffffu) > 0xfffbu || m_pRom->GetBytes() < 4u ||
        (uintptr_t)code - (uintptr_t)m_pRom->GetData() > m_pRom->GetBytes() - 4u ||
        code[0] != 0xa5 || (code[2] != 0xf0 && code[2] != 0xd0) || code[3] != 0xfc)
        return FALSE;
    const Uint32 addr = (Uint16)(m_Cpu.Regs.rDP + code[1]);
    const SNCpuBankT &data = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    if (!data.pMem || !data.bRAM ||
        (uintptr_t)data.pMem + addr - (uintptr_t)m_Ram >= sizeof(m_Ram) ||
        g_SNCPU_SA1HostBusPage[addr >> SNCPU_BANK_SHIFT] != SNCPU_SA1_BUS_NONE)
        return FALSE;
    const Uint8 value = data.pMem[addr];
    const bool wantZero = code[2] == 0xf0;
    if ((value == 0) != wantZero ||
        (branch && ((m_Cpu.Regs.rP & SNCPU_FLAG_Z) != 0) != wantZero))
        return FALSE;
    const Uint32 speed = bank.uBankCycle;
    if (speed != (Uint32)SNCPU_CYCLE_FAST && speed != (Uint32)SNCPU_CYCLE_SLOW) return FALSE;
    const Int32 loadCost = 2u * speed + data.uBankCycle;
    const Int32 branchCost = 2u * speed + SNCPU_CYCLE_FAST;
    const Int32 cost = loadCost + branchCost;
    const Int32 repeat = (m_Cpu.Cycles - 1) / cost;
    if (repeat <= 0) return FALSE;
    const Uint32 index = g_SNCPU_SA1BusEventCount;
    if (index > SNCPU_SA1_BUS_EVENT_MAX ||
        (Uint32)(repeat+1) > (SNCPU_SA1_BUS_EVENT_MAX - index) / 4u)
        return FALSE;
    Uint32 clock = (Uint32)SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
    const Uint32 event = (SNCPU_SA1_BUS_ROM << 19) | (1u << 17) |
                         (speed == (Uint32)SNCPU_CYCLE_FAST ? (1u << 16) : 0u);
    Uint32 *out = g_SNCPU_SA1BusEventInfo + index;
    const Uint32 second = branch ? branchCost : loadCost;
    for (Int32 i=0; i<repeat; ++i, clock+=cost) {
        *out++ = event | (clock + speed);
        *out++ = event | (clock + 2u*speed);
        *out++ = event | (clock + second + speed);
        *out++ = event | (clock + second + 2u*speed);
#if SNESTICLE_ROMLAB
        if (branch) SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc+2,code[2]);
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc,code[0]);
        if (!branch) SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc+2,code[2]);
#endif
    }
    SNCPUConsumeCycles(&m_Cpu, repeat*cost);
    m_Cpu.uCpuCycleCount += (Uint32)repeat*6u;
    m_Cpu.Regs.rA.b.l = value;
    m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~(SNCPU_FLAG_N|SNCPU_FLAG_Z)) |
                    (value & SNCPU_FLAG_N) | (value ? 0 : SNCPU_FLAG_Z);
    m_Cpu.uOpenBus = branch ? value : code[3];

    // Finish exactly the same partial iteration as the interpreter. The
    // scheduler starts an instruction iff the remaining budget is positive.
    bool atBranch = branch;
    while (m_Cpu.Cycles > 0) {
        *out++ = event | (clock + speed);
        *out++ = event | (clock + 2u*speed);
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc+(atBranch?2:0),code[atBranch?2:0]);
#endif
        const Int32 elapsed = atBranch ? branchCost : loadCost;
        SNCPUConsumeCycles(&m_Cpu,elapsed);
        m_Cpu.uCpuCycleCount += 3u;
        m_Cpu.uOpenBus = atBranch ? code[3] : value;
        clock += elapsed;
        atBranch = !atBranch;
    }
    m_Cpu.Regs.rPC = pc + (atBranch ? 2u : 0u);
    g_SNCPU_SA1BusEventCount = (Uint32)(out-g_SNCPU_SA1BusEventInfo);
#if SNESTICLE_ROMLAB
    g_RomLabSCPUPollSkipped += (Uint32)repeat;
#endif
#if SNDBG_LOG
    g_SCPUPollROM += (Uint32)repeat;
#endif
    return TRUE;
}

// A ROM-based LDA absolute / BEQ or BNE wait on physical SA-1 I-RAM.
// Unlike private WRAM polling, all instruction fetches contend with the
// cartridge CPU. Preserve the bus stream, including the packed operand
// word, and synchronize separately at each byte of the data operand.
Bool SnesSystem::TryExecuteSCPUROMIRAMPoll(Uint32 pc, const SNCpuBankT &bank)
{
    if (!bank.pMem || bank.bRAM || !m_pRom || m_Cpu.nAbortCycles ||
        g_SNCPU_SA1BusHostCpu!=&m_Cpu || !g_SNCPU_SA1BusTrackEnabled ||
        g_SNCPU_SA1HostBusPage[pc>>SNCPU_BANK_SHIFT]!=SNCPU_SA1_BUS_ROM)
        return FALSE;
    const Uint8 *code=bank.pMem+pc;
    bool branch=code[0]==0xf0 || code[0]==0xd0;
    if (branch) {
        if ((pc&SNCPU_BANK_MASK)<3u) return FALSE;
        pc-=3; code-=3;
    }
    if ((pc&SNCPU_BANK_MASK)>SNCPU_BANK_SIZE-5u || (pc&0xffffu)>0xfffau ||
        m_pRom->GetBytes()<5u ||
        (uintptr_t)code-(uintptr_t)m_pRom->GetData()>m_pRom->GetBytes()-5u ||
        code[0]!=0xad || (code[3]!=0xf0 && code[3]!=0xd0) || code[4]!=0xfb)
        return FALSE;
    const Uint32 addr=m_Cpu.Regs.rDB|code[1]|((Uint32)code[2]<<8);
    const bool word=!(m_Cpu.Regs.rP&SNCPU_FLAG_M);
    if ((addr&0x40f800u)!=0x003000u || addr>0xffffffu ||
        (word && (addr&0x7ffu)==0x7ffu) ||
        ((m_Cpu.Regs.rP&SNCPU_FLAG_X) && ((m_Cpu.Regs.rX.w|m_Cpu.Regs.rY.w)&0xff00u)))
        return FALSE;
    const SNCpuBankT &io=m_Cpu.Bank[addr>>SNCPU_BANK_SHIFT];
    const Uint32 tag=g_SNCPU_SA1HostBusPage[addr>>SNCPU_BANK_SHIFT];
    const Uint32 speed=bank.uBankCycle, dataSpeed=io.uBankCycle;
    if (io.pMem || io.pReadTrapFunc!=Read2000 ||
        (tag!=SNCPU_SA1_BUS_IRAM && tag!=SNCPU_SA1_BUS_MIX_HIGH) ||
        (speed!=SNCPU_CYCLE_FAST && speed!=SNCPU_CYCLE_SLOW) ||
        (dataSpeed!=SNCPU_CYCLE_FAST && dataSpeed!=SNCPU_CYCLE_SLOW))
        return FALSE;
    const Uint32 romPrefix=(SNCPU_SA1_BUS_ROM<<19) |
        (speed==SNCPU_CYCLE_FAST?1u<<16:0u);
    const Uint32 ramPrefix=(SNCPU_SA1_BUS_IRAM<<19)|(1u<<17) |
        (dataSpeed==SNCPU_CYCLE_FAST?1u<<16:0u);
    const bool wantZero=code[3]==0xf0;
#if defined(__mips__) && !SNESTICLE_ROMLAB
    SNCPUSA1HostPollPair fused={};
    fused.pc=pc; fused.addr=addr; fused.target=pc;
    fused.romPrefix=romPrefix; fused.iramPrefix=ramPrefix;
    fused.loadBytes=3; fused.dataBytes=word?2:1;
    fused.fetchSpeed=speed; fused.dataSpeed=dataSpeed;
    fused.mask=SNCPU_FLAG_Z; fused.want=wantZero?SNCPU_FLAG_Z:0; fused.rel=code[4];
    if (TryPairedSA1Poll(&fused,1)) return TRUE;
#endif
    m_Cpu.nAbortCycles=0; m_Cpu.bRunning=TRUE;
    while (m_Cpu.Cycles>0 && !m_Cpu.uSignal && !m_bLineIRQReschedule) {
        if (!branch) {
#if SNESTICLE_ROMLAB
            SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc,0xad);
#endif
            const Uint32 clock=(Uint32)SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
            /* There is no synchronization between the three fetches.
               Keep the old event granularity at the line/capacity boundary,
               where a partially finalized instruction must remain visible. */
            if (clock+3u*speed<=(Uint32)m_nGSULineLimit &&
                g_SNCPU_SA1BusEventCount<=SNCPU_SA1_BUS_EVENT_MAX-3u) {
                SNCPUSA1BusAppendEvent(clock+3u*speed,romPrefix|(3u<<17));
            } else {
                SNCPUSA1BusAppendEvent(clock+speed,romPrefix|(1u<<17));
#if defined(__mips__)
                SNCPUSA1BusAppendEvent(clock+3u*speed,romPrefix|(2u<<17));
#else
                SNCPUSA1BusAppendEvent(clock+2u*speed,romPrefix|(1u<<17));
                SNCPUSA1BusAppendEvent(clock+3u*speed,romPrefix|(1u<<17));
#endif
            }
            m_Cpu.Cycles-=3*speed; m_Cpu.uCpuCycleCount+=3;
            m_Cpu.uOpenBus=code[2];
            Uint32 value=0;
            for (unsigned byte=0;byte<(word?2u:1u);++byte) {
                m_Cpu.Cycles-=dataSpeed; ++m_Cpu.uCpuCycleCount;
                const Int32 end=SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
                SNCPUSA1BusAppendEvent((Uint32)end,ramPrefix);
                SN_PROFILE_SA1_SYNC(SA1SyncPoll, addr+byte, pc, SyncSA1To(end));
                const Uint8 data=m_SA1.ReadIRAM((Uint16)(addr+byte));
                m_Cpu.uOpenBus=data; value|=(Uint32)data<<(8*byte);
#if SNESTICLE_ROMLAB
                ++g_RomLabSCPUPollExecuted;
#endif
#if SNDBG_LOG
                ++g_DbgChipReads[SNDBG_CHIP_SA1];
                ++g_SCPUPollIRAMExecuted;
#endif
            }
            if (word) m_Cpu.Regs.rA.w=(Uint16)value;
            else m_Cpu.Regs.rA.b.l=(Uint8)value;
            m_Cpu.Regs.rP=(m_Cpu.Regs.rP&~(SNCPU_FLAG_N|SNCPU_FLAG_Z)) |
                ((word?value>>8:value)&SNCPU_FLAG_N) | (value?0:SNCPU_FLAG_Z);
            branch=true;
            if (m_Cpu.Cycles<=0 || m_Cpu.uSignal || m_bLineIRQReschedule) break;
        }
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc+3,code[3]);
#endif
        const Uint32 clock=(Uint32)SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
        if (clock+2u*speed<=(Uint32)m_nGSULineLimit &&
            g_SNCPU_SA1BusEventCount<=SNCPU_SA1_BUS_EVENT_MAX-2u) {
            SNCPUSA1BusAppendEvent(clock+2u*speed,romPrefix|(2u<<17));
        } else {
            SNCPUSA1BusAppendEvent(clock+speed,romPrefix|(1u<<17));
            SNCPUSA1BusAppendEvent(clock+2u*speed,romPrefix|(1u<<17));
        }
        const bool taken=((m_Cpu.Regs.rP&SNCPU_FLAG_Z)!=0)==wantZero;
        m_Cpu.Cycles-=2u*speed+(taken?SNCPU_CYCLE_FAST:0);
        m_Cpu.uCpuCycleCount+=2+(taken?1:0);
        m_Cpu.uOpenBus=code[4];
        branch=false;
        if (!taken) { pc+=5;break; }
    }
    m_Cpu.Regs.rPC=pc+(branch?3u:0u);
    m_Cpu.bRunning=FALSE;
    if (m_Cpu.nAbortCycles) {m_Cpu.Cycles+=m_Cpu.nAbortCycles;m_Cpu.nAbortCycles=0;}
    return TRUE;
}

// Native-mode BIT absolute polling of the shared status / I-RAM bus.
// Retire every read and branch at its original timestamp. Two adjacent
// tests may share a backward edge; no game identity or fixed PC is used.
Bool SnesSystem::TryExecuteSCPUWordPoll(Uint32 pc, const SNCpuBankT &bank)
{
    if (m_Cpu.Regs.rE || (m_Cpu.Regs.rP & SNCPU_FLAG_M) ||
        !bank.bRAM || !bank.pMem || bank.uBankCycle != SNCPU_CYCLE_SLOW)
        return FALSE;
    const Uint8 op=bank.pMem[pc];
    if (op!=0x2c && op!=0xf0 && op!=0xd0 && op!=0x10 && op!=0x30 &&
        op!=0x50 && op!=0x70) return FALSE;
    // Verify private WRAM, including low-bank mirrors. All admitted bytes
    // are immutable during the loop: SA-1 cannot write S-CPU WRAM.
    const Uint32 page=pc & ~((Uint32)SNCPU_BANK_MASK);
    struct Pair { Uint32 pc,addr,target,prefix; Uint8 branch,rel,hi,speed; Bool iram; };
    Pair pairs[2]={};
    unsigned count=0, phase=0;
    auto decode=[&](Uint32 start,Pair &p)->bool {
        if (start<page || start-page>SNCPU_BANK_SIZE-5 ||
            (start&0xffffu)>0xfffau) return false;
        const Uint8 *code=bank.pMem+start;
        if ((uintptr_t)code-(uintptr_t)m_Ram>sizeof(m_Ram)-5u ||
            code[0]!=0x2c) return false;
        switch(code[3]) { case 0x10:case 0x30:case 0x50:case 0x70:
            case 0xd0:case 0xf0: break; default:return false; }
        const Uint32 addr=m_Cpu.Regs.rDB|code[1]|((Uint32)code[2]<<8);
        if (addr>0xffffffu || (addr&0x400000u)) return false;
        const Uint16 low=(Uint16)addr;
        const Bool iram=low>=0x3000u && low<0x37ffu;
        if (!iram && low!=0x2300u) return false;
        const SNCpuBankT &io=m_Cpu.Bank[addr>>SNCPU_BANK_SHIFT];
        if (io.pMem || io.pReadTrapFunc!=Read2000) return false;
        const Uint8 tag=g_SNCPU_SA1HostBusPage[addr>>SNCPU_BANK_SHIFT];
        if (!g_SNCPU_SA1BusTrackEnabled || g_SNCPU_SA1BusHostCpu!=&m_Cpu ||
            (iram && tag!=SNCPU_SA1_BUS_IRAM && tag!=SNCPU_SA1_BUS_MIX_HIGH) ||
            (!iram && tag!=SNCPU_SA1_BUS_NONE && tag!=SNCPU_SA1_BUS_MIX_HIGH))
            return false;
        p.pc=start; p.addr=addr; p.target=(start&0xff0000u)|
            ((start+5+(Int8)code[4])&0xffffu);
        p.branch=code[3]; p.rel=code[4]; p.hi=code[2]; p.speed=io.uBankCycle; p.iram=iram;
        p.prefix=(SNCPU_SA1_BUS_IRAM<<19)|(1u<<17)|
            (p.speed<SNCPU_CYCLE_SLOW?(1u<<16):0);
        return true;
    };
    for (unsigned back=0; back<=8 && back<=pc-page; ++back) {
        const Uint32 start=pc-back;
        if (!decode(start,pairs[0])) continue;
        if (decode(start+5,pairs[1]) &&
            (pairs[0].target==start || pairs[0].target>=start+10) &&
            pairs[1].target==start) count=2;
        else if (pairs[0].target==start) count=1;
        else continue;
        for (phase=0;phase<count;++phase)
            if (pc==pairs[phase].pc || pc==pairs[phase].pc+3) break;
        if (phase<count) break;
        count=0;
    }
    if (!count) return FALSE;
#if defined(__mips__) && !SNESTICLE_ROMLAB
    SNCPUSA1HostPollPair fused[2]={};
    Bool allIRAM=TRUE, hasStatus=FALSE;
    for (unsigned i=0;i<count;++i) {
        const Pair &p=pairs[i];
        allIRAM=allIRAM && p.iram;
        hasStatus=hasStatus || !p.iram;
        fused[i].pc=p.pc; fused[i].addr=p.addr; fused[i].target=p.target;
        fused[i].iramPrefix=p.iram?p.prefix:0; fused[i].loadBytes=3; fused[i].dataBytes=2;
        fused[i].fetchSpeed=bank.uBankCycle; fused[i].dataSpeed=p.speed;
        fused[i].mask=(p.branch==0xf0||p.branch==0xd0)?SNCPU_FLAG_Z:
            ((p.branch==0x10||p.branch==0x30)?SNCPU_FLAG_N:SNCPU_FLAG_V);
        fused[i].want=(p.branch==0xf0||p.branch==0x30||p.branch==0x70)?fused[i].mask:0;
        fused[i].rel=p.rel; fused[i].bitTest=1;
    }
    if (allIRAM && TryPairedSA1Poll(fused,count)) return TRUE;
    if (hasStatus) {
#if SNDBG_LOG
        ++g_SA1StatusAttempts;
#endif
    }
    if (hasStatus && !(m_IO.m_Regs.timeup&0x80u) && m_nSA1LineClock>=0) {
        SNCPUSA1PairedResult result;
#if SNDBG_LOG
        ++g_SA1StatusEligible;
#endif
#if SNDBG_LOG
        const Uint32 start=ProfCtrGetCycle();
#endif
        if (m_SA1.RunHostStatusPoll(&m_Cpu,fused,count,(Uint32)m_nSA1LineClock,
                SNES_CYCLESPERLINE,&result)) {
            m_nSA1LineClock=(Int32)result.endClock;
            if (result.syncs) RefreshSCPUIRQ();
#if SNDBG_LOG
            g_DbgChipReads[SNDBG_CHIP_SA1]+=result.reads;
            g_SCPUPollWordReads+=result.wordReads;
            ++g_SA1StatusBlocks;
            g_SA1StatusReads+=result.reads;
            g_SA1StatusNativeWords+=result.nativeStatusWords;
            g_SA1StatusCycles+=(Uint32)(ProfCtrGetCycle()-start);
#endif
            return TRUE;
        }
    }
#endif
    m_Cpu.nAbortCycles=0;
    m_Cpu.bRunning=TRUE;
    while (m_Cpu.Cycles>0 && !m_Cpu.uSignal && !m_bLineIRQReschedule) {
        const Pair &p=pairs[phase];
        if (pc==p.pc) {
#if SNESTICLE_ROMLAB
            SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc,0x2c);
#endif
            m_Cpu.Cycles-=3*bank.uBankCycle;
            m_Cpu.uCpuCycleCount+=3;
            m_Cpu.uOpenBus=p.hi;
            Uint32 value=0;
            // The second byte occurs even if byte one requests dispatch
            // exit (IRQ); the held abort budget remains in the clock.
            for (unsigned byte=0;byte<2;++byte) {
                m_Cpu.Cycles-=p.speed; ++m_Cpu.uCpuCycleCount;
                const Int32 clock=SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
                if (p.iram) SNCPUSA1BusAppendEvent((Uint32)clock,p.prefix);
                SN_PROFILE_SA1_SYNC(SA1SyncPoll, p.addr+byte, pc, SyncSA1To(clock));
#if SNDBG_LOG
                ++g_DbgChipReads[SNDBG_CHIP_SA1];
                ++g_SCPUPollWordReads;
                if (p.iram) ++g_SCPUPollIRAMExecuted;
#endif
#if SNESTICLE_ROMLAB
                ++g_RomLabSCPUPollExecuted;
#endif
                const Uint8 data=p.iram ? m_SA1.ReadIRAM((Uint16)(p.addr+byte)):
                    m_SA1.ReadSCPURegister((Uint16)(p.addr+byte),m_Cpu.uOpenBus);
                m_Cpu.uOpenBus=data; value|=(Uint32)data<<(byte*8);
            }
            m_Cpu.Regs.rP=(m_Cpu.Regs.rP&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z)) |
                ((value>>8)&(SNCPU_FLAG_N|SNCPU_FLAG_V)) |
                ((m_Cpu.Regs.rA.w&value)?0:SNCPU_FLAG_Z);
            pc+=3;
            if (m_Cpu.Cycles<=0 || m_Cpu.uSignal || m_bLineIRQReschedule) break;
        }
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu,pc,p.branch);
#endif
        const Uint8 mask=(p.branch==0xf0 || p.branch==0xd0)?SNCPU_FLAG_Z:
            ((p.branch==0x10 || p.branch==0x30)?SNCPU_FLAG_N:SNCPU_FLAG_V);
        const Bool want=p.branch==0xf0 || p.branch==0x30 || p.branch==0x70;
        const Bool taken=((m_Cpu.Regs.rP&mask)!=0)==want;
        m_Cpu.Cycles-=2*bank.uBankCycle+(taken?SNCPU_CYCLE_FAST:0);
        m_Cpu.uCpuCycleCount+=2+(taken?1:0);
        m_Cpu.uOpenBus=p.rel; pc=taken?p.target:p.pc+5;
        if (pc==pairs[0].pc) phase=0;
        else if (count==2 && pc==pairs[1].pc) phase=1;
        else break;
    }
    m_Cpu.Regs.rPC=pc; m_Cpu.bRunning=FALSE;
    if (m_Cpu.nAbortCycles) { m_Cpu.Cycles+=m_Cpu.nAbortCycles; m_Cpu.nAbortCycles=0; }
    return TRUE;
}

// Skip only complete, side-effect-free iterations of two known polling
// instruction shapes in private WRAM. Measure one real iteration in the
// selected backend, and leave the last iteration to normal execution.
Bool SnesSystem::TryFastForwardSCPUPoll()
{
#if SNES_DEBUG
	return FALSE;
#endif
#if SNESTICLE_ROMLAB
	if (!g_RomLabSCPUPollFastPath && !g_RomLabSA1ROMPollOnly) return FALSE;
#endif
	if (!m_bSA1 || m_Cpu.Cycles < 160 || m_Cpu.uSignal ||
	    m_Cpu.uIrqPending || m_Cpu.uNmiDmaDelay || m_Cpu.Regs.rE ||
	    m_bLineIRQReschedule)
		return FALSE;
	const Int32 clock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
	if (clock < 0 || clock + m_Cpu.Cycles > SNES_CYCLESPERLINE)
		return FALSE;
	Uint32 pc = m_Cpu.Regs.rPC & 0xFFFFFFu;
	const SNCpuBankT &bank = m_Cpu.Bank[pc >> SNCPU_BANK_SHIFT];
    if (bank.pMem && !bank.bRAM) {
#if defined(__mips__) && !SNESTICLE_ROMLAB
        const Uint8 opcode = bank.pMem[pc];
        if ((opcode == 0x54 || opcode == 0x44) && TryExecuteBlockMove(pc, bank))
            return TRUE;
#endif
#if SNESTICLE_ROMLAB
        if (g_RomLabSCPUPollFastPath && TryExecuteSCPUROMIRAMPoll(pc,bank))
#else
        if (TryExecuteSCPUROMIRAMPoll(pc,bank))
#endif
            return TRUE;
    }
    if (!(m_Cpu.Regs.rP & SNCPU_FLAG_M)) {
#if SNESTICLE_ROMLAB
        if (!g_RomLabSCPUPollFastPath) return FALSE;
#endif
        return TryExecuteSCPUWordPoll(pc,bank);
    }
	if (bank.pMem && !bank.bRAM)
		return TryFastForwardSA1ROMPoll(pc, bank);
#if SNESTICLE_ROMLAB
	if (g_RomLabSA1ROMPollOnly && !g_RomLabSCPUPollFastPath) return FALSE;
#endif
	if ((pc & 0xFE0000u) != 0x7E0000u ||
	    (pc & SNCPU_BANK_MASK) > SNCPU_BANK_SIZE - 6u)
		return FALSE;
	if (!bank.pMem || !bank.bRAM) return FALSE;
	if (TryExecuteSCPUIRAMPoll(pc, bank)) return TRUE;
	const Uint8 *code = bank.pMem + pc;
	Bool branchPhase = FALSE;
	if ((code[0] == 0xF0 || code[0] == 0xD0) &&
	    (code[1] == 0xFB || code[1] == 0xFA))
	{
		const Uint32 back = code[1] == 0xFB ? 3u : 4u;
		if ((pc & SNCPU_BANK_MASK) < back) return FALSE;
		pc -= back;
		code -= back;
		branchPhase = TRUE;
	}
	Uint32 loadBytes;
	Bool shared = FALSE;
	if (code[0] == 0x2C && code[1] == 0x12 && code[2] == 0x42 &&
	    !(m_Cpu.Regs.rDB & 0x400000u) && (Uint8)m_Cpu.Regs.rA.w == 0x80 &&
	    m_IO.IsAutoJoypadSettled())
		loadBytes = 3; // BIT $4212, VBlank bit only.
	else if (code[0] == 0xAF && !(code[3] & 0x40) &&
	         (code[2] & 0xF8) == 0x30 && m_SA1.CanDeferHostPoll())
	{
		loadBytes = 4; // LDA long, physical shared I-RAM.
		shared = TRUE;
	}
	else if (code[0] == 0xAD && !(m_Cpu.Regs.rDB & 0x400000u) &&
	         (code[2] & 0xF8) == 0x30 && m_SA1.CanDeferHostPoll())
	{
		loadBytes = 3; // LDA absolute, physical shared I-RAM.
		shared = TRUE;
	}
	else return FALSE;
	if ((code[loadBytes] != 0xF0 && code[loadBytes] != 0xD0) ||
	    (Int8)code[loadBytes+1] != -(Int32)(loadBytes+2))
		return FALSE;

	if (branchPhase)
	{
		if (m_Cpu.Regs.rPC != pc + loadBytes) return FALSE;
		SNCPUExecuteOne(&m_Cpu);
		if (m_Cpu.Cycles < 160 || m_Cpu.uSignal || m_bLineIRQReschedule ||
		    m_Cpu.Regs.rPC != pc) return TRUE;
	}
	const Int32 before = m_Cpu.Cycles;
	const Uint32 machineBefore = m_Cpu.uCpuCycleCount;
	SNCPUExecuteOne(&m_Cpu);
	if (m_Cpu.Cycles <= 0 || m_Cpu.uSignal || m_bLineIRQReschedule ||
	    m_Cpu.Regs.rPC != pc + loadBytes)
		return TRUE;
	SNCPUExecuteOne(&m_Cpu);
	const Int32 cost = before - m_Cpu.Cycles;
	const Uint32 machineCost = m_Cpu.uCpuCycleCount - machineBefore;
	if (cost <= 0 || !machineCost || m_Cpu.Cycles <= cost || m_Cpu.uSignal ||
	    m_bLineIRQReschedule || m_Cpu.Regs.rPC != pc ||
	    (shared && !m_SA1.CanDeferHostPoll()))
		return TRUE;

	// Leave one full real iteration and any partial tail to the interpreter.
	const Int32 repeat = (m_Cpu.Cycles - 1) / cost - 1;
	if (repeat > 0)
	{
		SNCPUConsumeCycles(&m_Cpu, repeat * cost);
		m_Cpu.uCpuCycleCount += (Uint32)repeat * machineCost;
#if SNESTICLE_ROMLAB
		g_RomLabSCPUPollSkipped += (Uint32)repeat;
#endif
#if SNDBG_LOG
		if (shared) g_SCPUPollIRAM += (Uint32)repeat;
		else g_SCPUPollVBlank += (Uint32)repeat;
#endif
	}
	return TRUE;
}

// MVN/MVP from immutable ROM code into private WRAM. Shared BW-RAM
// sources still synchronize at each byte. Both paths stop at the same
// instruction, scheduler and mapping boundaries as the interpreter.
Bool SnesSystem::TryExecuteBlockMove(Uint32 pc, const SNCpuBankT &bank)
{
    if (m_Cpu.Regs.rE || (m_Cpu.Regs.rP & SNCPU_FLAG_X) ||
        (pc & SNCPU_BANK_MASK) > SNCPU_BANK_SIZE - 3 ||
        (pc & 0xffffu) > 0xfffcu)
        return FALSE;
    const Uint8 *code = bank.pMem + pc;
    const bool forward = code[0] == 0x54;
    const Uint32 src = ((Uint32)code[2] << 16) | m_Cpu.Regs.rX.w;
    const Uint32 dst = ((Uint32)code[1] << 16) | m_Cpu.Regs.rY.w;
    const SNCpuBankT &sb = m_Cpu.Bank[src >> SNCPU_BANK_SHIFT];
    const SNCpuBankT &db = m_Cpu.Bank[dst >> SNCPU_BANK_SHIFT];
    if (!db.pMem || !db.bRAM) return FALSE;
    if (m_bSA1) {
        if (sb.pMem || sb.pReadTrapFunc != ReadSA1BWRAM) return FALSE;
    } else if (!sb.pMem) return FALSE;
    Uint8 *to = db.pMem + dst;
    const Uint32 so = src & SNCPU_BANK_MASK, d = dst & SNCPU_BANK_MASK;
    const Uint32 cost = 3u * bank.uBankCycle + sb.uBankCycle + db.uBankCycle +
                        2u * SNCPU_CYCLE_FAST;
    Uint32 count = (Uint32)(m_Cpu.Cycles - 1) / cost + 1;
    const Uint32 remain = (Uint32)m_Cpu.Regs.rA.w + 1u;
    if (count > remain) count = remain;
    const Uint32 sourceRoom = forward ? SNCPU_BANK_SIZE - so : so + 1;
    const Uint32 destRoom = forward ? SNCPU_BANK_SIZE - d : d + 1;
    if (count > sourceRoom) count = sourceRoom;
    if (count > destRoom) count = destRoom;
    if (count < 2) return FALSE;
    Uint8 *destStart = forward ? to : to - (count - 1);
    const uintptr_t ram = (uintptr_t)m_Ram;
    if ((uintptr_t)destStart - ram > sizeof(m_Ram) - count)
        return FALSE;
    // Guard code immutability independently of the bRAM flag.
    if ((uintptr_t)code - ram < sizeof(m_Ram)) return FALSE;

#if defined(__mips__) && !SNESTICLE_ROMLAB
    if (m_bSA1) {
        if (!m_pRom || m_pRom->GetBytes() < 3u ||
            (uintptr_t)code - (uintptr_t)m_pRom->GetData() > m_pRom->GetBytes() - 3u ||
            !g_SNCPU_SA1BusTrackEnabled || g_SNCPU_SA1BusHostCpu != &m_Cpu ||
            g_SNCPU_SA1HostBusPage[pc >> SNCPU_BANK_SHIFT] != SNCPU_SA1_BUS_ROM ||
            g_SNCPU_SA1HostBusPage[src >> SNCPU_BANK_SHIFT] != SNCPU_SA1_BUS_BWRAM ||
            g_SNCPU_SA1HostBusPage[dst >> SNCPU_BANK_SHIFT] != SNCPU_SA1_BUS_NONE ||
            g_SNCPU_SA1BusEventCount > SNCPU_SA1_BUS_EVENT_MAX - 4u ||
            m_Cpu.nAbortCycles ||
            (bank.uBankCycle != SNCPU_CYCLE_FAST && bank.uBankCycle != SNCPU_CYCLE_SLOW) ||
            (sb.uBankCycle != SNCPU_CYCLE_FAST && sb.uBankCycle != SNCPU_CYCLE_SLOW)
#if SNDBG_DEEP
            || g_DbgCaptureActive
#endif
            ) return FALSE;

        const Uint32 fetchSpeed = bank.uBankCycle;
        const Uint32 readCost = 3u * fetchSpeed + sb.uBankCycle;
        const Uint32 writeCost = db.uBankCycle + 2u * SNCPU_CYCLE_FAST;
        const Uint32 fetchEvent = (SNCPU_SA1_BUS_ROM << 19) | (1u << 17) |
            (fetchSpeed < SNCPU_CYCLE_SLOW ? 1u << 16 : 0u);
        const Uint32 readEvent = (SNCPU_SA1_BUS_BWRAM << 19) | (1u << 17) |
            (sb.uBankCycle < SNCPU_CYCLE_SLOW ? 1u << 16 : 0u);
        const Int32 step = forward ? 1 : -1;
        Uint32 moved = 0;
#if SNDBG_LOG
        Uint8 entryValues[64];
        const Uint32 moveNumber = g_SA1BWMoveProfile.moves++;
        const Uint32 ticket = ((moveNumber >> 6) * 2654435761u) >> 26;
        bool sample = (moveNumber & 63u) == ticket &&
            count <= sizeof(entryValues) && !m_SA1.IsCC1Active();
        bool changed = false;
        const bool direct = (src >> 16) >= 0x40u && (src >> 16) <= 0x4fu;
        auto peekBW = [&](Uint32 address) {
            return direct ? m_SA1.ReadSCPUBWRAMDirect(address) :
                            m_SA1.ReadSCPUBWRAMWindow((Uint16)address);
        };
        if (sample) {
            ++g_SA1BWMoveProfile.sampled;
            for (Uint32 i = 0; i < count; ++i)
                entryValues[i] = peekBW(src + (Int32)i * step);
        }
#endif
        m_Cpu.Regs.rDB = (Uint32)code[1] << 16;
#if SNDBG_LOG
        if (!sample) {
            const Uint32 pairedStart=ProfCtrGetCycle();
#endif
            const Uint32 firstRead=(Uint32)SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE)+readCost;
            moved=m_SA1.RunPairedBWMove(src,to,step,count,firstRead,(Uint32)m_nSA1LineClock,
                cost,sb.uBankCycle,fetchEvent|(2u<<17),readEvent);
            if (moved) {
                m_nSA1LineClock=(Int32)(firstRead+(moved-1u)*cost);
                m_Cpu.Cycles-=(Int32)(moved*cost);
                m_Cpu.uCpuCycleCount+=moved*7u;
                m_Cpu.uOpenBus=to[(Int32)(moved-1u)*step];
                RefreshSCPUIRQ();
#if SNDBG_LOG
                g_DbgChipReads[SNDBG_CHIP_SA1]+=moved;
                ++g_SA1BWMoveProfile.pairedMoves;
                g_SA1BWMoveProfile.pairedBytes+=moved;
                g_TmgCycSA1+=(Uint32)(ProfCtrGetCycle()-pairedStart);
#endif
            }
#if SNDBG_LOG
        }
#endif
        m_Cpu.bRunning = TRUE;
        while (moved < count && m_Cpu.Cycles > 0 && !m_Cpu.uSignal &&
               !m_bLineIRQReschedule && g_SNCPU_SA1BusEventCount <= SNCPU_SA1_BUS_EVENT_MAX - 4u) {
            const Uint32 start = (Uint32)SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
            const Uint32 event = g_SNCPU_SA1BusEventCount;
            const Uint32 readClock = start + readCost;
            const Uint32 operandEnd = start + 3u*fetchSpeed;
            if (operandEnd <= SNES_CYCLESPERLINE) {
                // The source read is the first synchronization after these
                // contiguous ROM fetches. Record their occupied span once.
                g_SNCPU_SA1BusEventInfo[event] = fetchEvent | (2u << 17) | operandEnd;
                g_SNCPU_SA1BusEventInfo[event+1] = readEvent | (readClock & 0xffffu);
                g_SNCPU_SA1BusEventCount = event + 2u;
            } else {
                // At a clipped scanline boundary the scheduler can observe
                // only a prefix of the fetches, so keep them separate.
                g_SNCPU_SA1BusEventInfo[event] = fetchEvent | ((start + fetchSpeed) & 0xffffu);
                g_SNCPU_SA1BusEventInfo[event+1] = fetchEvent | ((start + 2u*fetchSpeed) & 0xffffu);
                g_SNCPU_SA1BusEventInfo[event+2] = fetchEvent | (operandEnd & 0xffffu);
                g_SNCPU_SA1BusEventInfo[event+3] = readEvent | (readClock & 0xffffu);
                g_SNCPU_SA1BusEventCount = event + 4u;
            }
            m_Cpu.Cycles -= (Int32)readCost;
            m_Cpu.uCpuCycleCount += 4u;
            m_Cpu.uOpenBus = code[2];
            const Int32 offset = (Int32)moved * step;
#if SNDBG_LOG
            const Uint8 before = sample ? peekBW(src + offset) : 0;
            const Uint32 sa1PC = sample ? m_SA1.GetCpu()->Regs.rPC : 0;
#endif
            const Uint8 value = ReadSA1BWRAM(&m_Cpu, src + offset);
#if SNDBG_LOG
            if (sample && m_SA1.IsCC1Active()) {
                ++g_SA1BWMoveProfile.cc1Changes;
                sample = false;
            }
            if (sample) {
                const bool differs = entryValues[moved] != value;
                changed |= differs;
                ++g_SA1BWMoveProfile.bytes;
                g_SA1BWMoveProfile.entryChanges += differs;
                g_SA1BWMoveProfile.stepChanges += before != value;
                g_SA1BWMoveProfile.samePC += sa1PC == m_SA1.GetCpu()->Regs.rPC;
                g_SA1BWMoveProfile.stopOrWait += !m_SA1.GetState()->Running ||
                    (m_SA1.GetCpu()->uSignal & (SNCPU_SIGNAL_STP | SNCPU_SIGNAL_WAI));
            }
#endif
            to[offset] = value;
            m_Cpu.uOpenBus = value;
            m_Cpu.Cycles -= (Int32)writeCost;
            m_Cpu.uCpuCycleCount += 3u;
            ++moved;
        }
        m_Cpu.bRunning = FALSE;
        m_Cpu.Cycles += m_Cpu.nAbortCycles;
        m_Cpu.nAbortCycles = 0;
        const Int32 delta = (Int32)moved * step;
        m_Cpu.Regs.rX.w = (Uint16)(m_Cpu.Regs.rX.w + delta);
        m_Cpu.Regs.rY.w = (Uint16)(m_Cpu.Regs.rY.w + delta);
        m_Cpu.Regs.rA.w = (Uint16)(m_Cpu.Regs.rA.w - moved);
        m_Cpu.Regs.rPC = pc + (moved == remain ? 3u : 0u);
#if SNDBG_LOG
        g_CPUBlockMoveBytes += moved;
        g_SA1BWMoveProfile.movesWithChanges += changed;
#endif
        return TRUE;
    }
#else
    if (m_bSA1) return FALSE;
#endif

    const Uint8 *from = sb.pMem + src;
    const Uint8 *sourceStart = forward ? from : from - (count - 1);
    const uintptr_t sourceOffset = (uintptr_t)sourceStart - ram;
    if (sourceOffset > sizeof(m_Ram) - count)
    {
        if (sb.bRAM || !m_pRom || count > m_pRom->GetBytes() ||
            (uintptr_t)sourceStart - (uintptr_t)m_pRom->GetData() > m_pRom->GetBytes() - count)
            return FALSE;
    }
    const uintptr_t sp = (uintptr_t)sourceStart, dp = (uintptr_t)destStart;
    Uint8 last;
    if (sp + count <= dp || dp + count <= sp)
    {
        // Unaliased copies can use the EE libc's wide copy; the last
        // destination byte is the same value as the final bus write.
        memcpy(destStart, sourceStart, count);
        last = forward ? destStart[count - 1] : destStart[0];
    }
    else
    {
        // Hardware overlap is NOT memmove: a later source read can observe
        // an earlier write. Preserve direction and byte order.
        const Int32 step = forward ? 1 : -1;
        last = 0;
        for (Uint32 i = 0; i < count; ++i)
        {
            const Int32 offset = (Int32)i * step;
            last = from[offset];
            to[offset] = last;
        }
    }
    const Int32 delta = forward ? (Int32)count : -(Int32)count;
    m_Cpu.Regs.rX.w = (Uint16)(m_Cpu.Regs.rX.w + delta);
    m_Cpu.Regs.rY.w = (Uint16)(m_Cpu.Regs.rY.w + delta);
    m_Cpu.Regs.rA.w = (Uint16)(m_Cpu.Regs.rA.w - count);
    m_Cpu.Regs.rDB = (Uint32)code[1] << 16;
    m_Cpu.Regs.rPC = pc + (count == remain ? 3u : 0u);
    m_Cpu.uOpenBus = last;
    SNCPUConsumeCycles(&m_Cpu, (Int32)(count * cost));
    m_Cpu.uCpuCycleCount += count * 7u;
#if SNDBG_LOG
    g_CPUBlockMoveBytes += count;
#endif
#if SNESTICLE_ROMLAB
    g_RomLabBlockMoveBytes += count;
    for (Uint32 i = 0; i < count; ++i)
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc, code[0]);
#endif
    return TRUE;
}

// The port may change on ANY SPC instruction: do not fold time or cache
// its value. Fuse just the CPU's CMP abs/BEQ or BNE dispatch, preserving
// every original port read and SPC synchronization timestamp.
Bool SnesSystem::TryExecuteAPUPoll(Uint32 pc, const SNCpuBankT &bank)
{
    if (!m_Cpu.Regs.rE && !(m_Cpu.Regs.rP & SNCPU_FLAG_M)) return FALSE;
    const Uint8 *code = bank.pMem + pc;
    Uint32 phase = (*code == 0xcd) ? 0u : 3u;
    if ((pc & SNCPU_BANK_MASK) < phase ||
        (pc & SNCPU_BANK_MASK) - phase > SNCPU_BANK_SIZE - 5 ||
        (pc & 0xffffu) < phase || (pc & 0xffffu) - phase > 0xfffau)
        return FALSE;
    pc -= phase; code -= phase;
    if (code[0] != 0xcd || (code[3] != 0xd0 && code[3] != 0xf0) || code[4] != 0xfb)
        return FALSE;
    const Uint32 addr = m_Cpu.Regs.rDB | code[1] | ((Uint32)code[2] << 8);
    if (addr > 0xffffffu || (addr & 0x40ffc0u) != 0x002140u)
        return FALSE;
    const SNCpuBankT &io = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    if (io.pMem || io.pReadTrapFunc != Read2000) return FALSE;
    const Int32 clock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
    if (clock < 0 || clock + m_Cpu.Cycles > SNES_CYCLESPERLINE) return FALSE;
    const bool wantZero = code[3] == 0xf0;
    const Int32 readCost = 3 * bank.uBankCycle + io.uBankCycle;
    const Int32 branchCost = 2 * bank.uBankCycle;
    const Uint32 internal = 1u + (m_Cpu.Regs.rE && ((pc ^ (pc + 5u)) & 0xff00u));
    // No architectural state change is hidden from the SPC: SyncSPC uses
    // the master counter at the data read, and the final read drives the bus.
#if SNDBG_LOG
    Uint32 reads = 0;
#endif
    while (m_Cpu.Cycles > 0 && !m_Cpu.uSignal)
    {
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc + phase, code[phase]);
#endif
        if (phase == 0)
        {
            SNCPUConsumeCycles(&m_Cpu, readCost);
            m_Cpu.uCpuCycleCount += 4;
            m_Cpu.uOpenBus = code[2];
            SyncSPC();
            const Uint8 value = m_SpcIO.m_Regs.apu_r[addr & 3];
            const Uint8 a = m_Cpu.Regs.rA.b.l, result = (Uint8)(a - value);
            m_Cpu.uOpenBus = value;
            m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~(SNCPU_FLAG_N | SNCPU_FLAG_Z | SNCPU_FLAG_C)) |
                            (result & SNCPU_FLAG_N) | (result ? 0 : SNCPU_FLAG_Z) |
                            (a >= value ? SNCPU_FLAG_C : 0);
            phase = 3;
#if SNDBG_LOG
            ++reads;
#endif
#if SNESTICLE_ROMLAB
            ++g_RomLabAPUPollReads;
#endif
        }
        else
        {
            const bool taken = ((m_Cpu.Regs.rP & SNCPU_FLAG_Z) != 0) == wantZero;
            SNCPUConsumeCycles(&m_Cpu, branchCost + (taken ? (Int32)internal * SNCPU_CYCLE_FAST : 0));
            m_Cpu.uCpuCycleCount += 2u + (taken ? internal : 0u);
            m_Cpu.uOpenBus = code[4];
            phase = taken ? 0 : 5;
            if (!taken) break;
        }
    }
    m_Cpu.Regs.rPC = pc + phase;
#if SNDBG_LOG
    g_CPUAPUPollReads += reads;
#endif
    return TRUE;
}

// A ROM BIT abs / BEQ or BNE back to BIT can
// wait on a stable WRAM flag until the next scheduled hardware event.
// No I/O, SRAM, shared coprocessor RAM, or writable instruction stream.
Bool SnesSystem::TryFastForwardWRAMPoll()
{
#if SNES_DEBUG
    return FALSE;
#endif
#if SNESTICLE_ROMLAB
    if (!g_RomLabWRAMPollFastPath) return FALSE;
#endif
    if (m_Cpu.uIrqPending || m_Cpu.uNmiDmaDelay || m_Cpu.nAbortCycles ||
        m_bLineIRQReschedule)
        return FALSE;

    Uint32 pc = m_Cpu.Regs.rPC;
    if (pc > 0xFFFFFFu) return FALSE;
    const SNCpuBankT &bank = m_Cpu.Bank[pc >> SNCPU_BANK_SHIFT];
    if (!bank.pMem || bank.bRAM) return FALSE;
    const Uint8 *code = bank.pMem + pc;
    const Uint32 offset = pc & SNCPU_BANK_MASK;
    const Bool branchPhase = (*code == 0xD0 || *code == 0xF0);
    if (*code == 0x54 || *code == 0x44)
        return TryExecuteBlockMove(pc, bank);
    if (*code == 0xcd || (branchPhase && offset >= 3u && code[-3] == 0xcd))
        return TryExecuteAPUPoll(pc, bank);
    // Preserve the original BIT path; other read-only waits use the load
    // decoder for ordinary carts as well as an idle SuperFX cartridge.
    if (m_bSuperFX || (*code != 0x2C &&
        !(branchPhase && offset >= 3u && code[-3] == 0x2C)))
        return TryFastForwardLoadPoll(pc, bank);
    if (branchPhase)
    {
        if (offset < 3u || offset > SNCPU_BANK_SIZE - 2u) return FALSE;
        pc -= 3;
        code -= 3;
    }
    else if (*code != 0x2C || offset > SNCPU_BANK_SIZE - 5u)
        return FALSE;

    if (code[0] != 0x2C || (code[3] != 0xD0 && code[3] != 0xF0) ||
        code[4] != 0xFB || (pc & 0xFFFFu) > 0xFFFAu)
        return FALSE;

    // Both bytes of 16-bit BIT must be in directly mapped, private WRAM.
    const Uint32 addr = m_Cpu.Regs.rDB | code[1] | ((Uint32)code[2] << 8);
    if (addr > 0xFFFFFFu) return FALSE;
    const Bool wide = !(m_Cpu.Regs.rP & SNCPU_FLAG_M) && !m_Cpu.Regs.rE;
    if (wide && (addr & SNCPU_BANK_MASK) == SNCPU_BANK_MASK)
        return FALSE;
    const SNCpuBankT &data = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    if (!data.pMem || !data.bRAM) return FALSE;
    const uintptr_t physical = (uintptr_t)data.pMem + addr;
    const uintptr_t start = (uintptr_t)m_Ram;
    if (physical < start || physical - start >= sizeof(m_Ram) - (wide ? 1u : 0u))
        return FALSE;

    const Int32 clock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
    if (clock < 0 || clock + m_Cpu.Cycles > SNES_CYCLESPERLINE)
        return FALSE;

    // Both interpreters charge five ROM fetches, one or two WRAM
    // reads, and one internal taken-branch cycle (two on an E-mode
    // 256-byte page crossing). No bus trap or coprocessor can intervene.
    Uint32 value = data.pMem[addr];
    if (wide) value |= (Uint32)data.pMem[addr + 1u] << 8;
    const Uint32 accumulator = wide ? m_Cpu.Regs.rA.w : (Uint8)m_Cpu.Regs.rA.w;
    const Bool wantZero = code[3] == 0xF0;
    if (((value & accumulator) == 0) != (wantZero != 0) ||
        (branchPhase && ((m_Cpu.Regs.rP & SNCPU_FLAG_Z) != 0) != (wantZero != 0)))
        return FALSE;
    const Uint32 internal = 1u + (m_Cpu.Regs.rE && ((pc ^ (pc + 5u)) & 0xFF00u) ? 1u : 0u);
    const Uint32 reads = wide ? 2u : 1u;
    const Int32 cost = 5u * bank.uBankCycle + reads * data.uBankCycle +
                       internal * SNCPU_CYCLE_FAST;
    const Uint32 machineCost = 5u + reads + internal;
    // Leave a complete real iteration so registers, flags and open bus
    // are materialized by the actual backend before ANY hardware event.
    // In branch phase the repeating pair is branch then BIT.
    const Int32 repeat = (m_Cpu.Cycles - 1) / cost - 1;
    if (repeat <= 0) return FALSE;
    SNCPUConsumeCycles(&m_Cpu, repeat * cost);
    m_Cpu.uCpuCycleCount += (Uint32)repeat * machineCost;
#if SNESTICLE_ROMLAB
    g_RomLabWRAMPollSkipped += (Uint32)repeat;
    for (Int32 i = 0; i < repeat; ++i)
    {
        if (branchPhase) SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc + 3u, code[3]);
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc, 0x2C);
        if (!branchPhase) SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc + 3u, code[3]);
    }
#endif
#if SNDBG_LOG
    g_WRAMPollSkipped += (Uint32)repeat;
#endif
    return TRUE;
}

// Only enter from a signal-free ordinary/idle-GSU slice. Decode live ROM
// instructions, not title or PC signatures. A private WRAM flag cannot
// change until the next scheduler event. HVBJOY's VBlank bit is constant
// over the scanline; only skip sign tests when auto joypad is quiescent.
Bool SnesSystem::TryFastForwardLoadPoll(Uint32 pc, const SNCpuBankT &bank)
{
    const bool wide = !m_Cpu.Regs.rE && !(m_Cpu.Regs.rP & SNCPU_FLAG_M);
    const Uint8 *code = bank.pMem + pc;
    const Uint32 offset = pc & SNCPU_BANK_MASK;
    Uint32 phase = 0;
    switch (code[0])
    {
    case 0xa5: // LDA direct
    case 0xad: // LDA absolute
        break;
    case 0xc9: // CMP immediate after the load
        if (wide) return FALSE;
        phase = 3;
        break;
    case 0x10: // BPL
    case 0x30: // BMI
    case 0xd0: // BNE
    case 0xf0: // BEQ
        if (offset == SNCPU_BANK_MASK) return FALSE;
        switch (code[1])
        {
        case 0xfc: phase = 2; break;
        case 0xfb: phase = 3; break;
        case 0xf9: phase = 5; break;
        default: return FALSE;
        }
        break;
    default: return FALSE;
    }
    if (offset < phase) return FALSE;
    pc -= phase;
    code -= phase;
    const Uint32 available = SNCPU_BANK_SIZE - (pc & SNCPU_BANK_MASK);
    const bool direct = code[0] == 0xa5;
    if ((!direct && code[0] != 0xad) || (direct && (m_Cpu.Regs.rDP & 0xff)))
        return FALSE;
    const Uint32 loadBytes = direct ? 2 : 3;
    if (available < loadBytes + 2) return FALSE;
    const bool compare = !direct && !wide && code[loadBytes] == 0xc9;
    const Uint32 branch = loadBytes + (compare ? 2 : 0);
    const Uint32 width = branch + 2;
    if (available < width || (pc & 0xffffu) > 0xffffu - width ||
        (phase && phase != branch && !(compare && phase == loadBytes)) ||
        (Int8)code[branch + 1] != -(Int32)width)
        return FALSE;
    const Uint8 op = code[branch];
    const bool sign = op == 0x10 || op == 0x30;
    if ((!sign && op != 0xd0 && op != 0xf0) || (compare && sign))
        return FALSE;

    const Uint32 addr = direct ? (Uint16)(m_Cpu.Regs.rDP + code[1])
        : m_Cpu.Regs.rDB | code[1] | ((Uint32)code[2] << 8);
    if (addr > 0xffffffu || (wide && (addr & SNCPU_BANK_MASK) == SNCPU_BANK_MASK))
        return FALSE;
    const SNCpuBankT &data = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    const Uint32 reads = wide ? 2u : 1u;
    Uint32 value;
    bool vblankPoll = false;
    if (data.pMem && data.bRAM &&
        (uintptr_t)data.pMem + addr - (uintptr_t)m_Ram < sizeof(m_Ram) - (reads - 1u))
    {
        value = data.pMem[addr];
        if (wide) value |= (Uint32)data.pMem[addr + 1u] << 8;
    }
    else if (!wide && !direct && sign && !compare && (addr & 0x40ffffu) == 0x004212u &&
             !data.pMem && data.pReadTrapFunc == Read4000 &&
             m_IO.IsAutoJoypadSettled() && m_IO.m_Regs.joydata == 0)
    {
        // No side effects from ProcessAutoJoypad in this settled state.
        // HBlank/open-bus bits may change, but BPL/BMI use only bit 7.
        // The final actual read restores the complete A/open-bus value.
        vblankPoll = true;
        value = m_uLine >= m_PPU.GetFrameVisibleLines() + 1u ? 0x80u : 0u;
    }
    else return FALSE;
    const Uint8 flag = sign ? SNCPU_FLAG_N : SNCPU_FLAG_Z;
    const bool wantFlag = op == 0x30 || op == 0xf0;
    const bool flagValue = sign ? (value & (wide ? 0x8000u : 0x80u)) != 0
                               : value == (compare ? code[loadBytes + 1] : 0u);
    if (flagValue != wantFlag ||
        (phase == branch && ((m_Cpu.Regs.rP & flag) != 0) != wantFlag) ||
        (compare && phase == loadBytes && m_Cpu.Regs.rA.b.l != value))
        return FALSE;

    const Int32 clock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
    if (clock < 0 || clock + m_Cpu.Cycles > SNES_CYCLESPERLINE)
        return FALSE;
    const Uint32 internal = 1u + (m_Cpu.Regs.rE && ((pc ^ (pc + width)) & 0xff00u));
    const Int32 loadCost = loadBytes * bank.uBankCycle + reads * data.uBankCycle;
    const Int32 cmpCost = 2 * bank.uBankCycle;
    const Int32 branchCost = cmpCost + internal * SNCPU_CYCLE_FAST;
    const Int32 cost = loadCost + (compare ? cmpCost : 0) + branchCost;
    // Retire complete iterations AND the final partial iteration. The
    // interpreter starts another instruction whenever the budget is positive;
    // it can end slightly past the event, but never starts another one then.
    // For WRAM there are no bus side effects. For settled HVBJOY the final
    // read's H clock determines HBlank and the high operand byte drives the
    // open-bus bits. The VBlank predicate is constant throughout this slice.
    const Int32 repeat = (m_Cpu.Cycles - 1) / cost;
    if (repeat <= 0) return FALSE;
    auto loadValue = [&](Int32 endClock) -> Uint32 {
        if (!vblankPoll) return value;
        return value | (code[2] & 0x3e) |
               ((endClock < 4 || endClock > 1096) ? 0x40u : 0u);
    };
    auto setNZ = [&](Uint32 v) {
        m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~(SNCPU_FLAG_N | SNCPU_FLAG_Z)) |
                        ((v & (wide ? 0x8000u : 0x80u)) ? SNCPU_FLAG_N : 0) |
                        (v ? 0 : SNCPU_FLAG_Z);
    };
    auto load = [&](Uint32 v) {
        if (wide) m_Cpu.Regs.rA.w = (Uint16)v;
        else m_Cpu.Regs.rA.b.l = (Uint8)v;
        setNZ(v);
        m_Cpu.uOpenBus = (Uint8)(wide ? v >> 8 : v);
    };
    auto cmp = [&]() {
        const Uint8 a = m_Cpu.Regs.rA.b.l, operand = code[loadBytes + 1];
        setNZ((Uint8)(a - operand));
        m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~SNCPU_FLAG_C) |
                       (a >= operand ? SNCPU_FLAG_C : 0);
        m_Cpu.uOpenBus = operand;
    };

    SNCPUConsumeCycles(&m_Cpu, repeat * cost);
    m_Cpu.uCpuCycleCount += (Uint32)repeat * (width + reads + internal);
    // Last LDA in the rotated loop: if the entry is at LDA, the branch
    // follows the read; if at CMP, LDA is last; otherwise only CMP follows.
    const Int32 endClock = clock + repeat * cost;
    const Int32 afterLoad = phase == 0 ? branchCost + (compare ? cmpCost : 0) :
                            phase == branch && compare ? cmpCost : 0;
    load(loadValue(endClock - afterLoad));
    if (compare && phase != loadBytes) cmp();
    if (phase == 0) m_Cpu.uOpenBus = code[branch + 1];

#if SNESTICLE_ROMLAB
    g_RomLabWRAMPollSkipped += (Uint32)repeat;
    for (Int32 i = 0; i < repeat; ++i)
    {
        Uint32 at = phase;
        do
        {
            SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc + at, code[at]);
            at = at == branch ? 0 : at == 0 ? loadBytes : branch;
        } while (at != phase);
    }
#endif
#if SNDBG_LOG
    if (vblankPoll) g_HVBJOYPollSkipped += (Uint32)repeat;
    else g_WRAMPollSkipped += (Uint32)repeat;
#endif
    // At most one iteration remains (possibly ending halfway through it).
    // The admitted branch is known taken, even for the initial branch phase.
    while (m_Cpu.Cycles > 0)
    {
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, pc + phase, code[phase]);
#endif
        if (phase == 0)
        {
            SNCPUConsumeCycles(&m_Cpu, loadCost);
            m_Cpu.uCpuCycleCount += loadBytes + reads;
            load(loadValue(SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE)));
            phase = loadBytes;
        }
        else if (phase == branch)
        {
            SNCPUConsumeCycles(&m_Cpu, branchCost);
            m_Cpu.uCpuCycleCount += 2u + internal;
            m_Cpu.uOpenBus = code[branch + 1];
            phase = 0;
        }
        else
        {
            SNCPUConsumeCycles(&m_Cpu, cmpCost);
            m_Cpu.uCpuCycleCount += 2;
            cmp();
            phase = branch;
        }
    }
    m_Cpu.Regs.rPC = pc + phase;
    return TRUE;
}

// Star Fox's WRAM loop waits on GO: AD 30 30 29 20 D0 F9.
// Execute only this exact 8-bit native-mode sequence. Every bus read,
// clock, opcode boundary and IRQ check remains present; no time skipping.
#ifndef SNGSU_IRQ_MASKED_QUANTUM
#define SNGSU_IRQ_MASKED_QUANTUM 1024
#endif

#ifndef SNGSU_BIT_POLL
#define SNGSU_BIT_POLL 1
#endif

// Live 16-bit GO wait: LDA #$0020 [optional TAY] / BIT $3030 / BNE -5.
// Only batch while the GSU IRQ is masked and no CPU event is pending.
// End on a complete BIT within the timed slice; the scalar path owns
// partial tails, IRQ-enabled jobs, and any unproven memory mapping.
Bool SnesSystem::TryExecuteGSUBitPoll()
{
#if SNES_DEBUG || !SNGSU_BIT_POLL
    return FALSE;
#else
    const Uint32 pc = m_Cpu.Regs.rPC;
    if (pc > 0xffffffu || m_Cpu.uSignal || m_Cpu.Regs.rE ||
        (m_Cpu.Regs.rP & SNCPU_FLAG_M) || !(m_GSU.GetConfig() & 0x80) ||
        m_GSU.IrqPending() || (m_IO.m_Regs.timeup & 0x80) ||
        m_Cpu.uIrqPending || m_Cpu.uNmiDmaDelay || m_bLineIRQReschedule ||
        ((m_Cpu.Regs.rP & SNCPU_FLAG_X) &&
         ((m_Cpu.Regs.rX.w | m_Cpu.Regs.rY.w) & 0xff00)))
        return FALSE;
    const SNCpuBankT &bank = m_Cpu.Bank[pc >> SNCPU_BANK_SHIFT];
    // Only immutable mapped ROM or ordinary WRAM, never Game Pak RAM.
    if (!bank.pMem || (bank.bRAM &&
        (((pc & 0xfe0000u) != 0x7e0000u && (pc & 0x40e000u) != 0) ||
         bank.uBankCycle != SNCPU_CYCLE_SLOW)))
        return FALSE;
    const Uint8 *code = bank.pMem + pc;
    const Uint32 pageOffset = pc & SNCPU_BANK_MASK;
    Uint32 phase;
    switch (*code) {
    case 0xa9: phase=0; break;
    case 0x2c: phase=3; break;
    case 0xd0: phase=6; break;
    default: return FALSE;
    }
    if (pageOffset < phase || pageOffset-phase > SNCPU_BANK_SIZE-8 ||
        (pc & 0xffffu) < phase || (pc & 0xffffu)-phase > 0xfff8u)
        return FALSE;
    Uint32 base=pc-phase;
    if ((base & 0xffu)>0xf8u) return FALSE;
    static const Uint8 pattern[]={0xa9,0x20,0,0x2c,0x30,0x30,0xd0,0xfb};
    static const Uint8 patternTay[]={0xa9,0x20,0,0xa8,0x2c,0x30,0x30,0xd0,0xfb};
    const Uint8 *p=code-phase;
    Uint32 bitOffset=3,bneOffset=6;
    const Uint8 *pat=pattern;
    if (memcmp(p,pattern,sizeof(pattern))) {
        if (!phase || pageOffset<phase+1 || (pc&0xffffu)<phase+1 ||
            ((base-1)&0xffu)>0xf7u || memcmp(p-1,patternTay,sizeof(patternTay)))
            return FALSE;
        --base;bitOffset=4;bneOffset=7;pat=patternTay;
    }
    const Uint32 addr=m_Cpu.Regs.rDB|0x3030;
    if (addr>0xffffffu || (addr&0x40ffffu)!=0x003030u) return FALSE;
    const SNCpuBankT &io=m_Cpu.Bank[addr>>SNCPU_BANK_SHIFT];
    if (io.pMem || (io.pReadTrapFunc!=Read2000 && io.pReadTrapFunc!=ReadGSU))
        return FALSE;
    if ((phase && m_Cpu.Regs.rA.w!=0x0020) ||
        (phase==6 && (m_Cpu.Regs.rP&SNCPU_FLAG_Z))) return FALSE;
    (void)pat;
    const Int32 c=bank.uBankCycle;
    const Int32 ldaCycles=3*c,bitCycles=3*c+2*(Int32)io.uBankCycle;
    const Int32 branchCycles=2*c+SNCPU_CYCLE_FAST;
    const Int32 first=phase==0?0:phase==3?1:2;
    const auto opCost=[&](Int32 op) {return op==0?ldaCycles:(op&1)?bitCycles:branchCycles;};
    const Int32 clock=SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE);
    const Int32 debt=clock-m_nGSULineClock;
    if (debt<0) return FALSE;
    Int32 available=m_nGSULineLimit-clock;
    if (available>m_Cpu.Cycles) available=m_Cpu.Cycles;
    Int32 ops=0,elapsed=0,bitOps=0,bitElapsed=0;
    while (elapsed+opCost(first+ops)<=available) {
        elapsed+=opCost(first+ops);
        ++ops;
        if ((first+ops-1)&1) {bitOps=ops;bitElapsed=elapsed;}
    }
    if (bitOps<2) return FALSE;
    Bool observedGo=TRUE;
#if SNDBG_LOG
    const Uint32 start=ProfCtrGetCycle();
    const Int32 sampleGroup=SampleGSUSlice(m_GSU);
    const Uint32 sampleBefore=sampleGroup>=0?m_GSU.WindowInstructions():0;
#endif
    const Int32 consumed=m_GSU.RunBitPollSpan(bitOps,first,ldaCycles,bitCycles,
        branchCycles,(Int32)io.uBankCycle,bitElapsed,&observedGo,debt,
        m_nGSULineLimit-m_nGSULineClock);
#if SNDBG_LOG
    const Uint32 ticks=ProfCtrGetCycle()-start;
    g_TmgCycGSU+=ticks;++g_DbgGSUBatchCalls;g_DbgGSUBatchTicks+=ticks;
    if (sampleGroup>=0) {
        g_GSUSliceSampleTicks[sampleGroup]+=ticks;
        g_GSUSliceSampleInstructions[sampleGroup]+=
            (Uint32)(m_GSU.WindowInstructions()-sampleBefore);
    }
#endif
    Int32 doneElapsed=0,doneOps=0;
    while (doneElapsed<consumed) {
        const Int32 op=first+doneOps++;
        doneElapsed+=opCost(op);
        m_Cpu.uCpuCycleCount+=op==0?3u:(op&1)?5u:3u;
#if SNESTICLE_ROMLAB
        const Uint32 at=op==0?0u:(op&1)?bitOffset:bneOffset;
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu,base+at,pat[at]);
#endif
#if SNDBG_LOG
        if (op&1) g_DbgChipReads[SNDBG_CHIP_GSU]+=2;
#endif
    }
    m_Cpu.Cycles-=consumed;
    m_nGSULineClock=clock+consumed;
    const Uint8 high=m_GSU.ReadReg(0x3031);
    m_Cpu.Regs.rA.w=0x0020;
    m_Cpu.Regs.rP=(m_Cpu.Regs.rP&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|
        (high&SNCPU_FLAG_N)|((high&0x40)?SNCPU_FLAG_V:0)|(observedGo?0:SNCPU_FLAG_Z);
    m_Cpu.uOpenBus=high;
    m_Cpu.Regs.rPC=base+bneOffset;
#if SNDBG_LOG
    g_GSUPollOps+=(Uint32)doneOps;
    g_GSUPollBatchedOps+=(Uint32)doneOps;
    if (!m_GSU.IsRunning()) TraceGSUJob("stop");
#endif
    if (m_GSU.IrqPending()) RefreshSCPUIRQ();
    return TRUE;
#endif
}

Bool SnesSystem::TryExecuteGSUPoll()
{
#if SNES_DEBUG
    return FALSE;
#endif
    const Uint32 pc = m_Cpu.Regs.rPC;
    if ((pc & 0xFE0000u) != 0x7E0000u || pc > 0xFFFFFFu)
        return FALSE;
    const Uint32 pageOffset = pc & SNCPU_BANK_MASK;
    const SNCpuBankT &bank = m_Cpu.Bank[pc >> SNCPU_BANK_SHIFT];
    if (!bank.pMem || !bank.bRAM || bank.uBankCycle != SNCPU_CYCLE_SLOW)
        return FALSE;
    const Uint8 *code = bank.pMem + pc;
    Uint32 phase;
    switch (*code) {
    case 0xAD: phase = 0; break;
    case 0x29: phase = 3; break;
    case 0xD0: phase = 5; break;
    default: return FALSE;
    }
    if (m_Cpu.Regs.rE || !(m_Cpu.Regs.rP & SNCPU_FLAG_M) ||
        m_Cpu.uIrqPending || m_Cpu.uNmiDmaDelay || m_bLineIRQReschedule ||
        ((m_Cpu.Regs.rP & SNCPU_FLAG_X) &&
         ((m_Cpu.Regs.rX.w | m_Cpu.Regs.rY.w) & 0xFF00)))
        return FALSE;
    if (pageOffset < phase || pageOffset - phase > SNCPU_BANK_SIZE - 7 ||
        (pc & 0xFFFFu) < phase || (pc & 0xFFFFu) - phase > 0xFFF8u)
        return FALSE;
    const Uint32 base = pc - phase;
#if SNESTICLE_ROMLAB
    static const Uint8 pattern[] = {0xAD, 0x30, 0x30, 0x29, 0x20, 0xD0, 0xF9};
#endif
    // Two overlapping, bounded four-byte loads verify the seven bytes.
    // memcpy avoids unaligned C++ access and aliasing UB; GCC emits
    // unaligned loads on little-endian targets. WRAM is on the same page.
    const Uint8 *p = code - phase;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    Uint32 lo, hi;
    memcpy(&lo, p, sizeof(lo));
    memcpy(&hi, p + 3, sizeof(hi));
    if (lo != 0x293030ADu || hi != 0xF9D02029u) return FALSE;
#else
    if (p[0] != 0xAD || p[1] != 0x30 || p[2] != 0x30 || p[3] != 0x29 ||
        p[4] != 0x20 || p[5] != 0xD0 || p[6] != 0xF9)
        return FALSE;
#endif
    const Uint32 addr = m_Cpu.Regs.rDB | 0x3030;
    if (addr > 0xFFFFFFu || (addr & 0x40FFFFu) != 0x003030u)
        return FALSE;
    const SNCpuBankT &io = m_Cpu.Bank[addr >> SNCPU_BANK_SHIFT];
    if (io.pMem || (io.pReadTrapFunc != Read2000 && io.pReadTrapFunc != ReadGSU))
        return FALSE;

    // A complete waiting iteration cannot expose an intermediate SFR
    // value: AND keeps only GO and BNE returns to the load. Batch opcode
    // spans only if no other IRQ/event can become visible in this
    // scheduler slice. The GSU returns at the exact STOP opcode boundary.
    const Int32 loadCycles = 3 * SNCPU_CYCLE_SLOW + io.uBankCycle;
    const Int32 aluCycles = 2 * SNCPU_CYCLE_SLOW;
    const Int32 branchCycles = aluCycles + SNCPU_CYCLE_FAST;
    const Int32 period = loadCycles + aluCycles + branchCycles;
    // Preserve the slow interpreter's trap ABI and abort behavior.
    // Unlike a generic CPU batch, no opcode in this loop can write memory
    // or change the data bank, interrupt mask, or accumulator width.
    while (m_Cpu.Cycles > 0 && !m_Cpu.uSignal && m_GSU.IsRunning() &&
           !m_bLineIRQReschedule)
    {
        // A partial iteration can be batched only if its surviving A/Z
        // state really implies a taken wait branch (arbitrary entry at
        // AND/BNE is legal). At LDA the first sample determines GO.
        if (phase == 0 || (phase == 3 ? (m_Cpu.Regs.rA.b.l & 0x20) :
                                      !(m_Cpu.Regs.rP & SNCPU_FLAG_Z)))
        {
            const Int32 clock = SNCPUGetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
            Int32 available = m_nGSULineLimit - clock;
            if (available > m_Cpu.Cycles) available = m_Cpu.Cycles;
            if (clock == m_nGSULineClock && available >= aluCycles &&
                !m_GSU.IrqPending() && !(m_IO.m_Regs.timeup & 0x80))
            {
                const Int32 first = phase == 0 ? 0 : phase == 3 ? 1 : 2;
                const Int32 prefix = first == 0 ? 0 : first == 1 ? loadCycles : loadCycles + aluCycles;
                const Int32 span = available + prefix;
                const Int32 loops = period == 68 ? span / 68 :
                                    period == 70 ? span / 70 : span / period;
                const Int32 rest = span - loops * period;
                const Int32 tailMax = rest >= loadCycles + aluCycles ? 2 :
                                      rest >= loadCycles ? 1 : 0;
                const Int32 maxElapsed = loops * period + (tailMax == 2 ? loadCycles + aluCycles :
                                                           tailMax == 1 ? loadCycles : 0) - prefix;
                const Int32 count = loops * 3 + tailMax - first;
                // Leave a single small tail to the existing interpreter.
                // This avoids extra batch arithmetic when no call is saved.
                if (count >= 2)
                {
#if SNDBG_LOG
                    const Uint32 start = ProfCtrGetCycle();
                    const Int32 sampleGroup = SampleGSUSlice(m_GSU);
                    const Uint32 sampleBefore = sampleGroup >= 0 ? m_GSU.WindowInstructions() : 0;
#endif
                    const Int32 ops = m_GSU.RunGoPollSpan(count, first,
                                                         loadCycles, aluCycles, branchCycles,
                                                         maxElapsed);
#if SNDBG_LOG
                    const Uint32 ticks = ProfCtrGetCycle() - start;
                    g_TmgCycGSU += ticks;
                    ++g_DbgGSUBatchCalls;
                    g_DbgGSUBatchTicks += ticks;
                    if (sampleGroup >= 0) {
                        g_GSUSliceSampleTicks[sampleGroup] += ticks;
                        g_GSUSliceSampleInstructions[sampleGroup] += (Uint32)(m_GSU.WindowInstructions() - sampleBefore);
                    }
#endif
                    const Int32 end = first + ops;
                    // A running GSU consumes the requested span. Reuse the
                    // already calculated boundaries; invert only a short STOP.
                    const Bool complete = ops == count;
                    const Int32 full = complete ? loops : end / 3;
                    const Int32 tail = complete ? tailMax : end % 3;
                    const Int32 elapsed = complete ? maxElapsed :
                                          full * period + (tail ? loadCycles : 0) +
                                          (tail == 2 ? aluCycles : 0) - prefix;
                    const Int32 loads = full + (tail ? 1 : 0) - (first != 0);
                    const Int32 alus = full + (tail == 2 ? 1 : 0) - (first == 2);
                    m_Cpu.Cycles -= elapsed;
                    m_Cpu.uCpuCycleCount += 4 * loads + 2 * alus + 3 * full;
                    m_nGSULineClock += elapsed;
#if SNESTICLE_ROMLAB
                    for (Int32 i = first; i < end; ++i)
                    {
                        const Uint32 at = i % 3 == 0 ? 0 : i % 3 == 1 ? 3 : 5;
                        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, base + at, pattern[at]);
                    }
#endif
#if SNDBG_LOG
                    g_GSUPollOps += ops;
                    g_GSUPollBatchedOps += ops;
                    g_DbgChipReads[SNDBG_CHIP_GSU] += loads;
#endif
                    if (alus)
                    {
                        m_Cpu.Regs.rA.b.l = 0x20;
                        m_Cpu.Regs.rP &= ~(SNCPU_FLAG_N | SNCPU_FLAG_Z);
                    }
                    phase = tail == 1 ? 3 : tail == 2 ? 5 : 0;
                    m_Cpu.Regs.rPC = base + (tail == 2 ? 5 : 0);
                    if (!m_GSU.IsRunning())
                    {
#if SNDBG_LOG
                        TraceGSUJob("stop");
#endif
                        if (m_GSU.IrqPending()) RefreshSCPUIRQ();
                    }
                    if (tail == 1)
                    {
                        // A final LDA must expose the complete SFR, even
                        // when GO remains set and the slice ends here.
                        const Uint8 value = m_GSU.ReadStatusLow();
                        m_Cpu.Regs.rA.b.l = value;
                        m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~(SNCPU_FLAG_N | SNCPU_FLAG_Z)) |
                                        (value & SNCPU_FLAG_N) | (value ? 0 : SNCPU_FLAG_Z);
                        m_Cpu.uOpenBus = value;
                        m_Cpu.Regs.rPC = base + 3;
                    }
                    else
                        m_Cpu.uOpenBus = tail == 2 ? 0x20 : 0xF9;
                    if (!m_GSU.IsRunning()) return TRUE;
                    continue;
                }
            }
        }
        Uint8 value;
        const Bool readPhase = phase == 0;
#if SNESTICLE_ROMLAB
        SnesRomLabTraceCpuHandledOpcode(&m_Cpu, base + phase, pattern[phase]);
#endif
        if (phase == 0)
        {
            m_Cpu.Cycles -= loadCycles;
            m_Cpu.uCpuCycleCount += 4;
            m_Cpu.uOpenBus = 0x30;
            m_Cpu.nAbortCycles = 0;
            m_Cpu.bRunning = TRUE;
            // Admission proved this is the side-effect-free SFR low read.
            // Keep its bus timing and IRQ/abort ordering without decoding
            // the mapped page and MMIO register again.
#if SNDBG_LOG
            ++g_DbgChipReads[SNDBG_CHIP_GSU];
#endif
            SyncGSU();
            value = m_GSU.ReadStatusLow();
            RefreshSCPUIRQ();
            m_Cpu.uOpenBus = value;
            m_Cpu.bRunning = FALSE;
            m_Cpu.Cycles += m_Cpu.nAbortCycles;
            m_Cpu.nAbortCycles = 0;
            phase = 3;
        }
        else if (phase == 3)
        {
            m_Cpu.Cycles -= aluCycles;
            m_Cpu.uCpuCycleCount += 2;
            m_Cpu.uOpenBus = 0x20;
            value = m_Cpu.Regs.rA.b.l & 0x20;
            phase = 5;
        }
        else
        {
            const Bool taken = !(m_Cpu.Regs.rP & SNCPU_FLAG_Z);
            m_Cpu.Cycles -= taken ? branchCycles : aluCycles;
            m_Cpu.uCpuCycleCount += taken ? 3 : 2;
            m_Cpu.uOpenBus = 0xF9;
            phase = taken ? 0 : 7;
            m_Cpu.Regs.rPC = base + phase;
            SyncGSU();
#if SNDBG_LOG
            ++g_GSUPollOps;
#endif
            if (!taken) break;
            continue;
        }
        m_Cpu.Regs.rA.b.l = value;
        m_Cpu.Regs.rP = (m_Cpu.Regs.rP & ~(SNCPU_FLAG_N | SNCPU_FLAG_Z)) |
                        (value & SNCPU_FLAG_N) | (value ? 0 : SNCPU_FLAG_Z);
        m_Cpu.Regs.rPC = base + phase;
        // The SFR read trap synchronized at the last clock of LDA.
        // No additional clocks retire after that read.
        if (!readPhase) SyncGSU();
#if SNDBG_LOG
        ++g_GSUPollOps;
#endif
    }
    return TRUE;
}

void SnesSystem::ExecuteCPU(Int32 nCycles)
{
    // increment cycle counter
    SNCPUAddCycles( &m_Cpu, nCycles );

    while (m_Cpu.Cycles > 0)
    {
        /* Ordinary cartridges spend most raster slices with no pending
           signal. Keep the same execution budget and abort/reschedule check,
           but bypass the interrupt/DMA/SA-1 dispatch for that common case. */
        if (m_Cpu.uSignal == 0 && !m_bSA1)
        {
            assert(m_DMAC.GetMDMAEnable() == 0);
            // Keep instruction-boundary synchronization while GO is set.
            // The signal-free path does not need the IRQ/DMA/STP dispatch.
            if (m_bSuperFX && m_GSU.IsRunning())
            {
                // Reject the opposite IRQ/accumulator modes before a
                // function call. Unmasked jobs cannot enter BIT polling,
                // and the LDA/AND loop is only native 8-bit WRAM code.
                const Bool bitPoll = (m_GSU.GetConfig() & 0x80) &&
                    !(m_Cpu.Regs.rP & SNCPU_FLAG_M) && TryExecuteGSUBitPoll();
                if (!bitPoll && ((m_Cpu.Regs.rPC & 0xFE0000u) != 0x7E0000u ||
                    !(m_Cpu.Regs.rP & SNCPU_FLAG_M) || m_Cpu.Regs.rE ||
                    !TryExecuteGSUPoll()))
                {
#if SNGSU_IRQ_MASKED_QUANTUM > 1
                    Int32 quantum = 0;
                    if (!m_GSU.IrqPending() && m_Cpu.Cycles > 1 && !m_Cpu.uNmiDmaDelay)
                    {
                        if (m_GSU.GetConfig() & 0x80)
                            quantum = SNGSU_IRQ_MASKED_QUANTUM;
#if SNGSU_STOP_FREE_QUANTUM
                        else if (m_Cpu.Cycles >= 40 && m_GSU.MayHaveStopFreeLoop())
                        {
                            // Only coalesce CPU instructions when live
                            // GSU code proves STOP cannot start. A CPU
                            // opcode may overshoot the horizon; it is
                            // still the opcode whose end observes any IRQ.
                            const Int32 debt = SNCPUGetCounter(&m_Cpu,SNCPU_COUNTER_LINE)
                                             - m_nGSULineClock;
                            if (debt >= 0)
                            {
                                const Int32 safe = m_GSU.StopFreeClocks() - debt;
                                if (safe >= 40)
                                {
                                    quantum = safe < SNGSU_IRQ_MASKED_QUANTUM ?
                                        safe : SNGSU_IRQ_MASKED_QUANTUM;
#if SNDBG_LOG
                                    ++g_DbgGSUStopFreeRuns;
                                    g_DbgGSUStopFreeClocks += quantum < m_Cpu.Cycles ?
                                        quantum : m_Cpu.Cycles;
#endif
                                }
                            }
                        }
#endif
                    }
                    if (quantum > 1)
                    {
                        // Shared MMIO/RAM/ROM traps still catch up before
                        // the access. GSU writes abort a live proof.
                        if (quantum > m_Cpu.Cycles) quantum = m_Cpu.Cycles;
                        const Int32 delta = m_Cpu.Cycles - quantum;
                        m_Cpu.Cycles -= delta;
                        for (Uint32 n=0;n<4;++n) m_Cpu.Counter[n] -= delta;
                        SNCPUExecute(&m_Cpu);
                        m_Cpu.Cycles += delta;
                        for (Uint32 n=0;n<4;++n) m_Cpu.Counter[n] += delta;
                    }
                    else
#endif
                        SNCPUExecuteOne(&m_Cpu);
                    // No cross-line debt: retain the existing boundary
                    // synchronization and pending bus-event handling.
                    SyncGSU();
                }
            }
            else
            {
                if (m_Cpu.Cycles >= 160)
                    TryFastForwardWRAMPoll();
                if (m_Cpu.Cycles > 0 && !m_Cpu.uSignal)
                    SNCPUExecute(&m_Cpu);
            }
            if (m_bLineIRQActive && m_bLineIRQReschedule)
                break;
            continue;
        }

		/* STP ignores IRQ/NMI and remains halted until reset.  Consume the
		   scheduler budget so the PPU and APU keep advancing. */
		if ((m_Cpu.uSignal & SNCPU_SIGNAL_STP) &&
			!(m_Cpu.uSignal & SNCPU_SIGNAL_RESET))
		{
			m_Cpu.Cycles = 0;
			break;
		}

		/* WAI must remain asleep across scheduler slices.  The opcode core
		   zeroes the current slice when CB executes, but ExecuteCPU() adds a
		   fresh budget on the next raster slice.  Do not let that new budget
		   resume instruction execution until an IRQ/NMI (or reset) wakes the
		   5A22.  A pending DMA still has to run because it already owns the
		   bus before the CPU can return to the halted state. */
		if ((m_Cpu.uSignal & SNCPU_SIGNAL_WAI) &&
			!(m_Cpu.uSignal & (SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_NMIEDGE |
			                   SNCPU_SIGNAL_RESET | SNCPU_SIGNAL_DMA)))
		{
			m_Cpu.Cycles = 0;
			break;
		}

        // process signal
        if (m_Cpu.uSignal & (SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_NMIEDGE | SNCPU_SIGNAL_RESET | SNCPU_SIGNAL_DMA))
        {
            if (m_Cpu.uSignal & SNCPU_SIGNAL_DMA)
            {
                // sync up PPU before DMA (only necessary for read dmas?)
                SyncPPU();

                PROF_ENTER("ProcessMDMA");
#if SNDBG_LOG
				Uint32 _tMDMA = ProfCtrGetCycle();
				Uint32 _gsuBeforeMDMA = g_TmgCycGSU;
#endif
                // so, execute DMA for remainder of CPU time
                // this function automatically subtracts from the CPU cycle count as it transfers each byte
#if 1
                SNTARGET_BEGIN(_targetMDMA);
                m_DMAC.ProcessMDMA();
                SNTARGET_END(MDMA, _targetMDMA);
#else
                {
                    int n = m_Cpu.Cycles;
                    m_Cpu.Cycles = 100000;
                    m_DMAC.ProcessMDMA();
                    m_Cpu.Cycles += n - 100000;
                }
#endif
#if SNDBG_LOG
				g_TmgCycMDMA += ProfCtrGetCycle() - _tMDMA - (g_TmgCycGSU - _gsuBeforeMDMA);
#endif
                PROF_LEAVE("ProcessMDMA");

                // are all MDMAs complete?
                if (m_DMAC.GetMDMAEnable() == 0)
                {
                    // remove DMA signal
                    m_Cpu.uSignal &= ~SNCPU_SIGNAL_DMA;

                    // very interesting
                    #if SNES_DEBUG
                    if (m_Cpu.uSignal != 0)
                    {
                        // this means that a nmi occurred while we were in an dma
                        ConDebug("interesting");
                    }
                    #endif
                }

                // continue...dont allow CPU to run unless it has cycle time available
                continue;
            } else
            if (m_Cpu.uSignal & SNCPU_SIGNAL_NMIEDGE)
            {
				if (m_Cpu.uNmiDmaDelay)
				{
					/* An NMI captured while MDMA owns the bus is released 24-30
					   master clocks after DMA.  Run ordinary CPU work during that
					   window, as the hardware does, and carry a partial delay into
					   the next scheduler slice when necessary. */
					Int32 nStartCycles = m_Cpu.Cycles;
					if (m_Cpu.uSignal & SNCPU_SIGNAL_WAI)
					{
						Int32 nDelay = m_Cpu.uNmiDmaDelay;
						if (nDelay > m_Cpu.Cycles) nDelay = m_Cpu.Cycles;
						SNCPUConsumeCycles(&m_Cpu, nDelay);
					}
					else
					{
						while (m_Cpu.Cycles > 0 &&
							(nStartCycles - m_Cpu.Cycles) < m_Cpu.uNmiDmaDelay &&
							!(m_Cpu.uSignal & SNCPU_SIGNAL_DMA))
						{
							SNCPUExecuteOne(&m_Cpu);
							if (m_bSuperFX) SyncGSU();
						}
					}

					Int32 nElapsed = nStartCycles - m_Cpu.Cycles;
					if (nElapsed >= m_Cpu.uNmiDmaDelay)
						m_Cpu.uNmiDmaDelay = 0;
					else if (nElapsed > 0)
						m_Cpu.uNmiDmaDelay -= (Uint8)nElapsed;

					if (m_Cpu.uNmiDmaDelay ||
						(m_Cpu.uSignal & SNCPU_SIGNAL_DMA))
						continue;
				}
				else
				{
					/* The S-CPU sees the vblank NMI edge around H=6 and enters
					   the vector after the instruction then in progress. */
					if (!(m_Cpu.uSignal & SNCPU_SIGNAL_WAI))
					{
						SNCPUExecuteOne(&m_Cpu);
                            if (m_bSuperFX) SyncGSU();
						if (m_Cpu.uSignal & SNCPU_SIGNAL_DMA)
						{
							m_Cpu.uNmiDmaDelay = 24;
							continue;
						}
					}
				}

				if (m_bSA1 && m_SA1.SCPUUseNMIVector())
					SNCPUNMIToVector(&m_Cpu, m_SA1.GetSCPUNMIVector());
				else
					SNCPUNMI(&m_Cpu);
                // clear NMI edge signal
                m_Cpu.uSignal&= ~SNCPU_SIGNAL_NMIEDGE;
            } else
            if (m_Cpu.uSignal & SNCPU_SIGNAL_IRQ)
            {
				/* Opcode-based cores cannot observe a timer edge in the middle
				   of an instruction.  A game-specific line-zero V-IRQ may leave
				   a short pending window so the polling opcode(s) retire first. */
				if (SNCPUExecuteIRQDelay(&m_Cpu))
					continue;

                // attempt irq
                // irqs will always be attempted until signal has been cleared
				if (m_bSA1 && m_SA1.SCPUUseIRQVector())
					SNCPUIRQToVector(&m_Cpu, m_SA1.GetSCPUIRQVector());
				else
					SNCPUIRQ(&m_Cpu);
            } else
            if (m_Cpu.uSignal & SNCPU_SIGNAL_RESET)
            {
                // perform reset (soft)
                SNCPUReset(&m_Cpu, FALSE);

                m_Cpu.uSignal&= ~SNCPU_SIGNAL_RESET;
            }
        }

        assert(m_DMAC.GetMDMAEnable() == 0);

        if (m_bSA1 && TryFastForwardSCPUPoll())
        {
            if (m_bLineIRQActive && m_bLineIRQReschedule) break;
            continue;
        }
        if (m_bSuperFX && m_GSU.IsRunning()) {
            SNCPUExecuteOne(&m_Cpu);
            SyncGSU();
        } else
            SNCPUExecute(&m_Cpu);
		if (m_bLineIRQActive && m_bLineIRQReschedule)
			break;
    }
}

void SnesSystem::ExecuteWithIRQ(Int32 nCycles, Int32 &nIRQCycles)
{
	if (m_bLineIRQActive)
	{
		Int32 nRemaining = nCycles;

		while (nRemaining > 0)
		{
			Int32 nNow = m_nLineIRQClock;

			/* Toggling H/V IRQ mode after the compare point raises TIMEUP
			   immediately. Merely rewriting HTIME/VTIME to a stale point does
			   not manufacture a second IRQ on this scanline. */
			if (!m_bLineIRQFired && m_nLineIRQCycle >= 0 &&
				m_nLineIRQCycle <= nNow)
			{
				m_bLineIRQFired = TRUE;
				m_nLineIRQCycle = -1;
				if (m_bLineIRQInstant)
				{
					AssertTimerIRQ();
#if SNDBG_LOG
					g_TmgIrqInstant++;
#endif
				}
				continue;
			}

			Int32 nRun = nRemaining;
			Bool bReachIRQ = FALSE;

			if (!m_bLineIRQFired && m_nLineIRQCycle >= 0)
			{
				Int32 nToIRQ = m_nLineIRQCycle - nNow;
				if (nToIRQ > 0 && nToIRQ <= nRun)
				{
					nRun = nToIRQ;
					bReachIRQ = TRUE;
				}
			}

			m_bLineIRQReschedule = FALSE;
			ExecuteCPU(nRun);

			if (m_bLineIRQReschedule)
			{
				/* SNCPUAbort returns the clocks that were reserved but not run.
				   Remove them from both the live budget and every counter before
				   rebuilding the timer split. */
				Int32 nUnspent = m_Cpu.Cycles;
				if (nUnspent < 0)
					nUnspent = 0;
				if (nUnspent > nRun)
					nUnspent = nRun;

				if (nUnspent > 0)
				{
					m_Cpu.Cycles -= nUnspent;
					for (Int32 i = 0; i < SNCPU_COUNTER_NUM; ++i)
						m_Cpu.Counter[i] -= nUnspent;
				}

				Int32 nSpent = nRun - nUnspent;
				if (nSpent < 0)
					nSpent = 0;
				m_nLineIRQClock += nSpent;
				nRemaining -= nSpent;
				m_bLineIRQReschedule = FALSE;
				continue;
			}

			m_nLineIRQClock += nRun;
			nRemaining -= nRun;

			if (bReachIRQ && !m_bLineIRQFired &&
				m_nLineIRQCycle >= 0)
			{
				m_bLineIRQFired = TRUE;
				m_nLineIRQCycle = -1;
				AssertTimerIRQ();
			}
		}

		nIRQCycles -= nCycles;
		return;
	}

    if (nIRQCycles >= 0 && nIRQCycles < nCycles)
    {
        // execute up to h-irq
        ExecuteCPU(nIRQCycles);

        // Timer source becomes visible here; no title-specific delay.
		AssertTimerIRQ();

        // execute rest of way
        ExecuteCPU(nCycles - nIRQCycles);
    }
    else
    {
        // just execute as normal
        ExecuteCPU(nCycles);
    }

    nIRQCycles -= nCycles;
}

void SnesSystem::ExecuteTimedSlice(
	Int32 nCycles, Int32 &nIRQCycles, Int32 &nLineClock)
{
	if (nCycles <= 0) return;
	{
		if (m_bLightGunLatchPending &&
		    m_uLine == m_uLightGunLatchLine &&
		    m_nLightGunLatchCycle >= nLineClock &&
		    m_nLightGunLatchCycle <= nLineClock + nCycles)
		{
			Int32 nToLatch = m_nLightGunLatchCycle - nLineClock;
			if (nToLatch > 0)
			{
				ExecuteWithIRQ(nToLatch, nIRQCycles);
				nLineClock += nToLatch;
				nCycles -= nToLatch;
			}

			/* The optical receiver toggles controller-port-2 I/O here. The PPU
			   records the aimed dot/line; timing of the transition is what games
			   use to synchronize the gun with the raster. */
			if(m_IO.m_Regs.wrio&0x80)
                m_PPU.LatchCounters(m_uLightGunLatchX, m_uLightGunLatchY);
			m_bLightGunLatchPending = FALSE;
			if (nCycles == 0) return;
		}

		ExecuteWithIRQ(nCycles, nIRQCycles);
		nLineClock += nCycles;
	}
}

void SnesSystem::ExecuteLine()
{
    // 15 MHz NEC; coarse per-line scheduling with immediate host handshakes.
    if(m_ST011.Ready()) m_ST011.Run(m_SRam,950);
    if(m_ST018.Ready()) m_ST018.Run(1364);
#if SNDBG_LOG
    if(!m_SETALoggedFault && (m_ST011.Fault() || m_ST018.Fault())) {
        m_SETALoggedFault=true;
        if(m_ST011.Fault()) DLog("[st011] unknown instruction pc=%04X",(unsigned)m_ST011.GetState().pc);
        else {
            const auto &f=m_ST018.GetState();
            DLog("[st018] unsupported ARM operation pc=%08X opcode=%08X address=%08X",
                 (unsigned)f.faultPC,(unsigned)f.faultOp,(unsigned)f.faultAddress);
        }
    }
#endif
	const Int32 nLineCycles = (Int32)SNES_LINE_MASTER_CYCLES(
		m_uLine, m_PPU.GetField(), m_PPU.IsFrameInterlace());
	const Int32 nToHBlank = SNES_HBLANK_START_CYCLES - SNES_VISIBLE_CYCLES;
	const Int32 nToHDMA = SNES_HDMA_START_CYCLES - SNES_HBLANK_START_CYCLES;
	const Int32 nAfterHDMA = nLineCycles - SNES_HDMA_START_CYCLES;
	Int32 nLineClock = 0;

	SNCPUResetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
	m_DMAC.SetVideoLine(m_uLine);
	m_nSA1LineClock = 0;
	m_nGSULineClock = 0;
	m_nGSULineLimit = nLineCycles;
	if (m_bSA1) {
		SNCPUSA1BusBeginLine();
		SNCPUResetCounter(m_SA1.GetCpu(), SNCPU_COUNTER_LINE);
	}

    // don't trigger IRQ by default
    int nHIRQCycles = -1;

	// virq enabled?
	if (m_IO.m_Regs.nmitimen & 0x20)
	{
		if (m_uLine == m_IO.m_Regs.vtime.w)
		{
			// hirq enabled?
			if (m_IO.m_Regs.nmitimen & 0x10)
			{
				// calculate cycle time to perform h-irq
				nHIRQCycles = SNES_HIRQ_CYCLES(m_IO.m_Regs.htime.w);

			} else
			{
				// trigger at beginning of line
				nHIRQCycles = SNES_VIRQ_CYCLES;
			}
		}
	} else
	// hirq enabled?
	if (m_IO.m_Regs.nmitimen & 0x10)
	{
		// calculate cycle time to perform h-irq
		nHIRQCycles = SNES_HIRQ_CYCLES(m_IO.m_Regs.htime.w);
	}

	/* A line-start compare alone misses later same-line HTIME writes
	   and H/V enable changes. Use the reschedulable scheduler for all carts. */
	m_bLineIRQActive = TRUE;
	m_bLineIRQReschedule = FALSE;
	m_bLineIRQFired = FALSE;
	m_bLineIRQInstant = TRUE;
	m_nLineIRQCycle = nHIRQCycles;
	m_nLineIRQClock = 0;

#if SNDBG_LOG
	// rastreia a scanline em que um H-IRQ esta agendado (divisao de tela).
	// Se min..max variam muito frame a frame, a divisao "treme".
	if (nHIRQCycles >= 0)
	{
		Int32 ln = (Int32)m_uLine;
		if (ln < g_TmgIrqLineMin) g_TmgIrqLineMin = ln;
		if (ln > g_TmgIrqLineMax) g_TmgIrqLineMax = ln;
		g_TmgIrqCount++;
	}
#endif

	PROF_ENTER("ExecLine");

	// Keep the established non-SuperFX timing until broader regression tests.
	if (!m_bSuperFX) SNCPUConsumeCycles(&m_Cpu, SNES_LINECYCLEDELAY);

    // execute CPU during scanline
#if SNDBG_LOG
	Uint32 _tCPU = ProfCtrGetCycle();
	Uint32 _syncBeforeCPU = g_TmgCycPPUSync;
	Uint32 _gsuBeforeCPU = g_TmgCycGSU;
	Uint32 _apuBeforeCPU = g_TmgCycAPU;
#endif
    /* The software pixel width (1024 clocks) is not a CPU-visible event.
       For plain carts, execute the continuous budget up to real HBlank in
       one call. ExecuteTimedSlice still splits at the light-gun event
       and ExecuteWithIRQ handles timer changes inside each slice. Keep
       the established SA-1 / legacy raster-sensitive slice boundaries. */
    if (m_bSuperFX)
    {
        // @yan00png's reference restores the refresh pause to its actual
        // raster position. Applying it at H=0 phase-locks beam polling
        // loops, including the Star Fox boot wait on SLHV/OPHCT.
        ExecuteTimedSlice(SNES_DRAM_REFRESH_CYCLE, nHIRQCycles, nLineClock);
        SNCPUConsumeCycles(&m_Cpu, SNES_LINECYCLEDELAY);
        ExecuteTimedSlice(SNES_VISIBLE_CYCLES - SNES_DRAM_REFRESH_CYCLE,
                          nHIRQCycles, nLineClock);
        ExecuteTimedSlice(nToHBlank, nHIRQCycles, nLineClock);
    }
    else if (!m_bSA1 && !m_bDynamicHVIRQ)
        ExecuteTimedSlice(SNES_HBLANK_START_CYCLES, nHIRQCycles, nLineClock);
    else
    {
        ExecuteTimedSlice(SNES_VISIBLE_CYCLES, nHIRQCycles, nLineClock);
        ExecuteTimedSlice(nToHBlank, nHIRQCycles, nLineClock);
    }
#if SNDBG_LOG
	g_TmgCycCPU += ProfCtrGetCycle() - _tCPU - (g_TmgCycGSU - _gsuBeforeCPU);
	g_TmgCycCPUSync += g_TmgCycPPUSync - _syncBeforeCPU;
	g_TmgCycCPUAPU += g_TmgCycAPU - _apuBeforeCPU;
#endif

	// A free-running SA-1 can raise an interrupt without an S-CPU access.
	// Synchronize at the real visible/HBlank boundary.
	if (m_bSA1)
		SyncSA1();

	if (m_bSuperFX) SyncGSUTo(nLineClock);

	// HBlank begins at H=274.
	m_IO.m_Regs.hvbjoy |= 0x40;

#if SNDBG_LOG
	_tCPU = ProfCtrGetCycle();
	_syncBeforeCPU = g_TmgCycPPUSync;
	_gsuBeforeCPU = g_TmgCycGSU;
	_apuBeforeCPU = g_TmgCycAPU;
#endif
	/* Mesen2 schedules HDMA at H=276 (1104 master clocks), eight clocks
	   after HBlank begins. This matters for timed PPU/CGRAM/OAM ports. */
	ExecuteTimedSlice(nToHDMA, nHIRQCycles, nLineClock);
#if SNDBG_LOG
	g_TmgCycCPU += ProfCtrGetCycle() - _tCPU - (g_TmgCycGSU - _gsuBeforeCPU);
	g_TmgCycCPUSync += g_TmgCycPPUSync - _syncBeforeCPU;
	g_TmgCycCPUAPU += g_TmgCycAPU - _apuBeforeCPU;
#endif

    if (m_bSuperFX) SyncGSUTo(nLineClock);

    // are we not in vblank?
    if ( !(m_IO.m_Regs.hvbjoy & 0x80) )
    {
        // perform HDMA
#if SNDBG_LOG
		Uint32 _tHDMA = ProfCtrGetCycle();
		Uint32 _syncBeforeHDMA = g_TmgCycPPUSync;
		Uint32 _gsuBeforeHDMA = g_TmgCycGSU;
#endif
        SNTARGET_BEGIN(_targetHDMA);
        m_DMAC.ProcessHDMA(m_uLine);
        SNTARGET_END(HDMA, _targetHDMA);
#if SNDBG_LOG
		g_TmgCycHDMA += ProfCtrGetCycle() - _tHDMA - (g_TmgCycGSU - _gsuBeforeHDMA);
		g_TmgCycHDMASync += g_TmgCycPPUSync - _syncBeforeHDMA;
#endif
    }

    // execute CPU for the remainder of HBlank
#if SNDBG_LOG
	_tCPU = ProfCtrGetCycle();
	_syncBeforeCPU = g_TmgCycPPUSync;
	_gsuBeforeCPU = g_TmgCycGSU;
	_apuBeforeCPU = g_TmgCycAPU;
#endif
    ExecuteTimedSlice(nAfterHDMA, nHIRQCycles, nLineClock);
#if SNDBG_LOG
	g_TmgCycCPU += ProfCtrGetCycle() - _tCPU - (g_TmgCycGSU - _gsuBeforeCPU);
	g_TmgCycCPUSync += g_TmgCycPPUSync - _syncBeforeCPU;
	g_TmgCycCPUAPU += g_TmgCycAPU - _apuBeforeCPU;
#endif

	// Bring the SA-1 to the exact end of the scanline. Shared register,
	// I-RAM and BW-RAM accesses may have synchronized it earlier in the line.
	if (m_bSA1)
		SyncSA1To(nLineCycles);

	// SuperFX advances in master clocks, including pending writes after STOP.
	if (m_bSuperFX) SyncGSUTo(nLineCycles);

	// clear h-blank enable flag
	m_IO.m_Regs.hvbjoy&= ~0x40;
	m_bLineIRQActive = FALSE;
	m_bLineIRQReschedule = FALSE;
	m_bLineIRQInstant = FALSE;
	m_nLineIRQCycle = -1;
	m_nLineIRQClock = nLineCycles;
	m_IO.ProcessAutoJoypad(GetSCPUMasterClock());
	PROF_LEAVE("ExecLine");
}

void SnesSystem::ExecuteFrame(Emu::SysInputT  *pInput, CRenderSurface *pTarget, CMixBuffer *pSound, ModeE eMode)
{
    m_uLine = 0;

	/* The hidden frame-wrap line is line 0, not a continuation of VBlank.
	   Keep the internal HDMA gate in sync with the live $4212 value too. */
	m_IO.m_Regs.hvbjoy &= ~0x80;

#if SNDBG_LOG
	#if SNDBG_DEEP
	g_DbgCaptureFrameNo = g_TmgFrameNo + 1;
	g_DbgCaptureSessionFrame++;
	if (!g_DbgCaptureSessionFrame)
		g_DbgCaptureSessionFrame = 1;
	/* A full capture forces bounded portable probes and emits many DLog calls.
	   Capture frame 1, a periodic sample every 600 frames, or the next
	   anomaly/manual request. Non-manual events wait through the cooldown so
	   the profiler cannot become the bottleneck it is measuring. */
	g_DbgCaptureActive = FALSE;
	g_DbgCaptureReasons = 0;
	if (g_DbgCaptureCooldown)
		g_DbgCaptureCooldown--;
	{
		Uint32 uReasons = g_DbgCapturePendingReasons;
		Bool bManual = (uReasons & SNDBG_CAPTURE_MANUAL) ? TRUE : FALSE;
		Bool bPeriodic = SnesDbgAutoCaptureDue(g_DbgCaptureSessionFrame);
		if (bManual || bPeriodic || (uReasons && !g_DbgCaptureCooldown))
		{
			g_DbgCaptureActive = TRUE;
			g_DbgCaptureReasons = uReasons;
			g_DbgCapturePendingReasons = 0;
			g_DbgCaptureCooldown = SNDBG_CAPTURE_COOLDOWN;
		}
	}
	if (g_DbgCaptureActive)
	{
		DLog("[snes-capture] schema=%s begin f=%u reasons=%02X manual/slow/queue/dma/obj/skip/audio/chip=%u/%u/%u/%u/%u/%u/%u/%u",
			SNDBG_SCHEMA, (unsigned)g_DbgCaptureFrameNo,
			(unsigned)g_DbgCaptureReasons,
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_MANUAL) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_SLOW_FRAME) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_PPU_QUEUE) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_DMA_WRAP) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_OBJ) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_FRAMESKIP) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_AUDIO) != 0),
			(unsigned)((g_DbgCaptureReasons & SNDBG_CAPTURE_CHIP) != 0));
	}
	#else
	g_DbgCaptureActive = FALSE;
	g_DbgCaptureReasons = 0;
	#endif
	// --- timing: marca inicio do frame ---
#if CODE_PLATFORM == CODE_PS2 && !SNDBG_DEEP && !CODE_PROFILE
    // Sample one pair for 30 consecutive core frames, then rotate.
    // Counter deltas are hardware data, not a PCSX2 timing substitute.
    static Uint32 pmuSession = 0, pmuGroup = 0, pmuFrames = 0;
    static Uint64 pmu0 = 0, pmu1 = 0, pmuCycles = 0;
    static const Uint8 pmuEvent0[] = {6, 4, 2};
    static const Uint8 pmuEvent1[] = {6, 3, 2};
    if (pmuSession != g_DbgSessionId)
    {
        pmuSession = g_DbgSessionId;
        pmuGroup = pmuFrames = 0;
        pmu0 = pmu1 = pmuCycles = 0;
    }
    ProfCtrStopCounter();
    ProfCtrReset();
    ProfCtrStartCounter(pmuEvent0[pmuGroup], pmuEvent1[pmuGroup]);
#endif
	g_TmgFrameStart  = ProfCtrGetCycle();
	g_TmgCycM7  = 0;
	g_TmgCycObj = 0;
	g_TmgCycPPU = 0;
	g_TmgCycCPU = 0;
	g_TmgCycSA1 = 0;
	g_TmgCycGSU = 0;
	g_TmgCycMDMA = 0;
	g_TmgCycHDMA = 0;
	g_TmgCycAPU = 0;
	g_TmgCycMix = 0;
	g_TmgCycBlend = 0;
	memset(g_DbgFrameBlendTicks, 0, sizeof(g_DbgFrameBlendTicks));
	memset(g_DbgFrameModes, 0, sizeof(g_DbgFrameModes));
	g_TmgCycPPUSync = 0;
	g_TmgCycBGInfo = 0;
	g_TmgCycBGOffset = 0;
	g_TmgCycBGMap = 0;
	g_TmgCycBGChr = 0;
	g_TmgCycBGLineValidate = 0;
	g_TmgCycBGLineRestore = 0;
	g_TmgCycBGLineStore = 0;
	g_TmgCycBGMain = 0;
	g_TmgCycBGSub = 0;
	g_TmgCycColorMath = 0;
	g_TmgCycObjUpdate = 0;
	g_TmgCycObjFetch = 0;
	g_TmgCycObjDraw = 0;
	g_TmgCycHDMAData = 0;
	g_TmgCycHDMATable = 0;
	g_TmgCycCPUSync = g_TmgCycHDMASync = g_TmgCycCPUAPU = 0;
	#if SNDBG_DEEP
	g_DbgFrameBaseOAM = g_DbgOAMWrites;
	g_DbgFrameBaseVRAM = g_DbgVRAMWrites;
	g_DbgFrameBaseCGRAM = g_DbgCGRAMWrites;
	g_DbgFrameBaseEnabled = g_DbgObjEnabledLines;
	g_DbgFrameBaseRefs = g_DbgObjOamRefs;
	g_DbgFrameBaseTiles = g_DbgObjTiles;
	g_DbgFrameBaseOpaque = g_DbgObjOpaqueTiles;
	g_DbgFrameBaseCandidate = g_DbgObjCandidatePixels;
	g_DbgFrameBaseDrawn = g_DbgObjDrawnPixels;
	#endif
#endif

#if SNDBG_LOG
    const Uint32 motionRetired = m_bSuperFX ? m_GSU.WindowInstructions() : 0;
    const Uint32 motionOutside = m_bSuperFX ? m_GSU.OutsideFetches() : 0;
    const Uint32 motionFills = m_bSuperFX ? m_GSU.LineFills() : 0;
    const Uint16 pad1 = pInput ? pInput->uPad[0] : EMUSYS_DEVICE_DISCONNECTED;
    const Bool motion = pad1 != EMUSYS_DEVICE_DISCONNECTED &&
        (pad1 & (SNESIO_JOY_UP | SNESIO_JOY_DOWN | SNESIO_JOY_LEFT | SNESIO_JOY_RIGHT));
#endif
	m_IO.LatchInput(pInput);

	// reset frame cycle counter
	SNCPUResetCounter(&m_Cpu, SNCPU_COUNTER_FRAME);
    SNCPUResetCounter(&m_Cpu, SNCPU_COUNTER_LINE);
	SNSPCResetCounter(&m_Spc, SNCPU_COUNTER_FRAME);

#if SNES_DEBUG
    if (Snes_bDebugFrame)
        SnesDebug("frame\n");
#endif

	m_DMAC.BeginHDMA();

	SNTARGET_BEGIN(_targetRenderBegin);
	m_PPURender.BeginRender(pTarget);
	SNTARGET_END(RenderBegin, _targetRenderBegin);
	m_PPU.BeginFrame();

	/* Arm the active port-2 light gun for this field. Super Scope and Justifier
	   share the same optical path and 24-dot receiver delay. For a chained
	   Justifier pair, SnesIO exposes whichever gun the protocol selected. */
	m_bLightGunLatchPending = FALSE;
	m_nLightGunLatchCycle = -1;
	{
		Uint16 uGunX, uGunY;
		if (m_IO.GetLightGunPosition(&uGunX, &uGunY) &&
		    uGunX < 256u &&
		    uGunY < m_PPU.GetFrameVisibleLines())
		{
			const bool macs = m_IO.IsMACSMode();
			const Uint16 latchY = uGunY + (macs ? 41 : 0);
			if (latchY < m_PPU.GetFrameVisibleLines() + (macs ? 1u : 0u))
			{
				m_uLightGunLatchX = uGunX + (macs ? 76 : SNES_SUPERSCOPE_SENSOR_OFFSET_DOTS);
				m_uLightGunLatchY = latchY;
				m_uLightGunLatchLine = latchY;
				m_nLightGunLatchCycle = m_uLightGunLatchX * 4;
				m_bLightGunLatchPending = TRUE;
			}
		}
	}

	/* SETINI overscan is latched by BeginFrame(). Keep CPU/HDMA visible
	   scanlines and the renderer on the same 224/239-line boundary. */
	const Uint32 uVisibleLines = m_PPU.GetFrameVisibleLines();
	const Bool bPALFrame =
		(m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL) ? TRUE : FALSE;
	/* NTSC fields contain 262 scanlines, PAL fields 312. In interlace,
	   field 0 carries one extra line before the field bit toggles. */
	const Uint32 uFrameLines =
		(bPALFrame ? 312u : 262u) +
		((m_PPU.IsFrameInterlace() && !m_PPU.GetField()) ? 1u : 0u);
	for (m_uLine=0; m_uLine < (uVisibleLines + 1); m_uLine++)
	{
		#if SNES_SYNCPPUEVERYLINE
		SyncPPU();
		#endif

		ExecuteLine();
		/* Service previous PCM without advancing the emulated audio clock. */
		if (pSound && (m_uLine & 31u) == 31u) pSound->ServicePending();
	}

	// sync ppu at end of frame (this ensures all rendering has been completed)
	SyncPPU();

	m_PPU.EndFrame();
	SNTARGET_BEGIN(_targetRenderEnd);
	m_PPURender.EndRender();
	SNTARGET_END(RenderEnd, _targetRenderEnd);

	// confirmed:
	// nmi is triggered from hi->lo transition (edge level interrupt)
	// rdnmi flag is set at beginning of vbl
	// rdnmi flag is cleared at end of vbl
	// rdnmi flag is cleared on rdnmi read
	// nmi will trigger immediately if nmitimen flag is set while rdnmi flag is set

    PROF_ENTER("ExecVBLANK");
    // set vbl flag at start of vblank
    m_IO.m_Regs.hvbjoy|= 0x80;

	/* Auto-read is a 128-master-clock state machine, not an instantaneous
	   copy three scanlines into VBlank. */
	m_IO.BeginAutoJoypad(GetSCPUMasterClock());

    // RDNMI becomes visible at H=2; the NMI input reaches the CPU around H=6.
    m_uNmiFlagSetClock = GetSCPUMasterClock() + 2u;
    m_IO.m_Regs.rdnmi |= 0x80;
    SNCPUSignalNMI(&m_Cpu, m_IO.m_Regs.rdnmi & m_IO.m_Regs.nmitimen & 0x80);

    for ( ; m_uLine < uFrameLines; m_uLine++)
	{
		ExecuteLine();
		if (pSound && (m_uLine & 31u) == 31u) pSound->ServicePending();
	}

    // clear 'BLANK NMI' flag at end of v-blank
    m_IO.m_Regs.rdnmi &= ~0x80;
    SNCPUSignalNMI(&m_Cpu, m_IO.m_Regs.rdnmi & m_IO.m_Regs.nmitimen & 0x80);

	// clear vbl flag at end of vblank
	m_IO.m_Regs.hvbjoy&= ~0x80;
	PROF_LEAVE("ExecVBLANK");

	/* The field flag changes at the physical V-counter wrap. */
	m_PPU.AdvanceField();

	SyncPPU();
	SyncSPC();

	// update spc timers
	SNSpcTimerSync(&m_SpcIO.m_Regs.spc_timer[0], SNSPCGetCounter(&m_Spc, SNSPC_COUNTER_TOTAL));
	SNSpcTimerSync(&m_SpcIO.m_Regs.spc_timer[1], SNSPCGetCounter(&m_Spc, SNSPC_COUNTER_TOTAL));
	SNSpcTimerSync(&m_SpcIO.m_Regs.spc_timer[2], SNSPCGetCounter(&m_Spc, SNSPC_COUNTER_TOTAL));

	// mix non-deterministic mixer
	PROF_ENTER("SNSpcDspUpdate");
#if SNDBG_LOG
	Uint32 _tMix = ProfCtrGetCycle();
#endif
	SNTARGET_BEGIN(_targetMix);
	if (m_MSU1.Enabled() || m_IO.IsMiracleMode())
	{
		class ExpansionMix : public CMixBuffer
		{
			CMixBuffer &out;
			SNMSU1 &msu;
			SnesIO &io;
			Uint32 rate = 32000;

			void MixExtras(Int16 *left, Int16 *right, Int32 samples)
			{
				if (msu.Enabled()) msu.Mix(left, right, samples, rate);
				if (io.IsMiracleMode()) io.MixMiracle(left, right, samples, rate);
			}

		public:
			ExpansionMix(CMixBuffer &output, SNMSU1 &msu1, SnesIO &ports)
				: out(output), msu(msu1), io(ports) {}
			void GetFormat(Uint32 *r, Uint32 *b, Uint32 *c) override
			{
				out.GetFormat(r, b, c);
				rate = *r;
			}
			Int32 GetOutputSamples() override { return out.GetOutputSamples(); }
			void OutputSamplesStereo(Int16 *left, Int16 *right, Int32 samples) override
			{
				MixExtras(left, right, samples);
				out.OutputSamplesStereo(left, right, samples);
			}
			void OutputSamplesMono(Int16 *left, Int32 samples) override
			{
				MixExtras(left, nullptr, samples);
				out.OutputSamplesMono(left, samples);
			}
		};
		if (pSound)
		{
			ExpansionMix mixed(*pSound, m_MSU1, m_IO);
			m_SpcDspMixer.Mix(&mixed);
		}
		else
		{
			const unsigned hz = bPALFrame ? 50 : 60;
			const unsigned phase = m_uFrame % hz;
			const unsigned samples = (phase + 1) * 32000 / hz - phase * 32000 / hz;
			if (m_MSU1.Enabled()) m_MSU1.Mix(nullptr, nullptr, samples, 32000);
			if (m_IO.IsMiracleMode()) m_IO.MixMiracle(nullptr, nullptr, samples, 32000);
		}
	}
	else
		m_SpcDspMixer.Mix(pSound);
	SNTARGET_END(Mix, _targetMix);
#if SNDBG_LOG
	g_TmgCycMix += ProfCtrGetCycle() - _tMix;
#endif
	PROF_LEAVE("SNSpcDspUpdate");

	// ensure that all queued registers have been committed
	m_SpcDsp.Sync();

	switch (eMode)
	{
		case MODE_INACCURATEDETERMINISTIC:
			m_SpcDsp.UpdateFlags(NULL);
			break;
		case MODE_ACCURATENONDETERMINISTIC:
			// update flags based on real mixer (This should produce most accurate sound, but is not deterministic)
			m_SpcDsp.UpdateFlags(&m_SpcDspMixer);
			break;
		case MODE_ACCURATEDETERMINISTIC:
			// mix silent mixer
			PROF_ENTER("SNSpcDspUpdateSilent");
#if SNDBG_LOG
			_tMix = ProfCtrGetCycle();
#endif
			SNTARGET_BEGIN(_targetSilentMix);
			m_SpcDspSilentMixer.Mix(NULL);
			SNTARGET_END(Mix, _targetSilentMix);
#if SNDBG_LOG
			g_TmgCycMix += ProfCtrGetCycle() - _tMix;
#endif
			PROF_LEAVE("SNSpcDspUpdateSilent");

			// update spc flags based on deterministic mixer
			m_SpcDsp.UpdateFlags(&m_SpcDspSilentMixer);
			break;
	}

#if SNDBG_LOG
	// --- timing: fecha o frame e resume a janela ---
	{
		Uint32 cyc = ProfCtrGetCycle() - g_TmgFrameStart;  // ciclos de emulacao deste frame
#if CODE_PLATFORM == CODE_PS2 && !SNDBG_DEEP && !CODE_PROFILE
        ProfCtrStopCounter();
        pmu0 += ProfCtrGetCounter0() & 0x7fffffffu;
        pmu1 += ProfCtrGetCounter1() & 0x7fffffffu;
        pmuCycles += cyc;
        if (++pmuFrames == 30)
        {
            // A zero pair is unsupported/zero, not proof of a physical PS2.
            DLog("[snes-ee-pmu] pair=%u events=%u/%u frames=%u count=%llu/%llu core-ticks=%llu status=%s",
                (unsigned)pmuGroup, (unsigned)pmuEvent0[pmuGroup], (unsigned)pmuEvent1[pmuGroup],
                (unsigned)pmuFrames, (unsigned long long)pmu0, (unsigned long long)pmu1,
                (unsigned long long)pmuCycles, (pmu0 || pmu1) ? "nonzero" : "zero-or-unsupported");
            pmuGroup = (pmuGroup + 1u) % 3u;
            pmuFrames = 0; pmu0 = pmu1 = pmuCycles = 0;
        }
#endif
        g_DbgFrameCoreCycles += cyc;
		Uint32 uBudget = SnesDbgFrameBudget(g_DbgHostRefreshHz);
        if (m_bSuperFX) {
            GSUMotionWindow &w = g_GSUMotion[motion];
            ++w.frames;
            w.slow += SnesDbgFrameIsSlow(cyc, uBudget) != 0;
            if (cyc > w.maxTicks) w.maxTicks = cyc;
            w.core += cyc; w.gsu += g_TmgCycGSU; w.ppu += g_TmgCycPPU;
            w.retired += (Uint32)(m_GSU.WindowInstructions() - motionRetired);
            w.outside += (Uint32)(m_GSU.OutsideFetches() - motionOutside);
            w.fills += (Uint32)(m_GSU.LineFills() - motionFills);
        }
		g_TmgWinSumCyc += cyc;
		g_TmgWinSumM7  += g_TmgCycM7;
		g_TmgWinSumObj += g_TmgCycObj;
		g_TmgWinSumPPU += g_TmgCycPPU;
		g_TmgWinSumCPU += g_TmgCycCPU;
		g_TmgWinSumSA1 += g_TmgCycSA1;
		g_TmgWinSumGSU += g_TmgCycGSU;
		g_TmgWinSumMDMA += g_TmgCycMDMA;
		g_TmgWinSumHDMA += g_TmgCycHDMA;
		g_TmgWinSumAPU += g_TmgCycAPU;
		g_TmgWinSumMix += g_TmgCycMix;
		g_TmgWinSumBlend += g_TmgCycBlend;
		g_TmgWinSumPPUSync += g_TmgCycPPUSync;
		g_TmgWinSumBGInfo += g_TmgCycBGInfo;
		g_TmgWinSumBGOffset += g_TmgCycBGOffset;
		g_TmgWinSumBGMap += g_TmgCycBGMap;
		g_TmgWinSumBGChr += g_TmgCycBGChr;
		g_TmgWinSumBGLineValidate += g_TmgCycBGLineValidate;
		g_TmgWinSumBGLineRestore += g_TmgCycBGLineRestore;
		g_TmgWinSumBGLineStore += g_TmgCycBGLineStore;
		g_TmgWinSumBGMain += g_TmgCycBGMain;
		g_TmgWinSumBGSub += g_TmgCycBGSub;
		g_TmgWinSumColorMath += g_TmgCycColorMath;
		g_TmgWinSumObjUpdate += g_TmgCycObjUpdate;
		g_TmgWinSumObjFetch += g_TmgCycObjFetch;
		g_TmgWinSumObjDraw += g_TmgCycObjDraw;
		g_TmgWinSumHDMAData += g_TmgCycHDMAData;
		g_TmgWinSumHDMATable += g_TmgCycHDMATable;
		g_TmgWinSumCPUSync += g_TmgCycCPUSync;
		g_TmgWinSumCPUAPU += g_TmgCycCPUAPU;
		g_TmgWinSumHDMASync += g_TmgCycHDMASync;
		if (cyc < g_TmgWinMinCyc) g_TmgWinMinCyc = cyc;
		if (cyc > g_TmgWinMaxCyc) g_TmgWinMaxCyc = cyc;
		if (SnesDbgFrameIsSlow(cyc, uBudget))
		{
			g_TmgWinSlowFrames++;
			#if SNDBG_DEEP
			SnesDbgRequestCapture(SNDBG_CAPTURE_SLOW_FRAME);
			#endif
		}
		g_TmgWinFrames++;
		g_TmgFrameNo++;

		#if SNDBG_DEEP
		// Captura pontual quando pixels OBJ caem bruscamente apesar de ainda
		// haver sprites selecionados. Os hashes distinguem OAM/VRAM corrompida
		// de um erro posterior de mascara/prioridade no compositor.
		{
			Uint32 fOAM = g_DbgOAMWrites - g_DbgFrameBaseOAM;
			Uint32 fVRAM = g_DbgVRAMWrites - g_DbgFrameBaseVRAM;
			Uint32 fCGRAM = g_DbgCGRAMWrites - g_DbgFrameBaseCGRAM;
			Uint32 fEnabled = g_DbgObjEnabledLines - g_DbgFrameBaseEnabled;
			Uint32 fRefs = g_DbgObjOamRefs - g_DbgFrameBaseRefs;
			Uint32 fTiles = g_DbgObjTiles - g_DbgFrameBaseTiles;
			Uint32 fOpaque = g_DbgObjOpaqueTiles - g_DbgFrameBaseOpaque;
			Uint32 fCandidate = g_DbgObjCandidatePixels - g_DbgFrameBaseCandidate;
			Uint32 fDrawn = g_DbgObjDrawnPixels - g_DbgFrameBaseDrawn;
			Bool bCollapse = g_DbgPrevObjDrawn >= 512 &&
				fDrawn * 4u < g_DbgPrevObjDrawn && fEnabled && fRefs;
			Bool bEmpty = fEnabled && fRefs >= 64 && fTiles && !fOpaque;

			if (g_DbgObjEventCooldown) g_DbgObjEventCooldown--;
			if ((bCollapse || bEmpty) && !g_DbgObjEventCooldown)
			{
				const SnesPPURegsT *pr = m_PPU.GetRegs();
				Uint32 hOAM = SnesDbgHash32(m_PPU.GetOAM(), sizeof(SnesOAMT));
				Uint32 hVRAM = SnesDbgHash32(m_PPU.GetVramPtr(0), 0x10000);
				Uint32 hCGRAM = SnesDbgHash32(m_PPU.GetCGData(), 512);
				DLog("[snes-obj-event] f=%u reason=%s drawn=%u->%u candidate=%u prev-candidate=%u refs/tiles/opaque=%u/%u/%u writes=%u/%u/%u",
					(unsigned)g_TmgFrameNo, bEmpty ? "empty" : "drop",
					(unsigned)g_DbgPrevObjDrawn, (unsigned)fDrawn,
					(unsigned)fCandidate, (unsigned)g_DbgPrevObjCandidate, (unsigned)fRefs,
					(unsigned)fTiles, (unsigned)fOpaque,
					(unsigned)fOAM, (unsigned)fVRAM, (unsigned)fCGRAM);
				DLog("[snes-state] hash oam/vram/cgram=%08X/%08X/%08X regs mode/obsel/tm/ts=%02X/%02X/%02X/%02X cg=%02X/%02X first=%u bgsc=%02X/%02X/%02X/%02X",
					(unsigned)hOAM, (unsigned)hVRAM, (unsigned)hCGRAM,
					(unsigned)pr->bgmode, (unsigned)pr->obsel,
					(unsigned)pr->tm, (unsigned)pr->ts,
					(unsigned)pr->cgwsel, (unsigned)pr->cgadsub,
					(unsigned)pr->oampri.w, (unsigned)pr->bg1sc,
					(unsigned)pr->bg2sc, (unsigned)pr->bg3sc,
					(unsigned)pr->bg4sc);
				SnesDbgRequestCapture(SNDBG_CAPTURE_OBJ);
				g_DbgObjEventCooldown = 30;
			}
			g_DbgPrevObjDrawn = fDrawn;
			g_DbgPrevObjCandidate = fCandidate;
		}
		if (g_DbgCaptureActive)
		{
			const SnesPPURegsT *pr = m_PPU.GetRegs();
			DLog("[snes-capture] f=%u regs inidisp/obsel/mode/tm/ts/setini=%02X/%02X/%02X/%02X/%02X/%02X oam=%04X base=%04X first=%u vmain/vmaddr/cgadd=%02X/%04X/%04X",
				(unsigned)g_TmgFrameNo,
				(unsigned)(Uint8)pr->inidisp, (unsigned)(Uint8)pr->obsel,
				(unsigned)(Uint8)pr->bgmode, (unsigned)(Uint8)pr->tm,
				(unsigned)(Uint8)pr->ts, (unsigned)(Uint8)pr->setini,
				(unsigned)pr->oamaddr.w, (unsigned)pr->oamaddrlatch.w,
				(unsigned)pr->oampri.w, (unsigned)(Uint8)pr->vmain,
				(unsigned)pr->vmaddr.w, (unsigned)pr->cgadd.w);
			DLog("[snes-cpu-state] f=%u pc=%06X a/x/y/s/dp=%04X/%04X/%04X/%04X/%04X db=%02X p/e=%02X/%u signal=%02X irq-delay=%u nmi-delay=%u",
				(unsigned)g_TmgFrameNo, (unsigned)(m_Cpu.Regs.rPC & 0xFFFFFFu),
				(unsigned)m_Cpu.Regs.rA.w, (unsigned)m_Cpu.Regs.rX.w,
				(unsigned)m_Cpu.Regs.rY.w, (unsigned)m_Cpu.Regs.rS.w,
				(unsigned)m_Cpu.Regs.rDP, (unsigned)(m_Cpu.Regs.rDB >> 16),
				(unsigned)m_Cpu.Regs.rP, (unsigned)m_Cpu.Regs.rE,
				(unsigned)m_Cpu.uSignal, (unsigned)m_Cpu.uIrqPending,
				(unsigned)m_Cpu.uNmiDmaDelay);
			{
				Uint32 pc = m_Cpu.Regs.rPC & 0xFFFFFFu;
				Uint8 b[16];
				for (Uint32 i = 0; i < 16; i++)
					b[i] = m_bSuperFX ? PeekGSUCode((pc + i) & 0xffffffu) : SNCPUPeek8(&m_Cpu, (pc + i) & 0xffffffu);
				DLog("[snes-cpu-code] f=%u pc=%06X bytes=%02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X",
					(unsigned)g_TmgFrameNo, (unsigned)pc,
					(unsigned)b[0], (unsigned)b[1], (unsigned)b[2], (unsigned)b[3],
					(unsigned)b[4], (unsigned)b[5], (unsigned)b[6], (unsigned)b[7],
					(unsigned)b[8], (unsigned)b[9], (unsigned)b[10], (unsigned)b[11],
					(unsigned)b[12], (unsigned)b[13], (unsigned)b[14], (unsigned)b[15]);
			}
			if (m_bSA1)
			{
				const SA1State *pSA1 = m_SA1.GetState();
				Uint64 master = pSA1->MasterCycles;
				Uint64 sched = pSA1->ScheduledCycles;
				Uint64 exec = pSA1->ExecutedCycles;
				DLog("[snes-sa1-clock] f=%u master=%08X:%08X sched=%08X:%08X exec=%08X:%08X last=%u slices=%u reset-epoch=%u lineclock=%d",
					(unsigned)g_TmgFrameNo,
					(unsigned)(master >> 32), (unsigned)master,
					(unsigned)(sched >> 32), (unsigned)sched,
					(unsigned)(exec >> 32), (unsigned)exec,
					(unsigned)pSA1->LastSliceCycles,
					(unsigned)pSA1->ExecutionSlices,
					(unsigned)pSA1->ResetEpoch,
					(int)m_nSA1LineClock);
			}
			DLog("[snes-apu-state] f=%u pc=%04X a/x/y/sp/psw=%02X/%02X/%02X/%02X/%02X cycles=%d rom=%u",
				(unsigned)g_TmgFrameNo, (unsigned)m_Spc.Regs.rPC,
				(unsigned)m_Spc.Regs.rA, (unsigned)m_Spc.Regs.rX,
				(unsigned)m_Spc.Regs.rY, (unsigned)m_Spc.Regs.rSP,
				(unsigned)m_Spc.Regs.rPSW, (int)m_Spc.Cycles,
				(unsigned)m_Spc.bRomEnable);
			DLog("[snes-apu-ports] f=%u cpu-to-spc=%02X/%02X/%02X/%02X spc-to-cpu=%02X/%02X/%02X/%02X",
				(unsigned)g_TmgFrameNo,
				(unsigned)m_SpcIO.m_Regs.apu_w[0],
				(unsigned)m_SpcIO.m_Regs.apu_w[1],
				(unsigned)m_SpcIO.m_Regs.apu_w[2],
				(unsigned)m_SpcIO.m_Regs.apu_w[3],
				(unsigned)m_SpcIO.m_Regs.apu_r[0],
				(unsigned)m_SpcIO.m_Regs.apu_r[1],
				(unsigned)m_SpcIO.m_Regs.apu_r[2],
				(unsigned)m_SpcIO.m_Regs.apu_r[3]);
			DLog("[snes-capture] end f=%u reasons=%02X",
				(unsigned)g_TmgFrameNo, (unsigned)g_DbgCaptureReasons);
		}
		#endif
		if (g_TmgWinFrames >= SNDBG_FRAME_PERIOD)
		{
			Uint64 sum   = g_TmgWinSumCyc ? g_TmgWinSumCyc : 1;
			Uint32 avg   = (Uint32)(g_TmgWinSumCyc / g_TmgWinFrames);
			Bool bPAL = (m_pRom && m_pRom->m_eVideoType == SNROM_VIDEO_PAL)
				? TRUE : FALSE;
			Uint32 uTargetFPS = g_DbgHostRefreshHz ? g_DbgHostRefreshHz : 60u;
			Uint32 uBudget = SnesDbgFrameBudget(uTargetFPS);
			Uint32 uMinCyc = (g_TmgWinMinCyc == 0xFFFFFFFFu)
				? 0u : g_TmgWinMinCyc;
			Uint32 ratio = avg ? (Uint32)(((Uint64)g_TmgWinMaxCyc * 100u) / avg) : 0;
			/* CP0 Count uses the EE clock, not the half-rate bus clock. */
			Uint32 fps10 = avg
				? (Uint32)((Uint64)SNDBG_EE_COUNT_HZ * 10u / (Uint64)avg) : 0;
			Uint32 pM7   = (Uint32)(((Uint64)g_TmgWinSumM7  * 100u) / sum);
			Uint32 pObj  = (Uint32)(((Uint64)g_TmgWinSumObj * 100u) / sum);
			Uint32 pPPU  = (Uint32)(((Uint64)g_TmgWinSumPPU * 100u) / sum);
			Uint32 pCPU  = (Uint32)(((Uint64)g_TmgWinSumCPU * 100u) / sum);
			Uint32 pSA1  = (Uint32)(((Uint64)g_TmgWinSumSA1 * 100u) / sum);
			Uint32 pGSU  = (Uint32)(((Uint64)g_TmgWinSumGSU * 100u) / sum);
			Uint32 pMDMA = (Uint32)(((Uint64)g_TmgWinSumMDMA * 100u) / sum);
			Uint32 pHDMA = (Uint32)(((Uint64)g_TmgWinSumHDMA * 100u) / sum);
			Uint32 pAPU  = (Uint32)(((Uint64)g_TmgWinSumAPU * 100u) / sum);
			Uint32 pMix  = (Uint32)(((Uint64)g_TmgWinSumMix * 100u) / sum);
			Uint32 pBlend = (Uint32)(((Uint64)g_TmgWinSumBlend * 100u) / sum);
			Uint32 pPPUSync = (Uint32)(((Uint64)g_TmgWinSumPPUSync * 100u) / sum);
			Uint32 pBGInfo = (Uint32)(((Uint64)g_TmgWinSumBGInfo * 100u) / sum);
			Uint32 pBGOffset = (Uint32)(((Uint64)g_TmgWinSumBGOffset * 100u) / sum);
			Uint32 pBGMap = (Uint32)(((Uint64)g_TmgWinSumBGMap * 100u) / sum);
			Uint32 pBGChr = (Uint32)(((Uint64)g_TmgWinSumBGChr * 100u) / sum);
			Uint32 pBGMain = (Uint32)(((Uint64)g_TmgWinSumBGMain * 100u) / sum);
			Uint32 pBGSub = (Uint32)(((Uint64)g_TmgWinSumBGSub * 100u) / sum);
			Uint32 pColorMath = (Uint32)(((Uint64)g_TmgWinSumColorMath * 100u) / sum);
			Uint32 pObjUpdate = (Uint32)(((Uint64)g_TmgWinSumObjUpdate * 100u) / sum);
			Uint32 pObjFetch = (Uint32)(((Uint64)g_TmgWinSumObjFetch * 100u) / sum);
			Uint32 pObjDraw = (Uint32)(((Uint64)g_TmgWinSumObjDraw * 100u) / sum);
			Uint32 pHDMAData = (Uint32)(((Uint64)g_TmgWinSumHDMAData * 100u) / sum);
			Uint32 pHDMATable = (Uint32)(((Uint64)g_TmgWinSumHDMATable * 100u) / sum);
			Uint64 uPPUOther = g_TmgWinSumPPU;
			if (uPPUOther > (Uint64)g_TmgWinSumObj + g_TmgWinSumBlend)
				uPPUOther -= (Uint64)g_TmgWinSumObj + g_TmgWinSumBlend;
			else
				uPPUOther = 0;
			Uint32 pPPUOther = (Uint32)((uPPUOther * 100u) / sum);
			const SNGSUDiagT &gd = m_GSU.GetDiag();
            // Snapshot of the existing diagnostic window; no new probes.
            g_SnesDbgHUD.Capacity10 = (Uint32)(fps10);
            g_SnesDbgHUD.Avg = (Uint32)(avg);
            g_SnesDbgHUD.Max = (Uint32)(g_TmgWinMaxCyc);
            g_SnesDbgHUD.Budget = (Uint32)(uBudget);
            g_SnesDbgHUD.Slow = (Uint32)(g_TmgWinSlowFrames);
            g_SnesDbgHUD.Frames = (Uint32)(g_TmgWinFrames);
            g_SnesDbgHUD.CPU = (Uint32)(pCPU);
            g_SnesDbgHUD.PPU = (Uint32)(pPPU);
            g_SnesDbgHUD.APU = (Uint32)(pAPU);
            g_SnesDbgHUD.Mix = (Uint32)(pMix);
            g_SnesDbgHUD.MDMA = (Uint32)(pMDMA);
            g_SnesDbgHUD.HDMA = (Uint32)(pHDMA);
            g_SnesDbgHUD.SA1 = (Uint32)(pSA1);
            g_SnesDbgHUD.GSU = (Uint32)(pGSU);
            g_SnesDbgHUD.Obj = (Uint32)(pObj);
            g_SnesDbgHUD.Blend = (Uint32)(pBlend);
            g_SnesDbgHUD.M7 = (Uint32)(pM7);
            g_SnesDbgHUD.BGMap = (Uint32)(pBGMap);
            g_SnesDbgHUD.BGChr = (Uint32)(pBGChr);
            g_SnesDbgHUD.BGMain = (Uint32)(pBGMain);
            g_SnesDbgHUD.BGSub = (Uint32)(pBGSub);
            g_SnesDbgHUD.ColorMath = (Uint32)(pColorMath);
            g_SnesDbgHUD.Validate = (Uint32)(g_TmgWinSumBGLineValidate / g_TmgWinFrames);
            g_SnesDbgHUD.Restore = (Uint32)(g_TmgWinSumBGLineRestore / g_TmgWinFrames);
            g_SnesDbgHUD.Store = (Uint32)(g_TmgWinSumBGLineStore / g_TmgWinFrames);
            g_SnesDbgHUD.LineHitPct = SnesDbgHUDHitPct(g_DbgBGLineCacheHits, g_DbgBGLineCacheMisses);
            g_SnesDbgHUD.ChrHitPct = SnesDbgHUDHitPct(g_DbgBGChrCacheHits, g_DbgBGChrCacheMisses);
            g_SnesDbgHUD.ObjHitPct = SnesDbgHUDHitPct(g_DbgObjCacheHits, g_DbgObjCacheMisses);
            g_SnesDbgHUD.Rendered = (Uint32)(g_DbgVideoRenderedFrames);
            g_SnesDbgHUD.Skipped = (Uint32)(g_DbgVideoSkippedFrames);
            g_SnesDbgHUD.QueueFull = (Uint32)(g_DbgPPUQueueFull);
            g_SnesDbgHUD.Ready = TRUE;

			// CPU/APU/PPU sao medidas inclusivas (podem se sobrepor quando um
			// acesso do 65816 sincroniza outro bloco). Ainda assim identificam
			// diretamente qual rotina esta consumindo o tempo da EE.
			DLog("[snes-diag] schema=%s level=%u session=%u window=%u inclusive-timing=1 rom-rules=0 bg-cache=%u bg-line-ways=%u bg-chr-cache=%u obj-cache=%u",
				SNDBG_SCHEMA, (unsigned)(SNDBG_DEEP ? 2 : 1),
				(unsigned)g_DbgSessionId, (unsigned)g_TmgWinFrames,
				(unsigned)SNPPU_BG_CACHE,
				(unsigned)SNPPU_BG_LINE_CACHE_WAYS,
				(unsigned)SNPPU_BG_CHR_CACHE,
				(unsigned)SNPPU_OBJ_CACHE);
			DLog("[snes-frame] f=%u rom-video=%s host-target=%u budget=%u cycles min/avg/max=%u/%u/%u slow=%u threshold=%u%% capacity=%u.%u fps",
				(unsigned)g_TmgFrameNo, bPAL ? "pal" : "ntsc",
				(unsigned)uTargetFPS, (unsigned)uBudget,
				(unsigned)uMinCyc, (unsigned)avg,
				(unsigned)g_TmgWinMaxCyc, (unsigned)g_TmgWinSlowFrames,
				(unsigned)SNDBG_SLOW_PERCENT,
				(unsigned)(fps10 / 10), (unsigned)(fps10 % 10));
			DLog("[snes-perf] diag=%s f=%u avg=%u capacity=%u.%u fps peak=%u%% cpu=%u%% ppu=%u%% sa1=%u%% gsu=%u%% apu=%u%% mix=%u%% mdma=%u%% hdma=%u%%",
				SNDBG_DEEP ? "deep" : "general",
				(unsigned)g_TmgFrameNo, (unsigned)avg,
				(unsigned)(fps10 / 10), (unsigned)(fps10 % 10),
				(unsigned)ratio,
				(unsigned)pCPU, (unsigned)pPPU, (unsigned)pSA1, (unsigned)pGSU,
				(unsigned)pAPU, (unsigned)pMix, (unsigned)pMDMA,
				(unsigned)pHDMA);
            // Exclusive here means only "excluding nested SyncPPU"; CPU
            // still includes MDMA, interrupt service and other device work.
            const Uint64 cpuNoSync = g_TmgWinSumCPU >= g_TmgWinSumCPUSync ?
                g_TmgWinSumCPU - g_TmgWinSumCPUSync : 0;
            const Uint64 hdmaNoSync = g_TmgWinSumHDMA >= g_TmgWinSumHDMASync ?
                g_TmgWinSumHDMA - g_TmgWinSumHDMASync : 0;
            DLog("[snes-perf-split] f=%u avg-cpu/sync/no-sync=%u/%u/%u avg-hdma/sync/no-sync=%u/%u/%u cgram-fast/total=%u/%u paired-bytes=%u cgadd-fast=%u group-bytes=%u queue-only-syncs=%u queue-only-avg=%u scroll-direct=%u matrix-window-direct=%u",
                (unsigned)g_TmgFrameNo,
                (unsigned)(g_TmgWinSumCPU / g_TmgWinFrames),
                (unsigned)(g_TmgWinSumCPUSync / g_TmgWinFrames),
                (unsigned)(cpuNoSync / g_TmgWinFrames),
                (unsigned)(g_TmgWinSumHDMA / g_TmgWinFrames),
                (unsigned)(g_TmgWinSumHDMASync / g_TmgWinFrames),
                (unsigned)(hdmaNoSync / g_TmgWinFrames),
                (unsigned)g_DbgHDMACGRAMFastBytes, (unsigned)g_DbgHDMACGRAMBytes,
                (unsigned)g_DbgHDMAPairedWrites, (unsigned)g_DbgHDMACGADDFastBytes, (unsigned)g_DbgHDMAGroupBytes,
                (unsigned)g_DbgPPUQueueOnlySyncs,
                (unsigned)(g_DbgPPUQueueOnlyTicks / g_TmgWinFrames),
                (unsigned)g_DbgHDMAScrollDirectBytes,
                (unsigned)g_DbgHDMAOtherDirectBytes);
            if(m_pRom && (m_pRom->m_Flags&SNROM_FLAG_ST010)) {
                DLog("[st010-perf] f=%u ops01/02/03/04/05/06/07/08=%u/%u/%u/%u/%u/%u/%u/%u raster-hits=%u cycles01/02/03/04/05/06/07/08=%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu",
                     (unsigned)g_TmgFrameNo,
                     (unsigned)g_ST010Ops[1],(unsigned)g_ST010Ops[2],(unsigned)g_ST010Ops[3],(unsigned)g_ST010Ops[4],
                     (unsigned)g_ST010Ops[5],(unsigned)g_ST010Ops[6],(unsigned)g_ST010Ops[7],(unsigned)g_ST010Ops[8],
                     (unsigned)g_ST010RasterHits,
                     (unsigned long long)g_ST010Cycles[1],(unsigned long long)g_ST010Cycles[2],(unsigned long long)g_ST010Cycles[3],(unsigned long long)g_ST010Cycles[4],
                     (unsigned long long)g_ST010Cycles[5],(unsigned long long)g_ST010Cycles[6],(unsigned long long)g_ST010Cycles[7],(unsigned long long)g_ST010Cycles[8]);
            }
            DLog("[snes-cpu-word-trap] reads=%u writes=%u",
                (unsigned)g_SNCPUPlainWordReads, (unsigned)g_SNCPUPlainWordWrites);
            DLog("[snes-cpu-wram-poll] iterations=%u", (unsigned)g_WRAMPollSkipped);
            DLog("[snes-cpu-vblank-poll] iterations=%u", (unsigned)g_HVBJOYPollSkipped);
            DLog("[snes-cpu-spans] move-bytes=%u apu-reads=%u",
                (unsigned)g_CPUBlockMoveBytes, (unsigned)g_CPUAPUPollReads);
            const Uint64 cpuNoPPUAPU = cpuNoSync >= g_TmgWinSumCPUAPU ?
                cpuNoSync - g_TmgWinSumCPUAPU : 0;
            DLog("[snes-cpu-apu] f=%u avg-nested-spc=%u avg-no-ppu-spc=%u",
                (unsigned)g_TmgFrameNo,
                (unsigned)(g_TmgWinSumCPUAPU / g_TmgWinFrames),
                (unsigned)(cpuNoPPUAPU / g_TmgWinFrames));
            DLog("[snes-perf-exclusive] cpu-no-ppu=%u%% hdma-no-ppu=%u%% cpu-ppu-sync=%u%% hdma-ppu-sync=%u%%",
                (unsigned)(cpuNoSync * 100u / sum),
                (unsigned)(hdmaNoSync * 100u / sum),
                (unsigned)(g_TmgWinSumCPUSync * 100u / sum),
                (unsigned)(g_TmgWinSumHDMASync * 100u / sum));
			DLog("[snes-render] bg+compose=%u%% mode7=%u%% obj=%u%% blend=%u%% dsp=%u/%u hirq=%d..%d n=%u rearm/instant=%u/%u",
				(unsigned)pPPUOther, (unsigned)pM7, (unsigned)pObj,
				(unsigned)pBlend,
				(unsigned)g_TmgDspRd, (unsigned)g_TmgDspWr,
				(int)g_TmgIrqLineMin, (int)g_TmgIrqLineMax,
				(unsigned)g_TmgIrqCount,
				(unsigned)g_TmgIrqRearms,
				(unsigned)g_TmgIrqInstant);
            if (m_pDsp == &m_DSP4)
                DLog("[snes-dsp4] backend=hle data-bytes=%u samples=%u sampled-host-ticks=%llu estimated-host-ticks-per-frame=%u status=%02X",
                    (unsigned)g_TmgDSP4Data, (unsigned)g_TmgDSP4Samples,
                    (unsigned long long)g_TmgDSP4Ticks,
                    (unsigned)(g_TmgDSP4Ticks * 64u / g_TmgWinFrames),
                    (unsigned)m_DSP4.ReadStatus(0));
            if (m_pDsp == &m_DSP4)
                m_DSP4.ReportDebug();
            DLog("[snes-ppu-stage] schema=%s pct sync/info/off/map/chr/main/sub/cmath=%u/%u/%u/%u/%u/%u/%u/%u",
				SNDBG_SCHEMA,
				(unsigned)pPPUSync, (unsigned)pBGInfo,
				(unsigned)pBGOffset, (unsigned)pBGMap,
				(unsigned)pBGChr, (unsigned)pBGMain,
				(unsigned)pBGSub, (unsigned)pColorMath);
			DLog("[snes-hot-obj] pct update/fetch/draw=%u/%u/%u hdma data/table=%u/%u",
				(unsigned)pObjUpdate, (unsigned)pObjFetch,
				(unsigned)pObjDraw, (unsigned)pHDMAData,
				(unsigned)pHDMATable);
			DLog("[snes-hot-cyc] avg sync/map/chr/main/sub/cmath/obj-u/obj-f/obj-d/hdma-d/hdma-t=%u/%u/%u/%u/%u/%u/%u/%u/%u/%u/%u",
				(unsigned)(g_TmgWinSumPPUSync / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGMap / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGChr / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGMain / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGSub / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumColorMath / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumObjUpdate / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumObjFetch / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumObjDraw / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumHDMAData / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumHDMATable / g_TmgWinFrames));
			DLog("[snes-bg-line-cost] avg validate/restore/store=%u/%u/%u cache-mode1/mode5=%u/%u fast-copy/stamp=%u/%u fast-scroll=%u mode0/mode3=%u/%u",
				(unsigned)(g_TmgWinSumBGLineValidate / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGLineRestore / g_TmgWinFrames),
				(unsigned)(g_TmgWinSumBGLineStore / g_TmgWinFrames),
				(unsigned)SNPPU_BG_CACHE_MODE1,
				(unsigned)SNPPU_BG_CACHE_MODE5,
				(unsigned)SNPPU_BG_CACHE_FAST_COPY,
				(unsigned)SNPPU_BG_CACHE_FAST_STAMP,
                (unsigned)SNPPU_BG_CACHE_FAST_COPY,
                (unsigned)SNPPU_BG_CACHE_MODE0, (unsigned)SNPPU_BG_CACHE_MODE3);
			DLog("[snes-raster] ppu queued/applied/full=%u/%u/%u hdma lines/active/xfer=%u/%u/%u bg layers/reloads/chrrows=%u/%u/%u",
				(unsigned)g_DbgPPUQueuedWrites,
				(unsigned)g_DbgPPUAppliedWrites,
				(unsigned)g_DbgPPUQueueFull,
				(unsigned)g_DbgHDMALines,
				(unsigned)g_DbgHDMAActiveChannels,
				(unsigned)g_DbgHDMATransferChannels,
				(unsigned)g_DbgBGActiveLayers,
				(unsigned)g_DbgBGMapReloads,
				(unsigned)g_DbgBGChrRows);
			DLog("[snes-ppu-modes] lines m0/m1/m2/m3/m4/m5/m6/m7=%u/%u/%u/%u/%u/%u/%u/%u changes=%u blank=%u",
				(unsigned)g_DbgPPUModeLines[0], (unsigned)g_DbgPPUModeLines[1],
				(unsigned)g_DbgPPUModeLines[2], (unsigned)g_DbgPPUModeLines[3],
				(unsigned)g_DbgPPUModeLines[4], (unsigned)g_DbgPPUModeLines[5],
				(unsigned)g_DbgPPUModeLines[6], (unsigned)g_DbgPPUModeLines[7],
				(unsigned)g_DbgPPUModeChanges,
				(unsigned)g_DbgPPUForcedBlankLines);
			DLog("[snes-ppu-layers] main bg1/bg2/bg3/bg4=%u/%u/%u/%u sub=%u/%u/%u/%u fetch=%u/%u/%u/%u",
				(unsigned)g_DbgPPUMainLayerLines[0],
				(unsigned)g_DbgPPUMainLayerLines[1],
				(unsigned)g_DbgPPUMainLayerLines[2],
				(unsigned)g_DbgPPUMainLayerLines[3],
				(unsigned)g_DbgPPUSubLayerLines[0],
				(unsigned)g_DbgPPUSubLayerLines[1],
				(unsigned)g_DbgPPUSubLayerLines[2],
				(unsigned)g_DbgPPUSubLayerLines[3],
				(unsigned)g_DbgPPUFetchLayerLines[0],
				(unsigned)g_DbgPPUFetchLayerLines[1],
				(unsigned)g_DbgPPUFetchLayerLines[2],
				(unsigned)g_DbgPPUFetchLayerLines[3]);
			DLog("[snes-ppu-features] lines mosaic/offset/window/cmath/direct/interlace/obj-int/overscan/hires/extbg=%u/%u/%u/%u/%u/%u/%u/%u/%u/%u",
				(unsigned)g_DbgPPUMosaicLines,
				(unsigned)g_DbgPPUOffsetLines,
				(unsigned)g_DbgPPUWindowLines,
				(unsigned)g_DbgPPUColorMathLines,
				(unsigned)g_DbgPPUDirectColorLines,
				(unsigned)g_DbgPPUInterlaceLines,
				(unsigned)g_DbgPPUObjInterlaceLines,
				(unsigned)g_DbgPPUOverscanLines,
				(unsigned)g_DbgPPUHiresLines,
				(unsigned)g_DbgPPUExtBGLines);
			DLog("[snes-window-cache] enabled=%u hit/miss/bypass=%u/%u/%u color-attr enabled=%u hit/miss/bypass=%u/%u/%u",
				(unsigned)SNPPU_WINDOW_MASK_CACHE,
				(unsigned)g_DbgWindowMaskCacheHits,
				(unsigned)g_DbgWindowMaskCacheMisses,
				(unsigned)g_DbgWindowMaskCacheBypasses,
				(unsigned)SNPPU_COLORMATH_ATTR_CACHE,
				(unsigned)g_DbgColorAttrCacheHits,
				(unsigned)g_DbgColorAttrCacheMisses,
				(unsigned)g_DbgColorAttrCacheBypasses);
			DLog("[snes-bg-rows] total/blank/repeat=%u/%u/%u",
				(unsigned)g_DbgBGChrRows,
				(unsigned)g_DbgBGChrBlankRows,
				(unsigned)g_DbgBGChrRepeatRows);
			DLog("[snes-bg-depth] chrrows 2bpp/4bpp/8bpp=%u/%u/%u",
				(unsigned)g_DbgBGChrRowsByDepth[0],
				(unsigned)g_DbgBGChrRowsByDepth[1],
				(unsigned)g_DbgBGChrRowsByDepth[2]);
			DLog("[snes-bg-chr-cache] enabled=%u hit/miss/bypass=%u/%u/%u invalidated-slots=%u",
				(unsigned)SNPPU_BG_CHR_CACHE,
				(unsigned)g_DbgBGChrCacheHits,
				(unsigned)g_DbgBGChrCacheMisses,
				(unsigned)g_DbgBGChrCacheBypasses,
				(unsigned)g_DbgBGChrCacheInvalidations);
			DLog("[snes-bg-line-epoch] hits=0 enabled=0");
			DLog("[snes-bg-line-cache] hit/miss/bypass=%u/%u/%u scroll=%u early-normal=%u borrowed=%u",
				(unsigned)g_DbgBGLineCacheHits,
				(unsigned)g_DbgBGLineCacheMisses,
				(unsigned)g_DbgBGLineCacheBypasses,
				(unsigned)g_DbgBGLineCacheScrolls,
				(unsigned)g_DbgBGLineEarlyHits, (unsigned)g_DbgBGLineBorrowed);
			DLog("[snes-mode2-cache] enabled=%u normal-enabled=%u hit/store/skip/unsupported=%u/%u/%u/%u OPT=%u/%u/%u/%u",
                (unsigned)(SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT),
                (unsigned)(SNPPU_BG_CACHE && SNPPU_BG_CACHE_OPT && SNPPU_BG_CACHE_MODE2_NORMAL),
                (unsigned)g_DbgMode2Cache[0][0], (unsigned)g_DbgMode2Cache[0][1],
                (unsigned)g_DbgMode2Cache[0][2], (unsigned)g_DbgMode2Cache[0][3],
                (unsigned)g_DbgMode2Cache[1][0], (unsigned)g_DbgMode2Cache[1][1],
                (unsigned)g_DbgMode2Cache[1][2], (unsigned)g_DbgMode2Cache[1][3]);
            DLog("[snes-opt-map] reused=%u bypass=%u", (unsigned)g_DbgOptMapHits, (unsigned)g_DbgOptMapBypass);
			DLog("[snes-bg-line-maskfast] enabled=%u blank/pri0/prisame/mixed=%u/%u/%u/%u",
				(unsigned)SNPPU_BG_CACHE_MASKCLASS,
				(unsigned)g_DbgBGLineMaskFastBlank,
				(unsigned)g_DbgBGLineMaskFastPriZero,
				(unsigned)g_DbgBGLineMaskFastPriSame,
				(unsigned)g_DbgBGLineMaskFastMixed);
			DLog("[snes-hires-line-cache] hit/miss/bypass=%u/%u/%u",
				(unsigned)g_DbgHiresLineCacheHits,
				(unsigned)g_DbgHiresLineCacheMisses,
				(unsigned)g_DbgHiresLineCacheBypasses);
			DLog("[snes-obj] ports oam=%u vram=%u cgram=%u | lines=%u refs=%u tiles=%u range/time=%u/%u",
				(unsigned)g_DbgOAMWrites, (unsigned)g_DbgVRAMWrites,
				(unsigned)g_DbgCGRAMWrites, (unsigned)g_DbgObjEnabledLines,
				(unsigned)g_DbgObjOamRefs, (unsigned)g_DbgObjTiles,
				(unsigned)g_DbgObjRangeLimitLines, (unsigned)g_DbgObjLimitLines);
			DLog("[snes-obj-cache] enabled=%u hit/miss=%u/%u",
				(unsigned)SNPPU_OBJ_CACHE, (unsigned)g_DbgObjCacheHits,
				(unsigned)g_DbgObjCacheMisses);
			DLog("[snes-chr-cache] bytes=%u bg-2bpp=%u shared-4bpp=%u",
				(unsigned)(SNPPU_BG_CHR_CACHE ? 448512u :
					(SNPPU_OBJ_CACHE ? 149504u : 0u)),
				(unsigned)(SNPPU_BG_CHR_CACHE ? 299008u : 0u),
				(unsigned)((SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE) ?
					149504u : 0u));
			DLog("[snes-obj-cache] invalidated-slots=%u",
				(unsigned)g_DbgObjCacheInvalidations);
			DLog("[snes-audio] samples=%u avg/frame=%u mix calls/zero=%u/%u min/max=%u/%u",
				(unsigned)g_DbgAudioSamples,
				(unsigned)(g_DbgAudioSamples / g_TmgWinFrames),
				(unsigned)g_DbgAudioMixCalls,
				(unsigned)g_DbgAudioZeroMixes,
				(unsigned)(g_DbgAudioMinSamples == 0xFFFFFFFFu
					? 0u : g_DbgAudioMinSamples),
				(unsigned)g_DbgAudioMaxSamples);
			DLog("[snes-oam-block] fast=%u bytes=%u identical=%u",
                (unsigned)g_DbgOAMBlockFast, (unsigned)g_DbgOAMBlockBytes,
                (unsigned)g_DbgOAMBlockIdentical);
			DLog("[snes-vram-write] skipped-identical-bytes=%u identical-dma-blocks=%u",
				(unsigned)g_DbgVRAMIdenticalBytes, (unsigned)g_DbgVRAMIdenticalBlocks);
			DLog("[snes-cgram] bytes/commits/unchanged=%u/%u/%u",
				(unsigned)g_DbgCGRAMWrites,
				(unsigned)g_DbgCGRAMCommits,
				(unsigned)g_DbgCGRAMUnchanged);
            DLog("[snes-backdrop] cgram0=%04X fixed=%04X changed-direct/redirect=%u/%u last-request=%02X last-v/h=%u/%u shadow-repairs=%u",
                (unsigned)m_PPU.GetCGData()[0], (unsigned)m_PPU.GetRegs()->coldata,
                (unsigned)g_DbgCGRAMBackdropDirect, (unsigned)g_DbgCGRAMBackdropRedirect,
                (unsigned)g_DbgCGRAMBackdropLastAddr,
                (unsigned)(g_DbgCGRAMBackdropLastHV >> 16),
                (unsigned)(g_DbgCGRAMBackdropLastHV & 0xffffu),
                (unsigned)g_DbgCGRAMBackdropRepairs);
			DLog("[snes-video] rendered/skipped=%u/%u",
				(unsigned)g_DbgVideoRenderedFrames,
				(unsigned)g_DbgVideoSkippedFrames);
			#if SNDBG_DEEP
			DLog("[snes-obj-deep] opaque/empty=%u/%u pixels candidate/drawn=%u/%u edge-tiles=%u | regs obsel=%02X tm=%02X ts=%02X first=%u",
				(unsigned)g_DbgObjOpaqueTiles, (unsigned)g_DbgObjEmptyLines,
				(unsigned)g_DbgObjCandidatePixels, (unsigned)g_DbgObjDrawnPixels,
				(unsigned)g_DbgObjClippedTiles,
				(unsigned)g_DbgObjOBSEL, (unsigned)g_DbgObjTM,
				(unsigned)g_DbgObjTS, (unsigned)g_DbgObjPriority);
			#else
			DLog("[snes-obj] regs obsel=%02X tm=%02X ts=%02X first=%u (pixel counters require SNES_DIAGNOSTICS=2)",
				(unsigned)g_DbgObjOBSEL, (unsigned)g_DbgObjTM,
				(unsigned)g_DbgObjTS, (unsigned)g_DbgObjPriority);
			#endif
			#if SNDBG_DEEP
			{
				const SnesPPURegsT *pr = m_PPU.GetRegs();
				Uint32 hOAM = SnesDbgHash32(m_PPU.GetOAM(), sizeof(SnesOAMT));
				Uint32 hVRAM = SnesDbgHash32(m_PPU.GetVramPtr(0), 0x10000);
				Uint32 hCGRAM = SnesDbgHash32(m_PPU.GetCGData(), 512);
				DLog("[snes-state] f=%u hash oam/vram/cgram=%08X/%08X/%08X regs inidisp/mode/obsel/tm/ts/setini=%02X/%02X/%02X/%02X/%02X/%02X",
					(unsigned)g_TmgFrameNo, (unsigned)hOAM,
					(unsigned)hVRAM, (unsigned)hCGRAM,
					(unsigned)(Uint8)pr->inidisp,
					(unsigned)(Uint8)pr->bgmode,
					(unsigned)(Uint8)pr->obsel, (unsigned)(Uint8)pr->tm,
					(unsigned)(Uint8)pr->ts, (unsigned)(Uint8)pr->setini);
				DLog("[snes-state] addr oam/base/first=%04X/%04X/%u vmain/vmaddr/cgadd=%02X/%04X/%04X bgsc=%02X/%02X/%02X/%02X bgnba=%02X/%02X",
					(unsigned)pr->oamaddr.w, (unsigned)pr->oamaddrlatch.w,
					(unsigned)pr->oampri.w, (unsigned)(Uint8)pr->vmain,
					(unsigned)pr->vmaddr.w, (unsigned)pr->cgadd.w,
					(unsigned)(Uint8)pr->bg1sc, (unsigned)(Uint8)pr->bg2sc,
					(unsigned)(Uint8)pr->bg3sc, (unsigned)(Uint8)pr->bg4sc,
					(unsigned)(Uint8)pr->bg12nba, (unsigned)(Uint8)pr->bg34nba);
			}
			#endif
			DLog("[snes-sync] ppu calls/lines=%u/%u dma starts=%u read=%u wrap=%u max=%u",
				(unsigned)g_DbgPPUSyncCalls, (unsigned)g_DbgPPURenderLines,
				(unsigned)g_DbgDMAStarts, (unsigned)g_DbgDMAReadBytes,
				(unsigned)g_DbgDMAWraps, (unsigned)g_DbgDMAMaxBytes);
            DLog("[snes-dma-source] large-cgram-starts=%u fixed-trap-bytes=%u",
                (unsigned)g_DbgDMALargeCGRAMStarts, (unsigned)g_DbgDMAFixedTrapBytes);
			DLog("[snes-dma] bytes oam/vram/cgram/other=%u/%u/%u/%u modes=%u/%u/%u/%u/%u/%u/%u/%u",
				(unsigned)g_DbgDMAOAMBytes, (unsigned)g_DbgDMAVRAMBytes,
				(unsigned)g_DbgDMACGRAMBytes, (unsigned)g_DbgDMAOtherBytes,
				(unsigned)g_DbgDMAModes[0], (unsigned)g_DbgDMAModes[1],
				(unsigned)g_DbgDMAModes[2], (unsigned)g_DbgDMAModes[3],
				(unsigned)g_DbgDMAModes[4], (unsigned)g_DbgDMAModes[5],
				(unsigned)g_DbgDMAModes[6], (unsigned)g_DbgDMAModes[7]);
            DLog("[snes-dma-copy] direct-vram-bytes=%u direct-oam-cgram-bytes=%u direct-wram-bytes=%u",
                 (unsigned)g_DbgMDMAZeroCopyBytes, (unsigned)g_DbgMDMAOtherZeroCopyBytes,
                 (unsigned)g_DbgMDMAWorkRAMBytes);
			DLog("[snes-hdma] bytes scroll/cgram/window-color/other=%u/%u/%u/%u",
				(unsigned)g_DbgHDMAScrollBytes,
				(unsigned)g_DbgHDMACGRAMBytes,
				(unsigned)g_DbgHDMAWindowColorBytes,
				(unsigned)g_DbgHDMAOtherBytes);
			{
				const SnesPPURegsT *pr = m_PPU.GetRegs();
				DLog("[snes-ppu] mode/tm/ts/cgw/cgad/bright=%02X/%02X/%02X/%02X/%02X/%u scroll bg1=%03X/%03X bg2=%03X/%03X bg3=%03X/%03X bg4=%03X/%03X m7=%04X/%04X latch hv/h/m7=%02X/%02X/%02X",
					(unsigned)(Uint8)pr->bgmode, (unsigned)(Uint8)pr->tm,
					(unsigned)(Uint8)pr->ts, (unsigned)(Uint8)pr->cgwsel,
					(unsigned)(Uint8)pr->cgadsub,
					(unsigned)(pr->inidisp & 0x0F),
					(unsigned)pr->bg1hofs.w, (unsigned)pr->bg1vofs.w,
					(unsigned)pr->bg2hofs.w, (unsigned)pr->bg2vofs.w,
					(unsigned)pr->bg3hofs.w, (unsigned)pr->bg3vofs.w,
					(unsigned)pr->bg4hofs.w, (unsigned)pr->bg4vofs.w,
					(unsigned)pr->m7hofs.w, (unsigned)pr->m7vofs.w,
					(unsigned)(Uint8)pr->bgofslo,
					(unsigned)(Uint8)pr->bghofslo,
					(unsigned)(Uint8)pr->m7latch);
			}
			DLog("[snes-cart] video=%s mapping=%u flags=%08X io r/w dsp=%u/%u gsu=%u/%u obc1=%u/%u cx4=%u/%u sdd1=%u/%u srtc=%u/%u",
				bPAL ? "pal" : "ntsc",
				(unsigned)(m_pRom ? m_pRom->m_eMapping : SNROM_MAPPING_NUM),
				(unsigned)(m_pRom ? m_pRom->m_Flags : 0u),
				(unsigned)g_DbgChipReads[SNDBG_CHIP_DSP],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_DSP],
				(unsigned)g_DbgChipReads[SNDBG_CHIP_GSU],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_GSU],
				(unsigned)g_DbgChipReads[SNDBG_CHIP_OBC1],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_OBC1],
				(unsigned)g_DbgChipReads[SNDBG_CHIP_CX4],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_CX4],
				(unsigned)g_DbgChipReads[SNDBG_CHIP_SDD1],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_SDD1],
				(unsigned)g_DbgChipReads[SNDBG_CHIP_SRTC],
				(unsigned)g_DbgChipWrites[SNDBG_CHIP_SRTC]);
			DLog("[snes-sdd1] dma/bytes/remaps/source-fail=%u/%u/%u/%u seg=%u/%u/%u/%u",
				(unsigned)g_DbgSDD1DmaTransfers,
				(unsigned)g_DbgSDD1DecompressedBytes,
				(unsigned)g_DbgSDD1Remaps,
				(unsigned)g_DbgSDD1SourceFailures,
				(unsigned)m_SDD1.BankSegment(0),
				(unsigned)m_SDD1.BankSegment(1),
				(unsigned)m_SDD1.BankSegment(2),
				(unsigned)m_SDD1.BankSegment(3));
			DLog("[snes-core-state] cpu pc/p/e/signal=%06X/%02X/%u/%02X spc pc/psw=%04X/%02X",
				(unsigned)(m_Cpu.Regs.rPC & 0xFFFFFFu),
				(unsigned)m_Cpu.Regs.rP, (unsigned)m_Cpu.Regs.rE,
				(unsigned)m_Cpu.uSignal, (unsigned)m_Spc.Regs.rPC,
				(unsigned)m_Spc.Regs.rPSW);
			if (m_bSA1)
			{
				const SA1State *pSA1 = m_SA1.GetState();
				const SNCpuT *pSA1Cpu = m_SA1.GetCpu();
				Uint32 uPC = pSA1Cpu->Regs.rPC & 0xFFFFFFu;
				const SNCpuBankT *pBank = &pSA1Cpu->Bank[uPC >> SNCPU_BANK_SHIFT];
				Uint8 uOpcode = pBank->pMem ? pBank->pMem[uPC] : 0xFF;
				DLog("[snes-sa1] io-rw=%u/%u pc/op/p/e/a/x/y=%06X/%02X/%02X/%u/%04X/%04X/%04X run=%u sig=%02X ticks sched/exec=%u/%u slices=%u dma run/rem/bytes/stall=%u/%u/%u/%u",
					(unsigned)g_DbgChipReads[SNDBG_CHIP_SA1],
					(unsigned)g_DbgChipWrites[SNDBG_CHIP_SA1],
					(unsigned)uPC, (unsigned)uOpcode,
					(unsigned)pSA1Cpu->Regs.rP, (unsigned)pSA1Cpu->Regs.rE,
					(unsigned)pSA1Cpu->Regs.rA.w, (unsigned)pSA1Cpu->Regs.rX.w,
					(unsigned)pSA1Cpu->Regs.rY.w, (unsigned)pSA1->Running,
					(unsigned)pSA1Cpu->uSignal,
					(unsigned)pSA1->ScheduledCycles, (unsigned)pSA1->ExecutedCycles,
					(unsigned)pSA1->ExecutionSlices, (unsigned)pSA1->DMARunning,
					(unsigned)pSA1->DMARemaining, (unsigned)pSA1->DMATransferredBytes,
					(unsigned)pSA1->DMAStallTicks);
				DLog("[snes-sa1-hot] advance/noadvance/samples=%u/%u/%u sample-cycles bus/step/irq=%llu/%llu/%llu",
					(unsigned)g_SA1SyncCalls, (unsigned)g_SA1SyncNoAdvance,
					(unsigned)g_SA1SyncSamples, (unsigned long long)g_SA1SampleBus,
					(unsigned long long)g_SA1SampleStep, (unsigned long long)g_SA1SampleIRQ);
                SnesDbgReportSA1Sync();
                SnesDbgReportSA1BWMove();
				DLog("[snes-cpu-poll] iterations vblank/iram=%u/%u",
				     (unsigned)g_SCPUPollVBlank, (unsigned)g_SCPUPollIRAM);
				DLog("[snes-cpu-poll-active] iram-reads=%u rom-wram-iterations=%u", (unsigned)g_SCPUPollIRAMExecuted, (unsigned)g_SCPUPollROM);
				DLog("[snes-cpu-poll-word] reads=%u", (unsigned)g_SCPUPollWordReads);
				DLog("[snes-sa1-paired] attempts=%u blocks=%u logical-syncs=%u reads=%u fused-ee-cycles=%llu",
				    (unsigned)g_SA1PairedAttempts,(unsigned)g_SA1PairedBlocks,(unsigned)g_SA1PairedSyncs,
				    (unsigned)g_SA1PairedReads,(unsigned long long)g_SA1PairedCycles);
#if defined(__mips__)
                DLog("[snes-sa1-status-block] candidates=%u eligible=%u blocks=%u reads=%u native-words=%u ee-cycles=%llu",
                     (unsigned)g_SA1StatusAttempts,(unsigned)g_SA1StatusEligible,
                     (unsigned)g_SA1StatusBlocks,(unsigned)g_SA1StatusReads,
                     (unsigned)g_SA1StatusNativeWords,(unsigned long long)g_SA1StatusCycles);
                { Uint32 attempts,hits,built,reads;
                  SNCPUSA1TraceStats(&attempts,&hits,&built,&reads);
                  DLog("[snes-sa1-trace] attempts=%u hits=%u built=%u replay-reads=%u",
                      (unsigned)attempts,(unsigned)hits,(unsigned)built,(unsigned)reads); }
                { Uint32 calls,hits,blocks,retired;
                  SNCPUSA1NativeStats(&calls,&hits,&blocks,&retired);
                  DLog("[snes-sa1-native] attempts=%u hits=%u compiled=%u retired=%u",
                      (unsigned)calls,(unsigned)hits,(unsigned)blocks,(unsigned)retired); }
#endif
				DLog("[snes-sa1-bus] conflict-ticks=%u dropped-events=%u",(unsigned)SNCPUSA1BusGetConflictTicks(),(unsigned)SNCPUSA1BusGetDroppedEvents());
				DLog("[snes-sa1-wordwait] retired-ticks=%llu slices=%llu",
					(unsigned long long)m_SA1.GetWordPollTicks(),
					(unsigned long long)m_SA1.GetWordPollSlices());
				DLog("[snes-sa1-idle] fast-forward-ticks=%llu sleep-slices=%llu active=%u",
					(unsigned long long)m_SA1.GetIdleFastForwardTicks(),
					(unsigned long long)m_SA1.GetIdleSleepSlices(),
					(unsigned)m_SA1.IsIdlePollSleeping());
				DLog("[snes-sa1] irq sfr/cfr/cie/sie=%02X/%02X/%02X/%02X timer h/v=%u/%u bw map-s/map-c/ctrl=%02X/%02X/%02X mmc=%02X/%02X/%02X/%02X",
					(unsigned)((pSA1->Registers[0x009] & 0x5F) | (pSA1->Registers[0x100] & 0xA0)),
					(unsigned)((pSA1->Registers[0x000] & 0x0F) | (pSA1->Registers[0x101] & 0xF0)),
					(unsigned)pSA1->Registers[0x00A], (unsigned)pSA1->Registers[0x001],
					(unsigned)(pSA1->HCounter >> 2), (unsigned)pSA1->VCounter,
					(unsigned)pSA1->Registers[0x024], (unsigned)pSA1->Registers[0x025],
					(unsigned)pSA1->Registers[0x030],
					(unsigned)pSA1->Registers[0x020], (unsigned)pSA1->Registers[0x021],
					(unsigned)pSA1->Registers[0x022], (unsigned)pSA1->Registers[0x023]);
			}
			#if SNDBG_DEEP
			{
				Uint32 uTopReg[4] = {0,0,0,0};
				Uint32 uTopCount[4] = {0,0,0,0};
				Uint32 iReg;
				for (iReg = 0; iReg < 0x40; iReg++)
				{
					Uint32 iSlot;
					for (iSlot = 0; iSlot < 4; iSlot++)
					{
						if (g_DbgPPURegWrites[iReg] > uTopCount[iSlot])
						{
							Int32 iMove;
							for (iMove = 3; iMove > (Int32)iSlot; iMove--)
							{
								uTopCount[iMove] = uTopCount[iMove - 1];
								uTopReg[iMove] = uTopReg[iMove - 1];
							}
							uTopCount[iSlot] = g_DbgPPURegWrites[iReg];
							uTopReg[iSlot] = iReg;
							break;
						}
					}
				}
				DLog("[snes-ppu-reg] top port/count=%04X/%u %04X/%u %04X/%u %04X/%u",
					(unsigned)(0x2100u + uTopReg[0]), (unsigned)uTopCount[0],
					(unsigned)(0x2100u + uTopReg[1]), (unsigned)uTopCount[1],
					(unsigned)(0x2100u + uTopReg[2]), (unsigned)uTopCount[2],
					(unsigned)(0x2100u + uTopReg[3]), (unsigned)uTopCount[3]);
			}
            if (m_bSuperFX)
                DLog("[gsu-state] cpu=%06X irq-gsu=%u timeup=%02X nmitimen=%02X sfr=%04X scmr=%02X cfgr=%02X gsu=%02X:%04X cbr=%04X",
                    (unsigned)m_Cpu.Regs.rPC,(unsigned)m_GSU.IrqPending(),
                    (unsigned)m_IO.m_Regs.timeup,(unsigned)m_IO.m_Regs.nmitimen,
                    (unsigned)m_GSU.GetStatus(),(unsigned)m_GSU.GetScreenMode(),
                    (unsigned)m_GSU.GetConfig(),(unsigned)m_GSU.GetProgramBank(),
                    (unsigned)m_GSU.GetReg(15),(unsigned)m_GSU.GetCacheBase());
			DLog("[snes-gsu] ins=%u start/stop/abort/wd=%u/%u/%u/%u max=%u cur=%u plot/rpix=%u/%u ramw=%u",
				(unsigned)gd.Instructions, (unsigned)gd.Starts,
				(unsigned)gd.Stops, (unsigned)gd.Aborts,
				(unsigned)gd.Watchdogs, (unsigned)gd.MaxJobInstructions,
				(unsigned)gd.CurrentJobInstructions, (unsigned)gd.Plots,
				(unsigned)gd.Rpix, (unsigned)gd.RamWrites);
			DLog("[snes-gsu] cache hit/miss=%u/%u branch=%u/%u jump=%u go=%u",
				(unsigned)gd.CacheHits, (unsigned)gd.CacheMisses,
				(unsigned)gd.BranchesTaken, (unsigned)gd.Branches,
				(unsigned)gd.Jumps, (unsigned)(m_GSU.IsRunning() ? 1 : 0));
			#else
			DLog("[snes-gsu] detail=off start/stop/abort/wd=%u/%u/%u/%u go=%u (use SNES_DIAGNOSTICS=2 for instruction counters)",
				(unsigned)gd.Starts, (unsigned)gd.Stops,
				(unsigned)gd.Aborts, (unsigned)gd.Watchdogs,
				(unsigned)(m_GSU.IsRunning() ? 1 : 0));
			#endif
            if (m_bSuperFX)
            {
                for (Uint32 d = 0; d < 2; ++d) {
                    const GSUMotionWindow &w = g_GSUMotion[d];
                    DLog("[snes-gsu-motion] dir=%u frames=%u slow=%u max=%u core=%llu gsu=%llu ppu=%llu retired=%llu outside=%llu fills=%llu source-end=%u",
                        (unsigned)d, (unsigned)w.frames, (unsigned)w.slow, (unsigned)w.maxTicks,
                        (unsigned long long)w.core, (unsigned long long)w.gsu,
                        (unsigned long long)w.ppu, (unsigned long long)w.retired,
                        (unsigned long long)w.outside, (unsigned long long)w.fills, (unsigned)(m_uFrame+1));
                }
                DLog("[snes-gsu-poll] native-wram-ops=%u batched=%u", (unsigned)g_GSUPollOps, (unsigned)g_GSUPollBatchedOps);
                DLog("[snes-gsu-rom-map] admitted/revoked/live=%u/%u/%u",
                    (unsigned)g_DbgGSURomMapped, (unsigned)g_DbgGSURomRevoked,
                    (unsigned)m_nGSUIdleRomPages);
                DLog("[snes-gsu-ram-map] admitted/revoked/live=%u/%u/%u",
                    (unsigned)g_DbgGSURamMapped, (unsigned)g_DbgGSURamRevoked,
                    (unsigned)m_nGSUIdleRamPages);
                DLog("[snes-gsu-sync] active/idle/batch calls=%u/%u/%u ticks=%llu/%llu/%llu",
                    (unsigned)g_DbgGSUSyncCalls[1], (unsigned)g_DbgGSUSyncCalls[0],
                    (unsigned)g_DbgGSUBatchCalls,
                    (unsigned long long)g_DbgGSUSyncTicks[1],
                    (unsigned long long)g_DbgGSUSyncTicks[0],
                    (unsigned long long)g_DbgGSUBatchTicks);
                DLog("[snes-gsu-stop-free] quanta=%u granted-clocks=%u",
                     (unsigned)g_DbgGSUStopFreeRuns, (unsigned)g_DbgGSUStopFreeClocks);
                // Report the eight most frequent sampled entry opcodes.
                // Clear selected counters here; the diagnostic window is
                // reset immediately after this report.
                Uint32 topOp[8] = {}, topCount[8] = {};
                for (Uint32 k = 0; k < 8; ++k)
                {
                    for (Uint32 op = 0; op < 256; ++op)
                        if (g_DbgGSUSampleOps[op] > topCount[k])
                        {
                            topOp[k] = op;
                            topCount[k] = g_DbgGSUSampleOps[op];
                        }
                    g_DbgGSUSampleOps[topOp[k]] = 0;
                }
                DLog("[snes-gsu-entry-sample] n=%u next-cache=%u rom-pending=%u ram-pending=%u top=%02X:%u,%02X:%u,%02X:%u,%02X:%u,%02X:%u,%02X:%u,%02X:%u,%02X:%u",
                    (unsigned)g_DbgGSUSampleCount, (unsigned)g_DbgGSUSampleCache,
                    (unsigned)g_DbgGSUSampleRom, (unsigned)g_DbgGSUSampleRam,
                    (unsigned)topOp[0], (unsigned)topCount[0], (unsigned)topOp[1], (unsigned)topCount[1],
                    (unsigned)topOp[2], (unsigned)topCount[2], (unsigned)topOp[3], (unsigned)topCount[3],
                    (unsigned)topOp[4], (unsigned)topCount[4], (unsigned)topOp[5], (unsigned)topCount[5],
                    (unsigned)topOp[6], (unsigned)topCount[6], (unsigned)topOp[7], (unsigned)topCount[7]);
                DLog("[snes-gsu-work] retired=%u",
                    (unsigned)m_GSU.WindowInstructions());
                DLog("[snes-gsu-block] enabled=%u runs=%u retired=%u loop-distance(1/2-8/9-32/other)=%u/%u/%u/%u",
                    (unsigned)SNGSU_CACHED_BLOCKS, (unsigned)m_GSU.BlockRuns(),
                    (unsigned)m_GSU.BlockInstructions(), (unsigned)g_GSULoopDistance[0],
                    (unsigned)g_GSULoopDistance[1], (unsigned)g_GSULoopDistance[2],
                    (unsigned)g_GSULoopDistance[3]);
                DLog("[snes-gsu-wide] runs=%u retired=%u store-runs=%u store-retired=%u trace-unavailable=%u trace-overflow=%u",
                     (unsigned)m_GSU.WideBlockRuns(), (unsigned)m_GSU.WideBlockInstructions(),
                     (unsigned)m_GSU.StoreBlockRuns(), (unsigned)m_GSU.StoreBlockInstructions(),
                     (unsigned)g_GSULoopTraceUnknown, (unsigned)g_GSULoopTraceOverflow);
                DLog("[snes-gsu-kernels] exact-store-runs=%u exact-store-retired=%u plot-runs=%u plot-retired=%u",
                     (unsigned)m_GSU.ExactStoreRuns(), (unsigned)m_GSU.ExactStoreInstructions(),
                     (unsigned)m_GSU.PlotBlockRuns(), (unsigned)m_GSU.PlotBlockInstructions());
#if SNGSU_TEXTURE_KERNEL
                DLog("[snes-gsu-texture] runs=%u retired=%u",
                     (unsigned)m_GSU.TextureRuns(), (unsigned)m_GSU.TextureRetired());
#endif
#if SNGSU_ROM_COPY_KERNEL
                DLog("[snes-gsu-rom-copy] runs=%u retired=%u",
                     (unsigned)m_GSU.RomCopyRuns(), (unsigned)m_GSU.RomCopyRetired());
#endif
#if SNGSU_EDGE_KERNEL
                DLog("[snes-gsu-edge] runs=%u retired=%u",
                     (unsigned)m_GSU.EdgeRuns(), (unsigned)m_GSU.EdgeRetired());
#endif
                DLog("[snes-gsu-dispatch] fused=%u fused-slow-fetch=%u outside-fetch=%u line-fills=%u",
                     (unsigned)m_GSU.FusedInstructions(), (unsigned)m_GSU.FusedSlowFetches(),
                     (unsigned)m_GSU.OutsideFetches(), (unsigned)m_GSU.LineFills());
                DLog("[snes-gsu-register-span] enabled=%u runs=%u retired=%u",
                     (unsigned)(SNGSU_REGISTER_SPAN && !SNDBG_DEEP), (unsigned)m_GSU.RegisterSpanRuns(),
                     (unsigned)m_GSU.RegisterSpanInstructions());
                DLog("[snes-gsu-jit] enabled=%u runs=%u retired=%u compiled=%u misses=%u rejected=%u emitted-words=%u",
                    (unsigned)SNGSU_JIT_ACTIVE, (unsigned)m_GSU.JitRuns(), (unsigned)m_GSU.JitRetired(),
                    (unsigned)m_GSU.JitCompiles(), (unsigned)m_GSU.JitMisses(), (unsigned)m_GSU.JitRejected(),
                    (unsigned)m_GSU.JitWords());
                DLog("[snes-gsu-jit-cost] probes=%u samples/hits=%u/%u ticks/all-hits=%llu/%llu compile-ticks=%u",
                    (unsigned)m_GSU.JitProbes(),(unsigned)m_GSU.JitSamples(),(unsigned)m_GSU.JitHitSamples(),
                    (unsigned long long)m_GSU.JitSampleTicks(),(unsigned long long)m_GSU.JitHitTicks(),
                    (unsigned)m_GSU.JitCompileTicks());
                DLog("[snes-gsu-jit-dispatch] hot=%u cold=%u throttled=%u repeat-runs=%u repeat-extra-ops=%u",
                    (unsigned)m_GSU.JitHotHits(), (unsigned)m_GSU.JitColdProbes(),
                    (unsigned)m_GSU.JitThrottled(), (unsigned)m_GSU.JitRepeatRuns(),
                    (unsigned)m_GSU.JitRepeatOps());
                DLog("[snes-gsu-jit-memory] ram-runs=%u pending-runs=%u plot-runs=%u plot-refused=%u cached-proof-hits=%u",
                    (unsigned)m_GSU.JitRamRuns(), (unsigned)m_GSU.JitPendingRuns(),
                    (unsigned)m_GSU.JitPlotRuns(), (unsigned)m_GSU.JitPlotRefused(),
                    (unsigned)m_GSU.JitValidatedHits());
#if SNGSU_JIT_ROM_REGION
                DLog("[snes-gsu-jit-rom-region] runs=%u retired=%u",
                    (unsigned)m_GSU.JitRomRegionRuns(), (unsigned)m_GSU.JitRomRegionRetired());
#endif
                DLog("[snes-gsu-jit-chain] runs=%u retired=%u compiled=%u side-exits=%u direct=%u direct-exits=%u",
                    (unsigned)m_GSU.JitChainRuns(), (unsigned)m_GSU.JitChainRetired(),
                    (unsigned)m_GSU.JitChainCompiles(), (unsigned)m_GSU.JitChainSideExits(),
                    (unsigned)m_GSU.JitDirectRuns(), (unsigned)m_GSU.JitDirectSideExits());
                Uint32 rawOp[4] = {}, rawCount[4] = {};
                for (Uint32 k = 0; k < 4; ++k)
                {
                    for (Uint32 op = 0; op < 256; ++op)
                        if (g_DbgGSUOutsideOps[op] > rawCount[k])
                        {
                            rawOp[k] = op;
                            rawCount[k] = g_DbgGSUOutsideOps[op];
                        }
                    g_DbgGSUOutsideOps[rawOp[k]] = 0;
                }
                DLog("[snes-gsu-fetch-sample] outside=%u fill=%u top=%02X:%u,%02X:%u,%02X:%u,%02X:%u",
                     (unsigned)g_DbgGSUOutsideSamples, (unsigned)g_DbgGSUFillSamples,
                     (unsigned)rawOp[0], (unsigned)rawCount[0], (unsigned)rawOp[1], (unsigned)rawCount[1],
                     (unsigned)rawOp[2], (unsigned)rawCount[2], (unsigned)rawOp[3], (unsigned)rawCount[3]);
                // Top six distinct verified byte strings, with first observed
                // guest bank/target. Print bytes in execution-address order.
                Uint32 traceCounts[64];
                for (unsigned k = 0; k < 64; ++k) traceCounts[k] = g_GSULoopTraces[k].count;
                for (unsigned row = 0; row < 6; ++row)
                {
                    unsigned best = 0;
                    for (unsigned k = 1; k < 64; ++k)
                        if (traceCounts[k] > traceCounts[best]) best = k;
                    if (!traceCounts[best]) break;
                    const GSULoopTraceSample &slot = g_GSULoopTraces[best];
                    char code[17];
                    static const char hex[] = "0123456789ABCDEF";
                    for (unsigned k = 0; k < slot.width; ++k)
                    {
                        const Uint8 byte = (Uint8)(slot.bytes >> (8 * k));
                        code[2*k] = hex[byte >> 4];
                        code[2*k+1] = hex[byte & 15];
                    }
                    code[2*slot.width] = 0;
                    DLog("[snes-gsu-trace] bytes=%s samples=%u target=%02X:%04X",
                         code, (unsigned)slot.count, (unsigned)slot.bank, (unsigned)slot.target);
                    traceCounts[best] = 0;
                }
                DLog("[snes-gsu-slice-cost] cache/ram/rom/miss samples=%u/%u/%u/%u ticks=%llu/%llu/%llu/%llu retired=%llu/%llu/%llu/%llu",
                    (unsigned)g_GSUSliceSamples[0], (unsigned)g_GSUSliceSamples[1],
                    (unsigned)g_GSUSliceSamples[2], (unsigned)g_GSUSliceSamples[3],
                    (unsigned long long)g_GSUSliceSampleTicks[0], (unsigned long long)g_GSUSliceSampleTicks[1],
                    (unsigned long long)g_GSUSliceSampleTicks[2], (unsigned long long)g_GSUSliceSampleTicks[3],
                    (unsigned long long)g_GSUSliceSampleInstructions[0], (unsigned long long)g_GSUSliceSampleInstructions[1],
                    (unsigned long long)g_GSUSliceSampleInstructions[2], (unsigned long long)g_GSUSliceSampleInstructions[3]);
#if SNDBG_DEEP
                const SNGSUProfile &profile = m_GSU.GetProfile();
                static const char *const stageNames[GSU_PROF_COUNT] = {
                    "alu", "flow", "ram-form", "rom-form", "pixel", "other",
                    "cache-slow", "event", "pixel-flush", "word-store", "block"
                };
                for (unsigned stage = 0; stage < GSU_PROF_COUNT; ++stage)
                {
                    const SNGSUProfileBucket &b = profile.stage[stage];
                    DLog("[snes-gsu-stage] name=%s calls=%u samples=%u ticks=%llu",
                         stageNames[stage], (unsigned)b.calls, (unsigned)b.samples,
                         (unsigned long long)b.ticks);
                }
                // Exact opcode counts, including pairs and collapsed loops.
                Uint32 histogram[256];
                memcpy(histogram, profile.opcode, sizeof(histogram));
                Uint32 total = 0;
                for (unsigned op = 0; op < 256; ++op) total += histogram[op];
                DLog("[snes-gsu-opcode-total] retired=%u", (unsigned)total);
                for (unsigned row = 0; row < 4; ++row)
                {
                    unsigned op[4] = {}, count[4] = {};
                    for (unsigned k = 0; k < 4; ++k)
                    {
                        for (unsigned j = 0; j < 256; ++j)
                            if (histogram[j] > count[k]) { op[k] = j; count[k] = histogram[j]; }
                        histogram[op[k]] = 0;
                    }
                    DLog("[snes-gsu-opcode-top] %02X:%u,%02X:%u,%02X:%u,%02X:%u",
                         op[0], count[0], op[1], count[1], op[2], count[2], op[3], count[3]);
                }
#endif
                for (Uint32 k = 0; k < 2; ++k)
                {
                    Uint32 opTop[4] = {}, countTop[4] = {};
                    for (Uint32 i = 0; i < 4; ++i)
                    {
                        for (Uint32 op = 0; op < 256; ++op)
                            if (g_DbgGSUPairOps[k][op] > countTop[i])
                            {
                                opTop[i] = op;
                                countTop[i] = g_DbgGSUPairOps[k][op];
                            }
                        g_DbgGSUPairOps[k][opTop[i]] = 0;
                    }
                    DLog("[snes-gsu-next] entry=%02X cached-byte=%02X:%u,%02X:%u,%02X:%u,%02X:%u",
                        k ? 0x3C : 0xD1,
                        (unsigned)opTop[0], (unsigned)countTop[0],
                        (unsigned)opTop[1], (unsigned)countTop[1],
                        (unsigned)opTop[2], (unsigned)countTop[2],
                        (unsigned)opTop[3], (unsigned)countTop[3]);
                }

            }
			SnesDbgResetWindow();
			m_GSU.ClearDiagWindow();
		}
		g_DbgCaptureActive = FALSE;
		g_DbgCaptureReasons = 0;
		// Cycles after the core timing cutoff, including capture/report work.
		g_DbgFrameReportCycles += ProfCtrGetCycle() - g_TmgFrameStart - cyc;
	}
#endif

	m_uFrame++;
}

Int32 SnesSystem::GetSRAMBytes()
{
    if (!m_pRom)
        return 0;

    Uint32 bytes = m_uSramSize;
    if (m_pRom->m_Flags & SNROM_FLAG_SPC7110_RTC)
        bytes += SNSPC7110::RTC4513::BatteryBytes;
    if (m_bSRTC)
        bytes += SNSRTC::BatteryBytes;
    return (Int32)bytes;
}

Uint8 *SnesSystem::GetSRAMData()
{
    return GetSRAMBytes() > 0 ? m_SRam : NULL;
}

void SnesSystem::RestoreBatteryClock()
{
    if (m_bSRTC)
        m_SRTC.RestoreBattery(m_SRam + m_uSramSize);
}

const char *SnesSystem::GetString(StringE eString)
{
	switch(eString)
	{
		case STRING_SHORTNAME:
			return (char *)"SNES";
		case STRING_FULLNAME:
			return (char *)"Super Nintendo";
		case STRING_SRAMEXT:
			return (char *)"srm";
		case STRING_STATEEXT:
			return (char *)"sns";
		default:
			return NULL;
	}
}

#ifdef SNES_DEBUG

/*static*/
const char *SnesSystem::GetRegName(Uint32 uAddr)
{
    uAddr &= 0xFFFF;

    switch (uAddr)
    {
    case 0x2134: return (char *)"mpyl";
    case 0x2135: return (char *)"mpym";
    case 0x2136: return (char *)"mpyh";
    case 0x2137: return (char *)"slhv";
    case 0x2138: return (char *)"oam";
    case 0x2139: return (char *)"vmdatal";
    case 0x213a: return (char *)"vmdatah";
    case 0x213b: return (char *)"cgdata";
    case 0x213c: return (char *)"ophct";
    case 0x213d: return (char *)"opvct";
    case 0x213e: return (char *)"stat77";
    case 0x213f: return (char *)"stat78";
    case 0x2140: return (char *)"apui00";
    case 0x2141: return (char *)"apui01";
    case 0x2142: return (char *)"apui02";
    case 0x2143: return (char *)"apui03";

    case 0x2180: return (char *)"WMDATA";
    case 0x2181: return (char *)"WMADDL";
    case 0x2182: return (char *)"WMADDM";
    case 0x2183: return (char *)"WMADDH";

    case 0x4016:	return (char *)"ser0";
    case 0x4017:	return (char *)"ser1";

    case 0x4200:	return (char *)"nmitimen";
    case 0x4201:	return (char *)"wrio";
    case 0x4202:	return (char *)"wrmpya";
    case 0x4203:	return (char *)"wrmpyb";
    case 0x4204:	return (char *)"wrdivl";
    case 0x4205:	return (char *)"wrdivh";
    case 0x4206:	return (char *)"wrdivb";
    case 0x4207:	return (char *)"htmel";
    case 0x4208:	return (char *)"htmeh";
    case 0x4209:	return (char *)"vtmel";
    case 0x420A:	return (char *)"vtmeh";
    case 0x420B:	return (char *)"mdmaen";
    case 0x420C:    return (char *)"hdmaen";
    case 0x420D:	return (char *)"memsel";

    case 0x4210:	return (char *)"RDNMI";
    case 0x4211:	return (char *)"TIMEUP";
    case 0x4212:	return (char *)"HVBJOY";
    case 0x4213:	return (char *)"RDIO";
    case 0x4214:	return (char *)"RDDIVL";
    case 0x4215:	return (char *)"RDDIVH";
    case 0x4216:	return (char *)"RDMPYL";
    case 0x4217:	return (char *)"RDMPYH";
    case 0x4218:	return (char *)"JOY1L";
    case 0x4219:	return (char *)"JOY1H";
    case 0x421A:	return (char *)"JOY2L";
    case 0x421B:	return (char *)"JOY2H";
    case 0x421C:	return (char *)"JOY3L";
    case 0x421D:	return (char *)"JOY3H";
    case 0x421E:	return (char *)"JOY4L";
    case 0x421F:	return (char *)"JOY4H";

    default:
        switch (uAddr & 0x430F)
        {
        case 0x4300:  return (char *)"dmapx";
        case 0x4301:  return (char *)"bbadx";
        case 0x4302:  return (char *)"a1txl";
        case 0x4303:  return (char *)"a1txh";
        case 0x4304:  return (char *)"a1bx";
        case 0x4305:  return (char *)"dasxl";
        case 0x4306:  return (char *)"dasxh";
        case 0x4307:  return (char *)"dasbx";
        case 0x4308:  return (char *)"a2axl";
        case 0x4309:  return (char *)"a2axh";
        case 0x430A:  return (char *)"ntlrx";
        }
        return SnesPPU::GetRegName(uAddr);
    }
}

#endif
