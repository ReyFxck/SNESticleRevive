/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 *
 * Description:
 *   Declares the sngsu interface for the SNES emulation core.
 */

/*
 * sngsu.h - SuperFX / GSU coprocessor (Graphic Support Unit)
 *
 * RISC-like 16-bit CPU usado por Star Fox, Yoshi's Island, Stunt Race FX,
 * Doom, etc.  Implementacao clean-room a partir da documentacao publica
 * (nocash fullsnes, sneslab, nesdev) -- nenhum codigo de emulador foi
 * copiado. Projeto sob GPLv3-or-later (veja LICENSE).
 *
 * O core cobre o conjunto de opcodes, registradores, cache de codigo,
 * prefetch de ROM e o caminho grafico PLOT/RPIX. A temporizacao ainda e'
 * aproximada no scheduler do SNES, mas a semantica funcional e' mantida
 * separada para poder ser validada pela bancada host-side.
 *
 * Referencia de registradores (fullsnes):
 *   $3000-$301F  R0-R15 (16-bit; R15=PC; escrever $301F dispara GO)
 *   $3030/$3031  SFR (Z,CY,S,OV,GO,R, ALT1,ALT2,IL,IH,B, IRQ)
 *   $3034 PBR    Program Bank   $3036 ROMBR (R)   $303C RAMBR (R)
 *   $3037 CFGR   $3038 SCBR     $3039 CLSR        $303A SCMR
 *   $303B VCR    (versao: 01h=MC1, 04h=GSU2)      $303E/$303F CBR (cache base)
 *   $3100-$32FF  cache RAM (512 bytes)
 */
#ifndef _SNGSU_H
#define _SNGSU_H
#include <stddef.h>
#include <string.h>
#define SNGSU_LAZY_ZS 1
#define SNGSU_BOUND_CODE 1
#ifndef SNGSU_REGISTER_SPAN
#define SNGSU_REGISTER_SPAN 0
#endif
#ifndef SNGSU_EDGE_KERNEL
#define SNGSU_EDGE_KERNEL 0
#endif
#ifndef SNGSU_ROM_COPY_KERNEL
#define SNGSU_ROM_COPY_KERNEL 0
#endif
#ifndef SNGSU_TEXTURE_KERNEL
#define SNGSU_TEXTURE_KERNEL 1
#endif
#ifndef SNGSU_ISLAND_KERNEL
#define SNGSU_ISLAND_KERNEL 1
#endif
#ifndef SNGSU_LDW_KERNEL
#define SNGSU_LDW_KERNEL 1
#endif
#ifndef SNGSU_DOOM_PLOT_KERNEL
#define SNGSU_DOOM_PLOT_KERNEL 1
#endif
#ifndef SNGSU_FILL_EDGE_KERNEL
#define SNGSU_FILL_EDGE_KERNEL 1
#endif
#ifndef SNGSU_PLOT_SPAN_KERNEL
#define SNGSU_PLOT_SPAN_KERNEL 1
#endif
#ifndef SNGSU_LDW_FINAL
#define SNGSU_LDW_FINAL 1
#endif
#ifndef SNGSU_DOOM_FINAL
#define SNGSU_DOOM_FINAL 1
#endif
#ifndef SNGSU_ISLAND_ENTRY
#define SNGSU_ISLAND_ENTRY 1
#endif
#ifndef SNGSU_CACHED_BLOCKS
#define SNGSU_CACHED_BLOCKS 1
#endif

#include "types.h"
#include "sndbglog.h"


#ifndef SNGSU_LOCAL_PIPELINE
#define SNGSU_LOCAL_PIPELINE 0
#endif
#ifndef SNGSU_JIT
#define SNGSU_JIT 0
#endif
#ifndef SNGSU_JIT_FORCE
#define SNGSU_JIT_FORCE 0
#endif
#ifndef SNGSU_JIT_AGG
#define SNGSU_JIT_AGG 0
#endif
#if SNGSU_JIT_AGG
#error Approximate Super FX scheduling is not supported by Revive
#endif
#ifndef SNGSU_JIT_FULL
#define SNGSU_JIT_FULL 0
#endif
#ifndef SNGSU_JIT_FULL_TERMINAL
#define SNGSU_JIT_FULL_TERMINAL (SNGSU_JIT_FULL?127:0)
#endif
#ifndef SNGSU_JIT_TEST
#define SNGSU_JIT_TEST 0
#endif
#if SNGSU_JIT_FORCE && !SNGSU_JIT_TEST
#error SNGSU_JIT_FORCE is only for host tests
#endif
#if SNGSU_JIT && !SNDBG_DEEP && ((CODE_PLATFORM == CODE_PS2 && defined(__mips__)) || SNGSU_JIT_TEST)
#define SNGSU_JIT_ACTIVE 1
#else
#define SNGSU_JIT_ACTIVE 0
#endif

#if SNDBG_LOG
struct SNGSUDiagT
{
    Uint32 Instructions;
    Uint32 Starts;
    Uint32 Stops;
    Uint32 Aborts;
    Uint32 Watchdogs;
    Uint32 CurrentJobInstructions;
    Uint32 MaxJobInstructions;
    Uint32 Plots;
    Uint32 Rpix;
    Uint32 CacheHits;
    Uint32 CacheMisses;
    Uint32 RamWrites;
    Uint32 Branches;
    Uint32 BranchesTaken;
    Uint32 Jumps;
};
#endif

#if SNDBG_DEEP
// Inclusive host-cycle samples. Calls are exact; ticks cover only samples.
enum SNGSUProfileStage
{
    GSU_PROF_ALU, GSU_PROF_FLOW, GSU_PROF_RAM_OP, GSU_PROF_ROM_OP,
    GSU_PROF_PIXEL_OP, GSU_PROF_OTHER_OP, GSU_PROF_CACHE_SLOW,
    GSU_PROF_EVENT, GSU_PROF_PIXEL_FLUSH, GSU_PROF_WORD_STORE,
    GSU_PROF_BLOCK, GSU_PROF_COUNT
};
struct SNGSUProfileBucket
{
    Uint32 calls, samples;
    Uint64 ticks;
};
struct SNGSUProfile
{
    SNGSUProfileBucket stage[GSU_PROF_COUNT];
    Uint32 opcode[256];
};
#endif

class SNGSU
{
public:
    SNGSU();

    // Conecta os buffers de Game Pak ROM/RAM (propriedade do SnesSystem).
    void  SetMemory(Uint8 *pRom, Uint32 uRomSize, Uint8 *pRam, Uint32 uRamSize);

    // Configura a revisao exposta em VCR. O valor sobrevive a Reset():
    // 01h = Mario Chip 1 (Star Fox/Starwing), 04h = GSU2.
    void  SetVersion(Uint8 uVersion);

    void  Reset();

    // Fixed-width guest-only snapshot. Host pointers, proof caches,
    // executable memory and diagnostic counters are deliberately excluded.
    static constexpr Uint32 StateBytes = 1024;
    void SaveState(Uint8 *out) const;
    Bool ValidateState(const Uint8 *in) const;
    Bool RestoreState(const Uint8 *in);

    // --- Acesso do lado SNES aos registradores/cache ($3000-$34FF) ---
    // uOffset = endereco & 0x3FFF (ja relativo a $3000? nao: passamos o
    // endereco baixo 0x3000-0x34FF e tratamos os espelhos aqui).
    Uint8 ReadReg (Uint16 uAddrLow);          // uAddrLow = endereco & 0xFFFF
    void  WriteReg(Uint16 uAddrLow, Uint8 uData);

    // --- Acesso do lado SNES a Game Pak ROM/RAM (arbitragem via SCMR) ---
    // Quando o SNES tem o barramento (RON/RAN=0) ele le direto; durante a
    // execucao do GSU esses acessos devolvem open-bus aproximado.
    Bool  SnesCanAccessRom() const;           // RON bit do SCMR
    Bool  SnesCanAccessRam() const;           // RAN bit do SCMR
    // Drena escritas GSU pendentes antes de o S-CPU observar a Game Pak RAM.
    // Inline gate: most S-CPU SRAM traps have no buffered GSU write.
    void  SyncSharedRam() { if (m_RamDelay > 0) SyncRamBuffer(); }

    // Executa o GSU por quantidade de instrucoes (harness legado).
    void  Run(Int32 nInstructions);
    void  RunCycles(Int32 nClocks); // master-clock budget; CLSR scales individual costs
    // Advance complete GO poll loops, stopping at the first CPU opcode
    // boundary that observes STOP. Returns retired CPU opcodes (1..3*loops).
    Int32 RunGoPollBatch(Int32 loops, Int32 load, Int32 alu, Int32 branch);
    // Span may start at any of the three opcodes and end at any boundary.
    // Optional precomputed master span from the scheduler (same boundaries).
    Int32 RunGoPollSpan(Int32 count, Int32 first, Int32 load, Int32 alu, Int32 branch,
                        Int32 knownMasterSpan = -1, Int32 debtClocks = 0,
                        Int32 capClocks = -1);
    // Yoshi-style 16-bit BIT $3030 poll. Ops are LDA(0), BIT(1), BNE(2),
    // then BIT/BNE; the span always ends on a BIT. Returns master clocks
    // consumed through that BIT and whether its low-byte read saw GO set.
    Int32 RunBitPollSpan(Int32 count, Int32 first, Int32 lda, Int32 bit,
                         Int32 branch, Int32 ioCycle, Int32 knownMasterSpan,
                         Bool *observedGo, Int32 debtClocks = 0,
                         Int32 capClocks = -1);
    // Whole-iteration GO poll span (counter/JSR poll shapes): each
    // iteration ends on its BNE, so STOP is observed only by an
    // iteration's SFR read (readOffsets[i] from iteration start, -1 if
    // that read already happened before the span). Returns iterations
    // completed, including the exit iteration when *observedStop.
    Int32 RunPollIterationSpan(const Int32 *iterCosts,
                               const Int32 *readOffsets, Int32 iters,
                               Bool *observedStop, Int32 debtClocks = 0,
                               Int32 capClocks = -1);
    // Code fetch, data transfers and ALU latency already use the
    // 21.4 MHz master-clock domain (CLSR=0: cached fetch=2, ROM/RAM=6).
    // Dividing the incoming budget by two would apply CLSR twice.
    void RunMasterCycles(Int32 clocks)
    {
        if (clocks <= 0) return;
        // Budget debt from a previous instruction is paid before the
        // next instruction can begin. No event advances during debt.
        const Int32 budget = m_nCycleBudget + clocks;
        if (budget <= 0) m_nCycleBudget = budget;
        else if (m_bGo) RunActiveBudget(budget);
        else if (!HasBusEvents()) {
            // Idle, with no pending bus event: exactly the same accounting
            // as AdvanceClocks(budget), without an out-of-line call.
            m_LastStepClocks += budget;
            m_nCycleBudget = 0;
        } else RunIdleBudget(budget);
    }

    // Conservative lower bound before any STOP/IRQ can begin, based
    // only on live cached LOOP bytes. The scheduler may run the S-CPU
    // up to this horizon; any GSU register write aborts that quantum.
    // Cheap negative admission before paying a call or a line-clock read.
    Bool MayHaveStopFreeLoop() const {
        return (Uint16)(m_R[15] - m_R[13]) <= 3 &&
               (Uint16)(m_R[12] - 1) >= 3;
    }
    Int32 StopFreeClocks() const;
    Bool  IsRunning() const { return m_bGo; }
    // IRQ pendente para o SNES (set on STOP, a menos que mascarado em CFGR).
    Bool  IrqPending() const { return m_bIrq; }

    // Side-effect-free diagnostic snapshot. Never read SFR high to inspect IRQ.
    Uint16 GetStatus() const { return (Uint16)(ReadStatusLow() | (SfrHigh() << 8)); }
    // $3030 has no read side effects. Native GO poll tails can expose
    // the exact SFR directly without re-decoding a general MMIO address.
    Uint8 ReadStatusLow() const
    {
        return (Uint8)((FlagZ() ? 0x02 : 0) | (m_bCY ? 0x04 : 0) |
                       (FlagS() ? 0x08 : 0) | (m_bOV ? 0x10 : 0) |
                       (m_bGo ? 0x20 : 0) | (m_bRomRead ? 0x40 : 0));
    }
    Uint8 GetProgramBank() const { return m_PBR; }
    Uint8 GetRomBank() const { return m_ROMBR; }
    Uint8 GetRamBank() const { return m_RAMBR; }
    Uint8 GetScreenMode() const { return m_SCMR; }
    Uint8 GetClockSelect() const { return m_CLSR; }
    Uint8 GetConfig() const { return m_CFGR; }
    Uint16 GetCacheBase() const { return m_CBR; }
    Uint8 GetPipeline() const { return m_Pipeline; }

    // --- helpers expostos para o harness de teste host-side ---
    Uint16 GetReg(Int32 i) const { return m_R[i & 15]; }
    void   SetReg(Int32 i, Uint16 v) { m_R[i & 15] = v; }

#if SNDBG_LOG
    const SNGSUDiagT &GetDiag() const { return m_Diag; }
    void ClearDiagWindow();
    // Diagnostic-only observation of the *next* fetch, not a cache access.
    Bool SampleNextCacheHit() const
    {
        const Uint16 offset = (Uint16)(m_R[15] - m_CBR);
        return offset < 512 && (m_CacheValid & (1u << (offset >> 4)));
    }
    // Caller has already checked SampleNextCacheHit().
    Bool SampleNextOutsideCache() const { return (Uint16)(m_R[15] - m_CBR) >= 512; }
    Uint8 SampleNextCachedByte() const { return m_Cache[(Uint16)(m_R[15] - m_CBR)]; }
#if SNDBG_DEEP
    const SNGSUProfile &GetProfile() const { return m_Profile; }
#endif
    // Read-only diagnostics for the next cache line and loop target.
    Uint16 SampleLoopDistance() const { return (Uint16)(m_R[15] - m_R[13]); }
    // Validated physical trace bytes; never read ROM/RAM or fill cache.
    Uint8 SampleLoopTrace(Uint8 *bytes) const
    {
        if (m_Pipeline != 0xd1 && m_Pipeline != 0x3c) return 0;
        const Uint16 anchor = (Uint16)(m_R[15] - 1 - m_R[13]);
        const Uint32 branch = (Uint32)anchor + (m_Pipeline == 0xd1);
        if (branch > 6) return 0;
        const Uint32 width = branch + 2;
        const Uint32 off = (Uint16)(m_R[13] - m_CBR);
        if (off >= 512 || off + width > 512) return 0;
        const Uint32 mask = (1u << (off >> 4)) | (1u << ((off + width - 1) >> 4));
        if ((m_CacheValid & mask) != mask || m_Cache[off + anchor] != m_Pipeline ||
            m_Cache[off + branch] != 0x3c) return 0;
        for (Uint32 i = 0; i < width; ++i) bytes[i] = m_Cache[off + i];
        return (Uint8)width;
    }
    Uint32 BlockInstructions() const { return m_BlockInstructions; }
    Uint32 BlockRuns() const { return m_BlockRuns; }
    Uint32 WideBlockInstructions() const { return m_WideBlockInstructions; }
    Uint32 WideBlockRuns() const { return m_WideBlockRuns; }
    Uint32 StoreBlockInstructions() const { return m_StoreBlockInstructions; }
    Uint32 StoreBlockRuns() const { return m_StoreBlockRuns; }
    Uint32 ExactStoreInstructions() const { return m_ExactStoreInstructions; }
#if SNGSU_TEXTURE_KERNEL
    Uint32 TextureRuns() const { return m_TextureRuns; }
    Uint32 TextureRetired() const { return m_TextureRetired; }
#endif
#if SNGSU_ISLAND_KERNEL
    Uint32 IslandRuns() const { return m_IslandRuns; }
    Uint32 IslandRetired() const { return m_IslandRetired; }
    Uint32 IslandEntryRuns() const { return m_IslandEntryRuns; }
    Uint32 IslandEntryRetired() const { return m_IslandEntryRetired; }
#endif
#if SNGSU_LDW_KERNEL
    Uint32 LdwRuns() const { return m_LdwRuns; }
    Uint32 LdwRetired() const { return m_LdwRetired; }
#endif
#if SNGSU_DOOM_PLOT_KERNEL
    Uint32 DoomPlotRuns() const { return m_DoomPlotRuns; }
    Uint32 DoomPlotRetired() const { return m_DoomPlotRetired; }
#endif
#if SNGSU_FILL_EDGE_KERNEL
    Uint32 FillEdgeRuns() const { return m_FillEdgeRuns; }
    Uint32 FillEdgeRetired() const { return m_FillEdgeRetired; }
#endif
#if SNGSU_PLOT_SPAN_KERNEL
    Uint32 PlotSpanRuns() const { return m_PlotSpanRuns; }
    Uint32 PlotSpanRetired() const { return m_PlotSpanRetired; }
#endif
#if SNGSU_ROM_COPY_KERNEL
    Uint32 RomCopyRuns() const { return m_RomCopyRuns; }
    Uint32 RomCopyRetired() const { return m_RomCopyRetired; }
#endif
#if SNGSU_EDGE_KERNEL
    Uint32 EdgeRuns() const { return m_EdgeRuns; }
    Uint32 EdgeRetired() const { return m_EdgeRetired; }
#endif
    Uint32 ExactStoreRuns() const { return m_ExactStoreRuns; }
    Uint32 PlotBlockInstructions() const { return m_PlotBlockInstructions; }
    Uint32 PlotBlockRuns() const { return m_PlotBlockRuns; }
    Uint32 JitRuns() const { return m_JitRuns; }
    Uint32 JitRetired() const { return m_JitRetired; }
    Uint32 JitCompiles() const { return m_JitCompiles; }
    Uint32 JitMisses() const { return m_JitMisses; }
    Uint32 JitRejected() const { return m_JitRejected; }
    Uint32 JitWords() const { return m_JitWords; }
    Uint32 JitProbes() const { return m_JitProbes; }
    Uint32 JitHotHits() const { return m_JitHotHits; }
    Uint32 JitColdProbes() const { return m_JitColdProbes; }
    Uint32 JitThrottled() const { return m_JitThrottled; }
    Uint32 JitRepeatRuns() const { return m_JitRepeatRuns; }
    Uint32 JitRepeatOps() const { return m_JitRepeatOps; }
#if SNGSU_JIT_ROM_REGION
    Uint32 JitRomRegionRuns() const { return m_JitRomRegionRuns; }
    Uint32 JitRomRegionRetired() const { return m_JitRomRegionRetired; }
#endif
    Uint32 JitRamRuns() const { return m_JitRamRuns; }
    Uint32 JitPendingRuns() const { return m_JitPendingRuns; }
    Uint32 JitPlotRuns() const { return m_JitPlotRuns; }
    Uint32 JitPlotRefused() const { return m_JitPlotRefused; }
    Uint32 JitValidatedHits() const { return m_JitValidatedHits; }
    Uint32 JitChainRuns() const { return m_JitChainRuns; }
    Uint32 JitChainRetired() const { return m_JitChainRetired; }
    Uint32 JitChainCompiles() const { return m_JitChainCompiles; }
#if SNGSU_JIT_ACTIVE
    Uint32 JitChainSideExits() const { return m_JitChainSideExits; }
    Uint32 JitDirectRuns() const { return m_JitDirectRuns; }
    Uint32 JitDirectSideExits() const { return m_JitDirectSideExits; }
#else
    Uint32 JitChainSideExits() const { return 0; }
    Uint32 JitDirectRuns() const { return 0; }
    Uint32 JitDirectSideExits() const { return 0; }
#endif
    Uint32 JitSamples() const { return m_JitSamples; }
    Uint32 JitHitSamples() const { return m_JitHitSamples; }
    Uint32 JitCompileTicks() const { return m_JitCompileTicks; }
    Uint64 JitSampleTicks() const { return m_JitSampleTicks; }
    Uint64 JitHitTicks() const { return m_JitHitTicks; }
    Uint32 JitShortParks() const { return m_JitShortParks; }
    Uint32 JitGuardParks() const { return m_JitGuardParks; }
    Uint32 JitTerminalRuns() const { return m_JitTerminalRuns; }
    Uint32 JitRunBucket(Uint32 i) const { return m_JitRunBuckets[i&7]; }
    Uint32 StepCalls() const { return m_StepCalls; }
    Uint32 StepOpcode(Uint32 op) const { return m_StepOpcode[op & 255]; }
    Uint32 StepPrefix(Uint32 p) const { return m_StepPrefix[p & 7]; }
#if SNESTICLE_ROMLAB
    // Excess-instruction audit (host romlab only; never in the EE build).
    Uint32 AuditTrans(Uint32 prev, Uint32 op) const { return m_AuditTrans[(prev&255)*256+(op&255)]; }
    Uint32 AuditPc(Uint32 pc) const { return m_AuditPc[pc&0xFFFF]; }
    Uint32 AuditPcOp(Uint32 pc) const { return m_AuditPcOp[pc&0xFFFF]; }
    Uint32 Audit(Uint32 i) const { return m_Audit[i&63]; }
    Uint32 Pat(Uint32 i) const { return m_Pat[i&63]; }
#endif
    Uint32 RunActiveCalls() const { return m_RunActiveCalls; }
    Uint32 RegisterSpanInstructions() const { return m_RegisterSpanInstructions; }
    Uint32 RegisterSpanRuns() const { return m_RegisterSpanRuns; }
    Uint32 FusedInstructions() const { return m_FusedInstructions; }
    Uint32 FusedSlowFetches() const { return m_FusedSlowFetches; }
    Uint32 OutsideFetches() const { return m_OutsideFetches; }
    Uint32 LineFills() const { return m_LineFills; }
    Uint32 WindowInstructions() const { return m_DiagRetiredBase + m_Runaway; }
    Bool SampleRomPending() const { return m_RomDelay > 0; }
    Bool SampleRamPending() const { return m_RamDelay > 0; }
    Int32 CycleBudget() const { return m_nCycleBudget; }
#endif
    // Pending bus events gate the idle-sync skip in snes.cpp; these must
    // exist in the no-logs build too (Sample* above are diag-only).
    Bool RomPending() const { return m_RomDelay > 0; }
    Bool RamPending() const { return m_RamDelay > 0; }

private:
    // ---- estado de CPU ----
    Uint16 m_R[16];          // R0-R15 (R15 = PC)

    // flags do SFR
    // Low 16 bits encode zero, sign bit encodes S independently.
    // Normal word/byte ALU results need only one sign-extended store.
    Int32  m_ZS;
    Bool   m_bCY, m_bOV;
    Bool   FlagZ() const { return (Uint16)m_ZS == 0; }
    Bool   FlagS() const { return m_ZS < 0; }
    void   WriteZS(Bool z, Bool sign)
    {
        m_ZS = (sign ? (-2147483647 - 1) : 0) | (z ? 0 : 1);
    }
    Bool   m_bGo;                      // bit 5 (rodando)
    Bool   m_bRomRead;                 // bit 6 (lendo ROM via R14)
    Bool   m_bIL, m_bIH;               // bits 10-11 (internos)
    Bool   m_bIrq;                     // bit 15

    // Group reset-together prefix bytes for a single aligned EE word
    // store plus the WITH latch. No change to the emulated SFR encoding.
    alignas(8) Uint8 m_Sreg;
    Uint8  m_Dreg;
    Bool   m_bAlt1, m_bAlt2;           // bits 8-9 (prefixos)
    Bool   m_bB;                       // bit 12 (prefixo WITH)
    Uint8  m_PrefixPad[3];             // ResetPrefix clears all 8 with one sd

    // bancos / config
    Uint8  m_PBR;            // program bank
    Uint8  m_ROMBR;          // rom data bank
    Uint8  m_RAMBR;          // ram data bank (0 -> $70, 1 -> $71)
    Uint8  m_CFGR;           // config (IRQ mask bit7, multiplier speed bit5)
    Uint8  m_SCBR;           // screen base
    Uint8  m_CLSR;           // clock select
    Uint8  m_SCMR;           // screen mode (RON bit4, RAN bit3, height, md)
    Uint8  m_VCR;            // version code register (read-only)
    Uint8  m_ConfigVCR;      // revisao escolhida pelo cartucho; persiste Reset
    Uint16 m_CBR;            // cache base register

    // buffers de prefetch/IO
    Uint8  m_RomBuffer;      // byte pre-lido de ROM[ROMBR:R14]
    Bool   m_RomBufValid;
    Uint8  m_RomPendingBank;
    Uint16 m_RomPendingAddr;
    // Buffer de escrita de Game Pak RAM: uma escrita pendente pode concluir
    // enquanto o GSU executa instrucoes seguintes, inclusive apos STOP.
    Bool   m_RamBufValid;
    // Put the validity byte before the aligned delay pair. Both counters
    // remain independent in the guest snapshot and native emitter.
    alignas(4) Int16 m_RomDelay;
    Int16  m_RamDelay;
    Bool HasBusEvents() const
    {
        static_assert(offsetof(SNGSU, m_RomDelay) % 4 == 0, "unaligned bus delays");
        static_assert(offsetof(SNGSU, m_RamDelay) == offsetof(SNGSU, m_RomDelay) + 2,
                      "noncontiguous bus delays");
        Uint32 delays;
#if defined(__mips__) && CODE_PLATFORM == CODE_PS2 && defined(__GNUC__)
        // GCC's R5900 backend can expand even an assume-aligned memcpy
        // into byte copies through a stack temporary. The aligned EE
        // word includes both halfwords; describe both as memory inputs
        // so the compiler observes either counter's latest value.
        __asm__("lw %0, %1" : "=r"(delays) :
                "m"(m_RomDelay), "m"(m_RamDelay));
#else
        const Uint8 *bytes = reinterpret_cast<const Uint8 *>(this) +
                             offsetof(SNGSU, m_RomDelay);
        memcpy(&delays, bytes, sizeof(delays));
#endif
        return delays != 0;
    }
    Uint32 m_RamPendingAddr;
    Uint8  m_RamPendingData;
    Int32  m_PipelineFetchClocks; // custo do byte atualmente no pipeline
    Int32  m_LastStepClocks; // clocks consumidos pela instrucao atual
    Int32  m_nCycleBudget;   // saldo temporal; negativo preserva overshoot entre sincronizacoes
    Uint8  m_LastClockSelect; // legacy layout; no scheduler clock conversion
    Uint8  m_MasterClockRemainder; // legacy layout; budgets are integer master clocks

    // One-shot long-job diagnostic. Execution is bounded by Run's slice,
    // so this counter never forces STOP or an emulated interrupt.
    Uint32 m_Runaway;
    Bool   m_WatchdogReported; // uma unica captura por Reset, somente em erro


#if SNDBG_LOG
    SNGSUDiagT m_Diag;
#endif

    // Pipeline real de 1 byte do GSU. R15 aponta para o proximo byte a ser
    // prebuscado; m_Pipeline guarda o byte que sera executado agora. Escrever
    // R15 aplica um bias interno de -1 antes do incremento de aposentadoria
    // da instrucao. Este modelo reproduz inclusive delay slots partidos
    // (opcode na origem e operandos no destino do salto).
    Uint8  m_Pipeline;
    Bool   m_PCModified; // retained for state layout; always false at retirement

    // ultimo endereco de RAM acessado (para SBK)
    Uint16 m_LastRamAddr;

    // --- graficos (PLOT / pixel cache) ---
    Uint8  m_Color;            // registrador COLOR
    Uint8  m_POR;              // Plot Option Register (via CMODE): bit0 transp,
                               // bit1 dither, bit2 high-nibble, bit3 freeze-high,
                               // bit4 obj-mode
    // O silicio possui dois buffers de uma linha de 8 pixels. O primario
    // recebe PLOT e o secundario guarda o bloco anterior ate chegar a RAM.
    alignas(8) Uint8 m_PixColor[2][8]; // both rows support one aligned 64-bit load
    Uint8  m_PixFlags[2];
    Uint16 m_PixOffset[2];     // (Y << 5) + (X >> 3); FFFFh = vazio

    // cache de codigo (512 bytes) em $3100-$32FF
    alignas(16) Uint8 m_Cache[512];
    Uint32 m_CacheValid;       // uma flag por linha de 16 bytes

    // memoria do cartucho (nao e' nossa)
    Uint8 *m_pRom;  Uint32 m_uRomSize;  Uint32 m_uRomMask;
    Uint8 *m_pRam;  Uint32 m_uRamSize;  Uint32 m_uRamMask;
    // Derived host bindings, rebuilt only when cartridge memory changes.
    // Not part of emulated state; no serialized pointers.
    Uint8 *m_pRamFast;
    const Uint8 *m_pRomFast;
    // Derived ROM bank bindings. Rebuilt by SetMemory; logical bank
    // address masks retain LoROM/HiROM and tiny power-of-two mirrors.
    struct FastRomBank { const Uint8 *base; Uint32 mask; };
    FastRomBank m_FastRomBank[96];
    FastRomBank m_CodeFast; // current PBR binding, not part of guest state
    // Persistent live fetch proof across slices (host-only). Invalidated
    // by FlushCodeCache/BindProgramBank. Range mode packs length into
    // the high bits of the delta, with low bit 2 selecting outside ROM
    // latency (+4). Neither form stores guest data or absolute clocks.
    // Island admission proof cache (host-only): key base|CBR<<16 plus
    // cache epoch; code 1=main 2=variant 3=main+outer-setup.
    Uint32 m_CacheEpoch = 1;
    Uint32 m_IslandProofKey = 0xffffffffu;
    Uint32 m_IslandProofEpoch = 0;
    Uint32 m_IslandProofCode = 0;
    Uint32 m_FetchProofLine = 0x10000u;
    const Uint8 *m_FetchProofBytes = nullptr;
    Int32 m_FetchProofDelta = 0;
#if SNGSU_CACHED_BLOCKS
    // Host-only cached trace metadata; byte key is checked on every use.
    struct CachedTrace {
        Uint64 bytes;
        Uint8 ordered[8];
        Uint8 width, anchor, kind, lastFlag;
    };
    CachedTrace m_TraceDecode[16];
#endif
#if SNDBG_LOG
    // Accumulates completed jobs, with a window-relative bias. Updated
    // only on GO start and report; not in the instruction/slice hotpath.
    Uint32 m_DiagRetiredBase;
    Uint32 m_BlockInstructions, m_BlockRuns;
    Uint32 m_WideBlockInstructions, m_WideBlockRuns;
    Uint32 m_StoreBlockInstructions, m_StoreBlockRuns;
    Uint32 m_ExactStoreInstructions, m_ExactStoreRuns;
#if SNGSU_TEXTURE_KERNEL
    Uint32 m_TextureRuns, m_TextureRetired;
#endif
#if SNGSU_ISLAND_KERNEL
    Uint32 m_IslandRuns, m_IslandRetired;
    Uint32 m_IslandEntryRuns, m_IslandEntryRetired;
#endif
#if SNGSU_LDW_KERNEL
    Uint32 m_LdwRuns, m_LdwRetired;
#endif
#if SNGSU_DOOM_PLOT_KERNEL
    Uint32 m_DoomPlotRuns, m_DoomPlotRetired;
#if SNGSU_FILL_EDGE_KERNEL
    Uint32 m_FillEdgeRuns, m_FillEdgeRetired;
#endif
#endif
#if SNGSU_ROM_COPY_KERNEL
    Uint32 m_RomCopyRuns, m_RomCopyRetired;
#endif
#if SNGSU_EDGE_KERNEL
    Uint32 m_EdgeRuns, m_EdgeRetired;
#endif
    Uint32 m_PlotBlockInstructions, m_PlotBlockRuns;
#if SNGSU_PLOT_SPAN_KERNEL
    Uint32 m_PlotSpanRuns, m_PlotSpanRetired;
#endif
    Uint32 m_FusedInstructions, m_FusedSlowFetches;
    Uint32 m_StepCalls, m_RunActiveCalls;
    Uint32 m_StepOpcode[256];
    Uint32 m_StepPrefix[8]; // alt1|alt2<<1|with<<2 at dispatch
#if SNESTICLE_ROMLAB
    Uint32 m_AuditTrans[256*256];
    Uint32 m_AuditPc[65536];
    Uint8 m_AuditPcOp[65536]; // last opcode dispatched at each PC (romlab)
    Uint32 m_Audit[64];
    Uint8 m_AuditPrev;
    Uint32 m_Pat[64]; // dynamic pattern counters (romlab diag only)
    Uint8 m_PatPrev, m_PatPrev2; // last non-ALT opcodes
#endif
    Uint32 m_RegisterSpanInstructions, m_RegisterSpanRuns;
    Uint32 m_JitRuns, m_JitRetired, m_JitCompiles, m_JitMisses, m_JitRejected, m_JitWords;
    Uint32 m_JitProbes, m_JitSamples, m_JitHitSamples, m_JitCompileTicks;
    Uint32 m_JitHotHits,m_JitColdProbes,m_JitThrottled,m_JitRepeatRuns,m_JitRepeatOps;
#if SNGSU_JIT_ROM_REGION
    Uint32 m_JitRomRegionRuns,m_JitRomRegionRetired;
#endif
    Uint32 m_JitRamRuns,m_JitPendingRuns,m_JitPlotRuns,m_JitPlotRefused,m_JitValidatedHits;
    Uint32 m_JitChainRuns,m_JitChainRetired,m_JitChainCompiles;
#if SNGSU_JIT_ACTIVE
    Uint32 m_JitChainSideExits,m_JitDirectRuns,m_JitDirectSideExits;
#endif
    Uint64 m_JitSampleTicks, m_JitHitTicks;
    Uint32 m_JitShortParks,m_JitGuardParks,m_JitTerminalRuns,m_JitRunBuckets[5];
    Uint32 m_OutsideFetches, m_LineFills;
#if SNDBG_DEEP
    SNGSUProfile m_Profile;
#endif
#endif

    // ---- helpers internos ----
    Uint8  SfrLow()  const;
    Uint8  SfrHigh() const;
    void   SfrWriteLow(Uint8 v);

    Uint32 RomOffset(Uint8 uBank, Uint16 uAddr) const;  // GSU addr -> offset linear
    Uint8  RawCodeRead(Uint16 uAddr) const;             // sem passar pelo code-cache
    template <bool fused = false> Uint8 CodeRead(Uint16 uAddr, Int32 &nFetchClocks, Int32 cacheClocks);  // le opcode/cache e informa custo
#if SNGSU_LOCAL_PIPELINE
    Uint8  CodeReadSlow(Uint16 pc, Uint16 offset);
    Uint16 PipeWord(Int32 cacheClocks, Uint8 &pipeline, Int32 &pipelineClocks);
    Uint8  Pipe(Int32 cacheClocks, Uint8 &pipeline, Int32 &pipelineClocks);
#else
    Uint8  CodeReadSlow(Uint16 pc, Uint16 offset, Int32 &nFetchClocks);
    Uint16 PipeWord(Int32 cacheClocks);
    Uint8  Pipe(Int32 cacheClocks);
#endif
    void   AdvanceClocks(Int32 nClocks);                // conclui eventos temporizados
    void   AdvancePendingClocks(Int32 nClocks);
    void   AdvanceFetchEvents(Int32 nClocks);
    void   SyncRomBuffer();                             // espera o prefetch pendente
    void   SyncRamBuffer();                             // espera a escrita pendente
    Uint8  RamBufferRead(Uint32 uAddr);                 // leitura apos drenar escrita
    void   RamBufferWrite(Uint32 uAddr, Uint8 v);       // enfileira uma escrita
    Uint8 FastRomRead(Uint8 bank, Uint16 addr) const
    {
        const FastRomBank &map = m_FastRomBank[bank];
        return map.base[addr & map.mask];
    }
    Uint8  RomReadByte(Uint8 uBank, Uint16 uAddr) const; // ROMBR: somente bancos Game Pak ROM
    Bool IsProgramRamBank() const { return m_VCR == 0x01 ? (m_PBR >= 0x60 && m_PBR <= 0x7D) : (m_PBR == 0x70 || m_PBR == 0x71); }
    void   BindProgramBank();
    Uint8  ProgramReadByte(Uint16 uAddr) const;          // PBR: ROM ou RAM conforme revisao do chip
    Uint8  RamReadByte(Uint32 uAddr) const;
    void   RamWriteByte(Uint32 uAddr, Uint8 v);
    Uint32 RamLinear(Uint16 uAddr) const;     // RAMBR:addr -> offset linear
    template<bool Byte> Uint16 RamLoadTimed(Uint16 addr, Int32 latency);
    Uint16 RamReadWordReady(Uint16 uAddr);   // caller drained write buffer
    Uint16 RamReadWord(Uint16 uAddr);        // com swap em endereco impar; drena writes pendentes
    void   RamWriteWord(Uint16 uAddr, Uint16 v);

    void   ResetPrefix();    // Sreg=Dreg=0, alt1=alt2=b=0 (apos op normal)
    void   SetZSfromWord(Uint16 v);   // atualiza Z e S a partir de um resultado
    void   WriteRegister(Uint8 n, Uint16 val); // trata R14 prefetch e R15 pipeline
    void   UpdateRomBuffer();
    void   FlushCodeCache();

    // graficos
    Int32  ScreenBpp() const;                 // 2, 4 ou 8 (de SCMR.MD)
    Uint32 PixelTileNo(Uint8 x, Uint8 y) const;
    Uint32 PixelRowAddr(Uint8 x, Uint8 y, Int32 bpp) const;
    void   PixFlush(Int32 nCache);            // descarrega um cache para a RAM
    void   PixFlushAll();                     // RPIX espera os dois caches
    void   PixMovePrimaryToSecondary();
    Uint32 PlotInterior(Uint32 maxPairs, Bool decR12 = TRUE);
    void   Plot();                            // PLOT: desenha COLOR em (R1,R2)
    Uint16 Rpix();                            // RPIX: flush + le pixel (R1,R2)
    void   ColorWrite(Uint8 src);             // pipeline COLOR/GETC (POR.2/.3)

    Int32  RunActiveCycles(Int32 remaining);
    void RunIdleBudget(Int32 remaining);
    void RunActiveBudget(Int32 budget)
    {
        const Int32 remaining = RunActiveCycles(budget);
        if (remaining > 0 && !m_bGo) RunIdleBudget(remaining);
        else m_nCycleBudget = remaining;
    }
    Int32  RunRegisterSpan(Int32 remaining);
#if SNGSU_JIT_ACTIVE
    bool ImmutableProgramROM() const;
    Int32 RunNativeBlock(Int32 remaining, Uint32 &retired);
    Int32 TryNativeBlock(Int32 remaining, Uint32 &retired, bool allowCold, Uint32 token, bool hot);
    bool CanNativeRomRegion(unsigned clock) const;
    Int32 FindNativeBlock(Int32 remaining, Uint32 &retired);
    Int32 ExecuteNativeBlock(void *entry,Int32 remaining,Uint32 &retired);
    Int32 TryDirectTrace(void *entry,Int32 remaining,Uint32 &retired);
    Int32 TryNativeChain(void *entry,Int32 remaining,Uint32 &retired);
    unsigned CompileLazySuccessor(void *entry,Int32 remaining,unsigned clock);
    // Publish end-of-leaf prefix state, skipping stores that would rewrite
    // the identical packed prefix / WITH bit (the common leaf exit).
    void PublishJitPrefix(Uint32 packed, Uint8 withBit);
#endif
    Int32  TryCachedBlocks(Int32 remaining, Uint16 distance, Uint32 clock, Uint8 op);
    Int32  RunCachedLoop(Int32 remaining);
    Int32  RunExactCachedKernel(Int32 remaining, Uint32 off, Uint32 distance, Uint32 clock);
    Int32  RunRepeatedStoreKernel(Int32 remaining, Uint32 clock, Uint8 reg, Bool slotFirst);
    Int32  RunExactStoreKernel(Int32 remaining, Uint32 anchor, Uint32 clock);
#if SNGSU_TEXTURE_KERNEL && !SNDBG_DEEP
    Bool IsTextureLoop(Uint32 off) const;
    Int32 RunTextureLoop(Int32 remaining, Uint32 clock);
#endif
#if SNGSU_ISLAND_KERNEL && !SNDBG_DEEP
    Bool IsIslandLoop(Uint32 off, Bool variant) const;
    Uint32 IslandProof(Uint16 base);
    // Phase 0: delay PLOT in pipeline, R15=base (taken BPL / slice).
    // Phase 1: MERGE dispatched in Step (fetch advanced, PLOT done).
    // Phase 2: MERGE in pipeline at slice entry, R15=base+1.
    Int32 RunIslandLoop(Int32 remaining, Uint32 clock, Uint16 base, Bool variant,
                        Uint32 phase = 0);
#endif
#if SNGSU_LDW_KERNEL && !SNDBG_DEEP
    Bool IsLdwLoop(Uint32 off) const;
    // Entry phase 0: pipeline is the LOOP delay slot (INC R10), R15=R13.
    // Entry phase 1: pipeline is LDW, R15=R13+1, prefix already clean.
    Int32 RunLdwLoop(Int32 remaining, Uint32 clock, Uint32 phase);
#endif
#if SNGSU_FILL_EDGE_KERNEL && !SNDBG_DEEP
    Bool IsFillEdgeLoop(Uint32 off) const;
    // Entry: ADD dispatched in Step (fetch charged), BCC in pipeline,
    // R15=base+1. Runs whole iterations; exits at the ADD boundary,
    // at the fall-through after the final delay INC R1, or refuses.
    Int32 RunFillEdgeLoop(Int32 remaining, Uint32 clock, Uint16 base);
#endif
#if SNGSU_DOOM_PLOT_KERNEL && !SNDBG_DEEP
    Bool IsDoomPlotLoop(Uint32 off) const;
    // Entry: LOOP delay PLOT (0x4C) in pipeline, R15=R13, clean prefix.
    Int32 RunDoomPlotLoop(Int32 remaining, Uint32 clock);
#endif
#if SNGSU_ROM_COPY_KERNEL && !SNDBG_DEEP
    Bool IsRomCopyLoop(Uint32 off) const;
    Int32 RunRomCopyLoop(Int32 remaining, Uint32 clock);
#endif
#if SNGSU_EDGE_KERNEL && !SNDBG_DEEP
    Bool IsEdgeLoop(Uint32 off, Uint8 slot) const;
    Int32 RunEdgeLoop(Int32 remaining, Uint32 clock);
#endif
    Int32  RunExactPlotKernel(Int32 remaining, Uint32 clock, Bool slotFirst);
#if SNGSU_PLOT_SPAN_KERNEL && !SNDBG_DEEP
    // Cached loop: k PLOT, LOOP, delay PLOT (k>=1). Returns k or 0.
    Uint32 PlotSpanLoopWidth(Uint32 off) const;
    // Entry: LOOP delay PLOT in pipeline, R15=R13, R12>=2, clean prefix.
    Int32  RunPlotSpanKernel(Int32 remaining, Uint32 clock, Uint32 bodyPlots);
#endif
    Int32  RunCachedWideLoop(Int32 remaining);
    Int32  RunCachedStoreLoop(Int32 remaining, const Uint8 *code, Uint32 width, Uint32 clock);
#if SNGSU_LOCAL_PIPELINE
    Bool   CanPairFetch(Int32 remaining, Uint32 retired, Int32 firstClocks, Int32 nextClocks) const;
#else
    Bool   CanPairFetch(Int32 remaining, Uint32 retired, Int32 firstClocks) const;
#endif
#if SNDBG_LOG
    void ReportWatchdog();
#endif
    Bool   Step(Int32 &remaining, Uint32 &retired, Uint32 &fused,
                Int32 cacheClocks);
    Bool   StepOnce(Int32 &remaining, Uint32 &retired, Uint32 &fused, Int32 cacheClocks);           // executes one or more clock-bounded opcodes; false only on STOP
};

#endif
