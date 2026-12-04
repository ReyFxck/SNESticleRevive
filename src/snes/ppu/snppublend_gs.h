/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppublend gs interface for SNES picture processing.
 */

#ifndef _SNPPUBLEND_GS_H
#define _SNPPUBLEND_GS_H

#include "snppublend.h"
#include "snppupalettedirty.h"
#include "snppudirectprobe.h"

struct SNPPUDmaListT
{
    Uint128     Data[128] _ALIGN(16);

    Uint64      *pFixedColor;
    Uint64      *pAddSub;
    Uint64      *pIntensity;
    Uint64      *pXYOffset;
	Uint64      *pDirectTrxReg;
	Uint16      *pDirectImageCount;
	Uint16      *pDirectRefCount;
	Uint64      *pDirectUVEnd;
	Uint64      *pDirectXYZEnd;
    Uint64      *pOutXYZ[6];
    unsigned    nOutSprites;
    Bool        bFixedOutXY;

    Uint32      uPalAddr;
    Uint32      uInputAddr;
    Uint32      uAttribMainPal;
    Uint32      uAttribSubPal;
    Uint32      uTempAddr;

	Uint32		uOutAddr;
};

struct SNPPUBlendColorCalibT
{
	Float32	y_mul,y_add;
	Float32	i_mul,i_add;
	Float32	q_mul,q_add;
};

#define SNPPU_SPARSE_PALETTE_MAX_GROUPS 8u
#define SNPPU_SPARSE_PALETTE_LIST_QWORDS \
	(2u + 8u * SNPPU_SPARSE_PALETTE_MAX_GROUPS)

class SNPPUBlendGS : public ISNPPUBlend
{
    SNPPUDmaListT m_DmaList _ALIGN(16);
    SNPPUDmaListT m_DmaListWithPalette _ALIGN(16);
    SNPPUDmaListT m_DirectDmaList _ALIGN(16);
    SNPPUDmaListT m_DirectDmaListWithPalette _ALIGN(16);
    SNPPUBlendInfoT *m_pDmaBlendInfo;
    Bool m_bPaletteDirty;
    Bool m_bAttribPalettesUploaded;
    Bool m_bDmaListHasIntensity;
	Bool m_bDmaListReady;
	Bool m_bDirectDmaListReady;
	Bool m_bDmaListFixedSub;
	Uint128 m_HiresDmaList[32] _ALIGN(16);
	Uint128 m_SparsePaletteDmaList[
		SNPPU_SPARSE_PALETTE_LIST_QWORDS] _ALIGN(64);
	Uint64 *m_pHiresTrxPos;
	Bool m_bHiresDmaListReady;
    Uint64 *m_pHiresTrxReg;
    Uint16 *m_pHiresImageCount, *m_pHiresRefCount;
    Uint32 m_nRawLines;
    Int32 m_iRawFirstLine;
    Bool m_bProbeLutReady;
    Uint32 m_ProbeLut[256] _ALIGN(64);
    Uint32 m_ProbePacked[256] _ALIGN(64);
    SnesPPUProbeFixedCache m_ProbeFixedCache;
    void FlushRawLines();
    Uint32 *BeginRawLine(Int32 iLine);
    void EndRawLine();
	Uint32 m_uPaletteDirty[8];
	SnesPPUPaletteGroups m_PaletteGroups;
	Uint32 m_nPaletteDirty;
	SNPPUDmaListT *m_pDirectExecList;
	Uint64 m_uDirectDirtyGroups;
	Int32 m_iDirectFirstLine;
	Uint32 m_nDirectLines;
	Bool m_bDirectSparsePalette;
	Bool m_bSparsePaletteListReady;
	Uint64 m_uSparsePaletteGroups;
	PaletteT *m_pSparsePaletteSource;
	SNPPUDmaListT *m_pSparseRenderList;

	void FlushDirectLines();
    void FlushBlackLines();
    Uint128 m_BlackDmaList[16] _ALIGN(64);
    Uint32 m_nBlackLines;
    Int32 m_iBlackFirstLine;

	void MarkPaletteEntryDirty(Uint32 uAddr);
	void MarkPaletteAllDirty();
	Uint32 CopyDirtyPalette(PaletteT *pDest, const PaletteT *pSource);
	Uint64 GetDirtyPaletteGroups() const;
	Uint128 *BuildSparsePaletteList(PaletteT *pPalette,
		Uint64 uDirtyGroups, SNPPUDmaListT *pRenderList);
	void SubmitHiresLine(Int32 iLine);

public:
    SNPPUBlendGS(Uint32 uVramAddr, Uint32 uOutAddr);

    virtual void Begin(class CRenderSurface *pTarget);
    virtual void Exec(SNPPUBlendInfoT *pInfo, Int32 iLine,
        Uint32 uFixedColor32, SNMaskT *pColorMask, Bool bAddSub,
        Uint32 uIntensity, Bool bFixedSub=FALSE);
    virtual void ExecHires512(const Uint16 *pLine512, Int32 iLine);
    virtual Bool ExecHiresIndexed(const Uint8 *pMain, const Uint8 *pSub,
        const Uint16 *pPalette, Int32 iLine, Uint16 *pCache = NULL);
    virtual void Clear(SNPPUBlendInfoT *pInfo, Int32 iLine);
    virtual void End();
    virtual void UpdatePalette(SNPPUBlendInfoT *pInfo, Uint16 *pCGRam, Uint32 uIntensity);
    virtual void UpdatePaletteEntry(SNPPUBlendInfoT *pInfo, Uint32 uAddr, Uint32 uData, Uint32 uIntensity);

	static void ColorCalibrate(SNPPUBlendColorCalibT *pCalib);
};

#endif
