/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppublend gs interface for SNES picture processing.
 */

#ifndef _SNPPUBLEND_GS_H
#define _SNPPUBLEND_GS_H

#include "snppublend.h"
#include "snppudirectprobe.h"

struct SNPPURawTransferT
{
    Uint64 *pDirectTrxReg;
    Uint16 *pDirectImageCount;
    Uint16 *pDirectRefCount;
};

class SNPPUBlendGS : public ISNPPUBlend
{
    Uint32 m_uOutAddr;
    Uint128 m_HiresDmaList[32] _ALIGN(16);
    Uint64 *m_pHiresTrxPos;
    Bool m_bHiresDmaListReady;
    Uint64 *m_pHiresTrxReg;
    Uint16 *m_pHiresImageCount, *m_pHiresRefCount;
    Uint32 m_nRawLines;
    Uint32 m_nRawTransferLines;
    Int32 m_iRawFirstLine;
    Bool m_bProbeLutReady;
#ifndef SNPPU_GS_SCRATCH_LUT
#define SNPPU_GS_SCRATCH_LUT 1
#endif
#if !SNPPU_GS_SCRATCH_LUT
    SnesPPUProbePaletteTables m_ProbeTables _ALIGN(64);
#endif
    SnesPPUProbePaletteTables &ProbeTables();
    SnesPPUProbeFixedCache m_ProbeFixedCache;
    SnesPPUProbePairCache m_ProbePairCache;
    SnesPPUProbeDimLut m_DimLut;
    SnesPPUProbeBackdropLut<SNES_CARRIER_NATIVE_HIRES> m_BackdropLut;
    void FlushRawLines();
    Uint32 *BeginRawLine(Int32 iLine);
    void EndRawLine();

public:
    SNPPUBlendGS(Uint32 uOutAddr);

    virtual void Begin(class CRenderSurface *pTarget);
    virtual void Exec(SNPPUBlendInfoT *pInfo, Int32 iLine,
        Uint32 uFixedColor32, SNMaskT *pColorMask, Bool bAddSub,
        Uint32 uIntensity, Bool bFixedSub=FALSE, Bool bBackdropAdd=FALSE);
    virtual void ExecHires512(const Uint16 *pLine512, Int32 iLine);
    virtual void ExecHiresCached(const Uint32 *pRow, Int32 iLine);
    virtual Bool ExecHiresIndexed(const Uint8 *pMain, const Uint8 *pSub,
        const Uint16 *pPalette, Int32 iLine, Uint32 *pCache = NULL, const Uint32 *pPacked = NULL);
    virtual void Clear(SNPPUBlendInfoT *pInfo, Int32 iLine);
    virtual void End();
    virtual void UpdatePalette(SNPPUBlendInfoT *pInfo, Uint16 *pCGRam, Uint32 uIntensity);
    virtual void UpdatePaletteEntry(SNPPUBlendInfoT *pInfo, Uint32 uAddr, Uint32 uData, Uint32 uIntensity);

};

#endif
