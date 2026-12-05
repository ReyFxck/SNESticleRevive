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
#define SNGSU_LAZY_ZS 1
#ifndef SNGSU_CACHED_BLOCKS
#define SNGSU_CACHED_BLOCKS 1
#endif

#include "types.h"
#include "sndbglog.h"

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
    void  SyncSharedRam();

    // Executa o GSU por quantidade de instrucoes (harness legado).
    void  Run(Int32 nInstructions);
    void  RunCycles(Int32 nClocks); // scheduler host-side em clocks GSU
    // Advance complete GO poll loops, stopping at the first CPU opcode
    // boundary that observes STOP. Returns retired CPU opcodes (1..3*loops).
    Int32 RunGoPollBatch(Int32 loops, Int32 load, Int32 alu, Int32 branch);
    // Span may start at any of the three opcodes and end at any boundary.
    // Optional precomputed master span from the scheduler (same boundaries).
    Int32 RunGoPollSpan(Int32 count, Int32 first, Int32 load, Int32 alu, Int32 branch,
                        Int32 knownMasterSpan = -1);
    void  RunMasterCycles(Int32 nMasterClocks); // converte clocks mestres SNES para clocks GSU

    Bool  IsRunning() const { return m_bGo; }
    // IRQ pendente para o SNES (set on STOP, a menos que mascarado em CFGR).
    Bool  IrqPending() const { return m_bIrq; }

    // Side-effect-free diagnostic snapshot. Never read SFR high to inspect IRQ.
    Uint16 GetStatus() const { return (Uint16)(SfrLow() | (SfrHigh() << 8)); }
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
    Uint8 SampleNextCachedByte() const { return m_Cache[(Uint16)(m_R[15] - m_CBR)]; }
#if SNDBG_DEEP
    const SNGSUProfile &GetProfile() const { return m_Profile; }
#endif
    // Read-only diagnostics for the next cache line and loop target.
    Uint16 SampleLoopDistance() const { return (Uint16)(m_R[15] - m_R[13]); }
    Uint32 BlockInstructions() const { return m_BlockInstructions; }
    Uint32 BlockRuns() const { return m_BlockRuns; }
    Uint32 WindowInstructions() const { return m_DiagRetiredBase + m_Runaway; }
    Bool SampleRomPending() const { return m_RomDelay > 0; }
    Bool SampleRamPending() const { return m_RamDelay > 0; }
#endif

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
    Bool   m_bAlt1, m_bAlt2;           // bits 8-9 (prefixos)
    Bool   m_bIL, m_bIH;               // bits 10-11 (internos)
    Bool   m_bB;                       // bit 12 (prefixo WITH)
    Bool   m_bIrq;                     // bit 15

    // prefixo source/dest (resetam para R0 apos op nao-prefixo)
    Uint8  m_Sreg, m_Dreg;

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
    Int32  m_RomDelay;       // clocks restantes no prefetch disparado por R14
    // Buffer de escrita de Game Pak RAM: uma escrita pendente pode concluir
    // enquanto o GSU executa instrucoes seguintes, inclusive apos STOP.
    Bool   m_RamBufValid;
    Uint32 m_RamPendingAddr;
    Uint8  m_RamPendingData;
    Int32  m_RamDelay;
    Int32  m_PipelineFetchClocks; // custo do byte atualmente no pipeline
    Int32  m_LastStepClocks; // clocks consumidos pela instrucao atual
    Int32  m_nCycleBudget;   // saldo temporal; negativo preserva overshoot entre sincronizacoes
    Uint8  m_LastClockSelect; // CLSR usado na ultima conversao de clocks mestres
    Uint8  m_MasterClockRemainder; // meio ciclo pendente no modo GSU lento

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
    Uint8  m_PixColor[2][8];
    Uint8  m_PixFlags[2];
    Uint16 m_PixOffset[2];     // (Y << 5) + (X >> 3); FFFFh = vazio

    // cache de codigo (512 bytes) em $3100-$32FF
    Uint8  m_Cache[512];
    Uint32 m_CacheValid;       // uma flag por linha de 16 bytes

    // memoria do cartucho (nao e' nossa)
    Uint8 *m_pRom;  Uint32 m_uRomSize;  Uint32 m_uRomMask;
    Uint8 *m_pRam;  Uint32 m_uRamSize;  Uint32 m_uRamMask;
    // Derived host bindings, rebuilt only when cartridge memory changes.
    // Not part of emulated state; no serialized pointers.
    Uint8 *m_pRamFast;
#if SNDBG_LOG
    // Accumulates completed jobs, with a window-relative bias. Updated
    // only on GO start and report; not in the instruction/slice hotpath.
    Uint32 m_DiagRetiredBase;
    Uint32 m_BlockInstructions, m_BlockRuns;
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
    Uint8  CodeRead(Uint16 uAddr, Int32 &nFetchClocks);  // le opcode/cache e informa custo
    Uint8  CodeReadSlow(Uint16 pc, Uint16 offset, Int32 &nFetchClocks);
    Uint16 PipeWord();                                  // two cached operand bytes
    Uint8  Pipe();                                       // consome byte do pipeline
    void   AdvanceClocks(Int32 nClocks);                // conclui eventos temporizados
    void   AdvancePendingClocks(Int32 nClocks);
    void   SyncRomBuffer();                             // espera o prefetch pendente
    void   SyncRamBuffer();                             // espera a escrita pendente
    Uint8  RamBufferRead(Uint32 uAddr);                 // leitura apos drenar escrita
    void   RamBufferWrite(Uint32 uAddr, Uint8 v);       // enfileira uma escrita
    Uint8  RomReadByte(Uint8 uBank, Uint16 uAddr) const; // ROMBR: somente bancos Game Pak ROM
    Bool IsProgramRamBank() const { return m_VCR == 0x01 ? (m_PBR >= 0x60 && m_PBR <= 0x7D) : (m_PBR == 0x70 || m_PBR == 0x71); }
    Uint8  ProgramReadByte(Uint16 uAddr) const;          // PBR: ROM ou RAM conforme revisao do chip
    Uint8  RamReadByte(Uint32 uAddr) const;
    void   RamWriteByte(Uint32 uAddr, Uint8 v);
    Uint32 RamLinear(Uint16 uAddr) const;     // RAMBR:addr -> offset linear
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
    void   Plot();                            // PLOT: desenha COLOR em (R1,R2)
    Uint16 Rpix();                            // RPIX: flush + le pixel (R1,R2)
    void   ColorWrite(Uint8 src);             // pipeline COLOR/GETC (POR.2/.3)

    Int32  RunActiveCycles(Int32 remaining);
    Int32  RunCachedLoop(Int32 remaining);
    Bool   TryPairFetch(Int32 &remaining, Uint16 pc);
    Bool   Step(Int32 &remaining);           // executes one or more clock-bounded opcodes; false only on STOP
};

#endif
