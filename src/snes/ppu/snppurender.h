/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppurender interface for SNES picture processing.
 */

#ifndef _SNPPURENDER_H
#define _SNPPURENDER_H

#include "snppu.h"
#include "snppurenderi.h"
#include "snppublend.h"
#include "palette.h"

class CRenderSurface;

enum
{
	SNPPU_BGPLANE_PLANE0,
	SNPPU_BGPLANE_PLANE1,
	SNPPU_BGPLANE_PLANE2,
	SNPPU_BGPLANE_PLANE3,
	SNPPU_BGPLANE_PLANE4,
	SNPPU_BGPLANE_PLANE5,
	SNPPU_BGPLANE_PLANE6,
	SNPPU_BGPLANE_PLANE7,
	SNPPU_BGPLANE_PLANE8,
	SNPPU_BGPLANE_PLANE9,
	SNPPU_BGPLANE_PLANE10,

	SNPPU_BGPLANE_NUM
};

#define SNPPU_BGPLANE_OPAQUE	(SNPPU_BGPLANE_PLANE9)
#define SNPPU_BGPLANE_PRI		(SNPPU_BGPLANE_PLANE10)
#define SNPPU_BGPLANE_LAYER0	(SNPPU_BGPLANE_PLANE9)
#define SNPPU_BGPLANE_LAYER1	(SNPPU_BGPLANE_PLANE10)

#define SNPPU_BGFLAGS_FETCHCHR (1)
#define SNPPU_BGFLAGS_FETCHPAL (2)
#define SNPPU_BGFLAGS_OFFSET (4)

enum
{
    SNPPU_BGWINDOW_BG1,
    SNPPU_BGWINDOW_BG2,
    SNPPU_BGWINDOW_BG3,
    SNPPU_BGWINDOW_BG4,
    SNPPU_BGWINDOW_OBJ,
    SNPPU_BGWINDOW_COLOR,

    SNPPU_BGWINDOW_NUM
};

// maximum visible scanlines including overscan plus the dummy line 0
#define SNPPU_MAXLINE   240

// maximum number of obj's per line
#define SNPPU_MAXOBJ    32

// maximum number of obj 8-pixel chr's per line
#define SNPPU_MAXOBJCHR 34

#define SNPPU_BGPLANE_SIZE 48

struct SnesRenderObjT
{
	Uint16	uPosX;		// x position
	Uint8	uPosY;
	Uint8   uTileRange; // high nibble: first counted tile, low: count
	Uint16	uTile;
	Uint8	bHFlip;		// h-flip
	Uint8	uVXOR;		// v-flip (usa width-1 nos modos retangulares)
	Uint8	uWidth;
	Uint8	uHeight;
	Uint8	uPri;
	Uint8	uPal;
};

Bool _SnesPPUOBJVisibleX(Uint16 uPosX, Uint8 uWidth);
Bool _SnesPPUOBJTileCountedX(Uint16 uObjectX, Int32 iTileX);

_INLINE void _SnesPPUOBJCountedTileRange(Uint16 uObjectX,
	Int32 iObjectX, Uint8 uWidth, Int32 *pFirstTile, Int32 *pTileCount)
{
	Int32 nTiles = uWidth >> 3;
	Int32 iFirst = 0;
	Int32 iEnd = nTiles;

	/* O X especial $100 conta o OBJ inteiro. Para os demais, recortar o
	   intervalo uma vez equivale ao teste de cada tile, pois X avanca em 8. */
	if ((uObjectX & 0x1FF) != 0x100)
	{
		if (iObjectX <= -8)
			iFirst = (-iObjectX) >> 3;
		if (iObjectX + ((nTiles - 1) << 3) >= 256)
			iEnd = (263 - iObjectX) >> 3;

		if (iFirst < 0) iFirst = 0;
		if (iFirst > nTiles) iFirst = nTiles;
		if (iEnd < iFirst) iEnd = iFirst;
		if (iEnd > nTiles) iEnd = nTiles;
	}

	*pFirstTile = iFirst;
	*pTileCount = iEnd - iFirst;
}

_INLINE Uint32 _SnesPPUOBJNameSelect(Uint8 uOBSEL)
{
	/* OBSEL bits 3-4 encode offsets $1000, $2000, $3000 and $4000
	   (in VRAM words).  Zero is not one of the hardware choices. */
	return (((Uint32)(uOBSEL >> 3) & 3) + 1) << 12;
}

_INLINE Int32 _SnesPPUOBJSourceColumn(Int32 iTileX, Uint8 uWidth,
	                                  Bool bHFlip)
{
	return bHFlip ? ((Int32)(uWidth >> 3) - 1 - iTileX) : iTileX;
}

_INLINE Uint8 _SnesPPUOBJVisibleHeight(Uint8 uHeight, Bool bObjInterlace)
{
	return bObjInterlace ? (Uint8)(uHeight >> 1) : uHeight;
}

_INLINE Uint32 _SnesPPUOBJLineY(Int32 iLine, Uint8 uPosY, Uint8 uHeight,
	Uint8 uVXOR, Bool bObjInterlace, Bool bOddField)
{
	Uint32 uY = (Uint32)(iLine - (Int32)uPosY) & 0xFFu;
	if (bObjInterlace)
		uY = (uY << 1) | (bOddField ? 1u : 0u);
	uY ^= uVXOR;
	return uY & (uHeight - 1u);
}

_INLINE Int32 _SnesPPUInterlaceFetchLine(Int32 iLine, Uint8 uBGMode,
	Bool bScreenInterlace, Bool bOddField)
{
	return (bScreenInterlace && (uBGMode == 5 || uBGMode == 6))
		? ((iLine << 1) | (bOddField ? 1 : 0))
		: iLine;
}

_INLINE Int32 _SnesPPUVerticalFetchLine(Int32 iLine, Uint8 uMosaic,
	Uint8 uBGMode, Bool bScreenInterlace, Bool bOddField)
{
	if (uMosaic > 0)
	{
		const Int32 nBlock = (Int32)uMosaic + 1;
		iLine = (iLine / nBlock) * nBlock;
	}
	return _SnesPPUInterlaceFetchLine(
		iLine, uBGMode, bScreenInterlace, bOddField);
}

struct SnesRenderTileT
{
	Uint16	uTile;		// tile index
	Uint8	uPal;		// palette index
	Uint8	uFlip;		// flip
	Uint8   uOffsetY;
	Uint8	uPad;
};

struct SnesBGInfoT
{
	Uint32	uScrollX;
	Uint32	uScrollY;
	Uint32	uScrAddr;
	Uint32	uChrAddr;
	Uint8	uScrSize;
	Uint8	uChrSize;
	Uint8	uBitDepth;
	Uint8   uPalBase;
	Uint8	Priority;
	Uint32	uMosaic;
};

typedef Uint32 SnesChrLookupT[256][2];
typedef Uint64 SnesChrLookup64T[256];

struct SnesRenderObj8T
{
	Int16	iPosX;
	Uint8	uPri;	// priority
	Uint8	uPal;

	Uint8	uData[SNPPU_BGPLANE_NUM];
	Uint8   uPad[1];
};

/* Compoe uma scanline de tiles OBJ ja decodificados. Esta rotina fica
   separada do fetch para que o recorte nas bordas possa ser testado no host
   (os buffers reais tem exatamente 256 pixels / 8 palavras, sem sentinelas). */
void _SnesPPURenderOBJ8(Uint8 *pLine8, SNMaskT *pLine,
	const SnesRenderObj8T *pObjLine, Int32 nObjLine,
	const SNMaskT *pWindow, const SNMaskT *pMask,
	SNMaskT *pAddSubMask, Bool bAddSubMask, SNMaskT *pDrawnOBJ = NULL);

struct SnesRender8pInfoT
{
    SNPPUBlendInfoT    BlendInfo _ALIGN(16);

	SNMaskT Main[SNPPU_BGPLANE_NUM] _ALIGN(16);
	SNMaskT Sub[SNPPU_BGPLANE_NUM] _ALIGN(16);

	SNMaskT BGPlanes[4][SNPPU_BGPLANE_NUM]; // this is the fetched raw BG data from each bglayer
	Uint8 BGMaskClass[4]; // exact class of the resident BGPlanes mask, 0 = unknown
	Uint8 BGBorrowedMask; // no resident pixels for these layers; descriptors remain valid

//    Uint8   CacheLines[8][SNPPU_BGPLANE_SIZE] _ALIGN(16);
	SnesRenderTileT Tiles[4][34];
	Uint16	BGOffset[68];

	SNMaskT MainAddSubMask;					// this is the mask of pixels of the main screen that have add/sub enabled
	SNMaskT SubAddSubMask;					// this is the mask of pixels of the sub screen that are opaque
	SNMaskT	WindowMask[4];					// these represent the 2 real windows and their inverse
	SNMaskT	BGWindow[SNPPU_BGWINDOW_NUM];	// these represent the combination of the real windows based on bg logic operation

	Uint32  uBGVramAddr[4];

	Uint8  uObjY[128];
    Uint8  uObjSize[128];
};

class SnesPPURender : public ISnesPPURender
{
private:
    SnesRender8pInfoT *m_pRenderInfo;

	// derived state
	SnesRenderObjT	m_Objs[SNESPPU_OBJ_NUM];
    // Render-only cache, never part of a guest save state.
    SnesBGInfoT m_BGInfo[4];
    Uint64 m_BGInfoKey[3];
    Bool m_BGInfoValid;
	// Transient, same lifetime as this renderer; never aliases GS scratchpad.
	SnesRenderObj8T m_ObjScratch[SNPPU_MAXOBJCHR] _ALIGN(16);

	// render target
	CRenderSurface	*m_pTarget;

    Uint8           m_nObjLine[SNPPU_MAXLINE];
    Uint8           m_ObjLine[SNPPU_MAXLINE][SNPPU_MAXOBJ];
	Uint8           m_ObjRangeOverLine[SNPPU_MAXLINE];
	Uint8           m_ObjTimeOverLine[SNPPU_MAXLINE];
	Int32           m_iLastRenderedLine;

    ISNPPUBlend    *m_pBlend;

	void DecodeBGInfo(SnesBGInfoT *pBGInfo);
    const SnesBGInfoT *GetBGInfo(const SnesPPURegsT *pRegs);
	void DecodeWindows(SNMaskT *pWindow, SNMaskT *pBGWindow, Int32 iLine);

    void UpdateOBJVisibility(Uint8 *pObjY, Uint8 *pObjSize, Int32 iObj, Int32 nObjs);
    Int32 CheckOBJ(SnesRenderObjT *pObjs, Int32 iObj, Int32 nObjs, Uint8 *pObjList, Int32 MaxObjLine, Int32 iLine);
    Int32 CheckOBJ(Uint8 *pObjY, Uint8 *pObjSize, Int32 iObj, Int32 nObjs, Uint8 *pObjList, Int32 MaxObjLine, Int32 iLine);
    Int32 CheckOBJ(Uint8 *pObjList, Int32 iLine);

    Uint32 FetchBG(const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine, Uint32 &uOldVramAddr);
	Uint32 FetchBGOffset(const SnesBGInfoT *pBGInfo, struct SnesRenderTileT *pTiles, Int32 nTiles, Int32 iLine, Uint16 *pOffset, Uint32 uOffsetMask, Bool bVOffset);
	Uint32 FetchOffset(const SnesBGInfoT *pBGInfo, Uint16 *pOffset, Int32 iLine, Uint32 &uOldVramAddr, Bool bVOffset);

	void RenderLine8Planar(Int32 iLine, SnesRender8pInfoT *pRenderInfo);
	void FetchLineBackgrounds(Int32 iLine, SnesRender8pInfoT *pRenderInfo,
	    const SnesBGInfoT *BGInfo, const SnesPPURegsT *pRegs, Uint8 uBGMode,
	    Uint8 uFetchLayers, SNMaskT **composePlanes, const Uint8 **composePixels);
	void RenderLine8(Int32 iLine,  SnesRender8pInfoT *pRenderInfo);
	void RenderLine8Mode7(Int32 iLine,  SnesRender8pInfoT *pRenderInfo);

    void UpdateOBJ(Uint8 *pObjY, Uint8 *pObjSize);

	void RenderLine32(Int32 iLine, Bool bPlanar);
	void RenderLine16(Int32 iLine);

public:
	void RenderLine(Int32 iLine);
	void Reset();
	void BeginRender(CRenderSurface *pTarget);
	void EndRender();
	void UpdateVRAM(Uint32 uVramAddr);
	void UpdateVRAMRange(Uint32 uVramAddr, Uint32 nWords);
	void UpdateOAM();
	void UpdateCGRAM(Uint32 uAddr, Uint16 uData);
	void InvalidateHiresPalette();
	Uint16 GetInternalOAMAddress(Uint32 uLine, Uint32 uHClock);
	Uint16 GetInternalCGRAMAddress(Uint32 uLine, Uint32 uHClock);
};

void SnesPPUInvalidateOutputCache();
void SnesPPURenderResetVideoBackend();

extern SnesChrLookupT _SnesPPU_PlaneLookup[2];
extern Uint8 _SnesPPU_HFlipLookup[2][256];
extern Uint8 _tm;
extern Uint8 _tmw;
extern Uint8 _ts;
extern Uint8 _tsw;

#endif
