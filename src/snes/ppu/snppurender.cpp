/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snppurender behavior for SNES picture processing.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "console.h"
#include "snppu.h"
#include "snppurender.h"
#include "snppucolor.h"
#include "snppuchrcache.h"
#include "snppuhires.h"
#include "snppudirectcolor.h"
#include "snppuhirlinecache.h"
#include "snppumathidentity.h"
#include "rendersurface.h"
#include "snmask.h"
#include "snmaskop.h"
#include "prof.h"
#include "sndbglog.h"
#include "sntargetprofile.h"
#if CODE_PLATFORM == CODE_PS2
#include "ps2mem.h"
#include "ps2dma.h"
#endif

#define SNPPURENDER_INFOSCRATCHPAD ((CODE_PLATFORM == CODE_PS2) && TRUE)
#ifndef SNPPU_BG_CACHE
#define SNPPU_BG_CACHE (TRUE)
#endif

/*

render order

mode 01, bgmode8=0

bg4lo
bg3lo
obj0
bg4hi
bg3hi
obj1
bg2lo
bg1lo
obj2
bg2hi
bg1hi
obj3

mode 01, bgmode8=1

bg4lo
bg3lo
obj0
bg4hi
obj1
bg2lo
bg1lo
obj2
bg2hi
bg1hi
obj3
bg3hi

*/

Uint8 _tm = 0x3F;
Uint8 _tmw = 0x3F;
Uint8 _ts = 0x3F;
Uint8 _tsw = 0x3F;

#if CODE_PLATFORM == CODE_PS2
static Uint16 _SnesPPU_HiresPalette16[256] _ALIGN(64);
static Uint32 _SnesPPU_HiresPaletteIntensity = 0xFFFFFFFFu;
static Bool _SnesPPU_HiresPaletteReady = FALSE;

static _INLINE void _SnesPPUPrepareHiresPalette(
	const Uint16 *pCGRAM, Uint32 uIntensity)
{
	if (!_SnesPPU_HiresPaletteReady ||
	    _SnesPPU_HiresPaletteIntensity != uIntensity)
	{
		SnesPPUBuildHiresPalette16(_SnesPPU_HiresPalette16,
			pCGRAM, uIntensity);
		_SnesPPU_HiresPaletteIntensity = uIntensity;
		_SnesPPU_HiresPaletteReady = TRUE;
	}
}
#endif

void SnesPPURender::InvalidateHiresPalette()
{
#if CODE_PLATFORM == CODE_PS2
	_SnesPPU_HiresPaletteReady = FALSE;
	_SnesPPU_HiresPaletteIntensity = 0xFFFFFFFFu;
#endif
}

#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE
struct SnesPPUHiresLineCacheEntryT
{
	SnesPPUHiresLineCacheKeyT Key;
	/* A changing scene must not copy 1 KiB into a cache entry on every miss.
	   One complete cache line of metadata keeps pixels 64-byte aligned and
	   admits the large payload only after the exact key repeats. */
	Uint32 uReady;
	Uint8 uAdmissionPad[60];
	Uint16 uPixels[SNPPU_HIRES_LINE_PIXELS];
};

static SnesPPUHiresLineCacheEntryT
	_SnesPPU_HiresLineCache[SNPPU_HIRES_LINE_CACHE_LINES] _ALIGN(64);
static Uint32 _SnesPPU_OutputGeneration = 1;

typedef char SnesPPUHiresLineEntrySizeCheck[
	(sizeof(SnesPPUHiresLineCacheEntryT) == 18 * 64) ? 1 : -1];

static _INLINE void _SnesPPUBuildHiresLineState(
	SnesPPUHiresLineStateT *pState, const SnesPPURegsT *pRegs)
{
	memset(pState, 0, sizeof(*pState));
	pState->uScroll[0] = pRegs->bg1hofs.w;
	pState->uScroll[1] = pRegs->bg1vofs.w;
	pState->uScroll[2] = pRegs->bg2hofs.w;
	pState->uScroll[3] = pRegs->bg2vofs.w;
	pState->uScroll[4] = pRegs->bg3hofs.w;
	pState->uScroll[5] = pRegs->bg3vofs.w;
	pState->uScroll[6] = pRegs->bg4hofs.w;
	pState->uScroll[7] = pRegs->bg4vofs.w;
	pState->uOAMPriority = pRegs->oampri.w;
	pState->uColorData = pRegs->coldata;
	pState->uInidisp = pRegs->inidisp;
	pState->uObsel = pRegs->obsel;
	pState->uBGMode = pRegs->bgmode;
	pState->uMosaic = pRegs->mosaic;
	pState->uBG1SC = pRegs->bg1sc;
	pState->uBG2SC = pRegs->bg2sc;
	pState->uBG3SC = pRegs->bg3sc;
	pState->uBG4SC = pRegs->bg4sc;
	pState->uBG12NBA = pRegs->bg12nba;
	pState->uBG34NBA = pRegs->bg34nba;
	pState->uW12Sel = pRegs->w12sel;
	pState->uW34Sel = pRegs->w34sel;
	pState->uWObjSel = pRegs->wobjsel;
	pState->uWH0 = pRegs->wh0;
	pState->uWH1 = pRegs->wh1;
	pState->uWH2 = pRegs->wh2;
	pState->uWH3 = pRegs->wh3;
	pState->uWBGLog = pRegs->wbglog;
	pState->uWObjLog = pRegs->wobjlog;
	pState->uTM = pRegs->tm;
	pState->uTS = pRegs->ts;
	pState->uTMW = pRegs->tmw;
	pState->uTSW = pRegs->tsw;
	pState->uCGWSel = pRegs->cgwsel;
	pState->uCGADSub = pRegs->cgadsub;
	pState->uSetIni = pRegs->setini;
	pState->uField = SnesPPUHiresLineFieldKey(
		(Uint8)pRegs->setini, (Uint8)pRegs->stat78);
	pState->uRenderTM = _tm;
	pState->uRenderTS = _ts;
	pState->uRenderTMW = _tmw;
	pState->uRenderTSW = _tsw;
}
#endif

void SnesPPUInvalidateOutputCache()
{
#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE
	_SnesPPU_OutputGeneration++;
	if (_SnesPPU_OutputGeneration == 0)
	{
		memset(_SnesPPU_HiresLineCache, 0,
			sizeof(_SnesPPU_HiresLineCache));
		_SnesPPU_OutputGeneration = 1;
	}
#endif
}

#if CODE_PLATFORM == CODE_PS2
#define PS2_RENDERINFOADDR  (PS2MEM_SCRATCHPAD +  0*1024)
#endif

SnesChrLookupT _SnesPPU_PlaneLookup[2] _ALIGN(32);
Uint8 _SnesPPU_HFlipLookup[2][256] _ALIGN(32);

static Bool _SnesPPU_bInitialized=FALSE;

static Uint8 _HFlipBits(Uint8 Bits)
{
	Uint8 FlipBits=0;

	for (int n=0; n<8; n++)
		if (Bits&(1<<n)) FlipBits|=(0x80 >> n);

	return FlipBits;
}

static void _BuildPlaneLookup()
{
	Uint32 i, iBit;

	for (i=0; i < 256; i++)
	{
		Uint8 *pBits;

		pBits = (Uint8 *)&_SnesPPU_PlaneLookup[0][i];
		for (iBit=0; iBit < 8; iBit++)
		{
			pBits[iBit] = ((i<<iBit) & 0x80) ? 1 : 0;
		}

		pBits = (Uint8 *)&_SnesPPU_PlaneLookup[1][i];
		for (iBit=0; iBit < 8; iBit++)
		{
			pBits[iBit] = ((i>>iBit) & 0x01) ? 1 : 0;
		}
	}

	for (i=0; i < 256; i++)
	{
		_SnesPPU_HFlipLookup[0][i] = i;
		_SnesPPU_HFlipLookup[1][i] = _HFlipBits(i);
	}

	#if CODE_PLATFORM == CODE_PS2
	/* Estes lookups somam exatamente 4,5 KiB e permanecem acima do buffer
	   temporario do mixer SPC. O caminho BG passa a le-los no scratchpad,
	   deixando o pequeno D-cache da EE disponivel para VRAM e estado PPU. */
	memcpy((void *)PS2MEM_SNES_LOOKUP_ADDR,
		_SnesPPU_PlaneLookup, sizeof(_SnesPPU_PlaneLookup));
	memcpy((void *)(PS2MEM_SNES_LOOKUP_ADDR +
			sizeof(_SnesPPU_PlaneLookup)),
		_SnesPPU_HFlipLookup, sizeof(_SnesPPU_HFlipLookup));
	#endif
}

void _DrawMask(Uint32 *pDest, SNMaskT *pMask, Int32 nPixels)
{
	Int32 iPixel;

	for (iPixel=0; iPixel < nPixels; iPixel++)
	{
		Uint8 uMask;

		uMask =	pMask->uMask8[iPixel >> 3] & (1<<(iPixel&7));

		pDest[iPixel] = uMask ? 0 : 0xFFFFFFF;
	}
}

void _DrawMask2(Uint32 *pDest, SNMaskT *pMask1, SNMaskT *pMask2, Int32 nPixels)
{
	Int32 iPixel;
	static Uint32 Lookup[4]= { 0x0, 0xFF, 0xFF00, 0xFFFFFF};

	for (iPixel=0; iPixel < nPixels; iPixel++)
	{
		Uint8 uMask1, uMask2;
		Uint32 uColor;

		uMask1 =	pMask1->uMask8[iPixel >> 3] & (1<<(iPixel&7));
		uMask2 =	pMask2->uMask8[iPixel >> 3] & (1<<(iPixel&7));

		uColor=0;
		if (uMask1) uColor+=1;
		if (uMask2) uColor+=2;

		pDest[iPixel] = Lookup[uColor];
	}
}

void SnesPPURender::RenderLine(Int32 iLine)
{
	m_iLastRenderedLine = -1;
	if (m_pTarget)
	{
		switch (m_pTarget->GetFormat()->uBitDepth)
		{
		case 16:
			RenderLine16(iLine);
			break;
		case 32:
			RenderLine32(iLine, 0);
			break;

		}
	}
}

Uint16 SnesPPURender::GetInternalCGRAMAddress(Uint32 uLine, Uint32 uHClock)
{
	/* Revive renders a whole scanline at once, but its 8-bit main buffer keeps
	   the actual CGRAM index selected for every output pixel.  After SyncPPU()
	   this is a substantially better model of the live palette bus than using
	   the CPU CGADD register (and costs no per-pixel side buffer). */
	if (!m_pRenderInfo || m_iLastRenderedLine != (Int32)uLine)
		return 0xFFFF;

	Int32 iX = (Int32)(uHClock >> 2) - 22;
	if (iX < 0) iX = 0;
	if (iX > 255) iX = 255;
	return m_pRenderInfo->BlendInfo.uMain8[iX];
}

void SnesPPURender::RenderLine16(Int32 iLine)
{
}

void SnesPPURender::UpdateCGRAM(Uint32 uAddr, Uint16 uData)
{
	SnesPPUInvalidateOutputCache();

#if CODE_PLATFORM == CODE_PS2
	/* Keep the cached native-hires palette coherent in O(1).  If brightness
	   changes, the first following hires line rebuilds all 256 entries. */
	if (_SnesPPU_HiresPaletteReady && uAddr < 256u)
	{
		_SnesPPU_HiresPalette16[uAddr] = SnesPPUColor15ToGS16(
			uData, _SnesPPU_HiresPaletteIntensity);
	}
#endif

	/* A video-skipped frame still updates emulated CGRAM in SnesPPU.  The
	   following rendered frame begins with UPDATE_ALL and uploads the complete
	   palette, so touching GS/CLUT state here would be pure duplicate work. */
	if (m_pTarget && m_pRenderInfo && m_pBlend)
	{
		m_pBlend->UpdatePaletteEntry(&m_pRenderInfo->BlendInfo, uAddr, uData, m_pPPU->GetIntensity());
	}
}

void SnesPPURender::UpdateOAM()
{
	SnesPPUInvalidateOutputCache();
	SetUpdateFlags(SNESPPURENDER_UPDATE_OBJ);
}

/* $2133.3 pseudo-hires alternates sub/main physical dots at 512-dot
   resolution. Revive's PS2 carrier is 256 wide, so collapse each pair in
   native SNES BGR555. This preserves the intended CRT transparency while
   avoiding a second full-width framebuffer. The alternating-dot behavior follows the public SNES PPU model;
   the 256-wide collapse is Revive's PS2 presentation choice. */
static _INLINE Uint16 _SnesPPUAveragePseudoHires15(Uint16 uMain, Uint16 uSub)
{
	Uint32 r = ((uMain & 0x001Fu) + (uSub & 0x001Fu)) >> 1;
	Uint32 g = (((uMain >> 5) & 0x001Fu) + ((uSub >> 5) & 0x001Fu)) >> 1;
	Uint32 b = (((uMain >> 10) & 0x001Fu) + ((uSub >> 10) & 0x001Fu)) >> 1;
	return (Uint16)(r | (g << 5) | (b << 10));
}

static void _SnesPPUBuildPseudoHiresLine(
	Uint16 *pOut, const SNPPUBlendInfoT *pInfo, const Uint16 *pCGRAM)
{
	Int32 i;
	for (i = 0; i < 256; ++i)
	{
		Uint16 uMain = (Uint16)(pCGRAM[pInfo->uMain8[i]] & 0x7FFFu);
		Uint16 uSub  = (Uint16)(pCGRAM[pInfo->uSub8[i]] & 0x7FFFu);
		pOut[i] = _SnesPPUAveragePseudoHires15(uMain, uSub);
	}
}

void SnesPPURender::RenderLine32(Int32 iLine, Bool bPlanar)
{
	SnesRender8pInfoT *pRenderInfo = m_pRenderInfo;
	SNPPUBlendInfoT *pBlendInfo = &pRenderInfo->BlendInfo;
	const SnesPPURegsT *pRegs  = m_pPPU->GetRegs();
	const Uint8 uBGMode = (Uint8)pRegs->bgmode & 7u;
	const Bool bPseudoHiresSimple =
		((pRegs->setini & SNESPPU_SETINI_PSEUDOHIR) != 0) &&
		(uBGMode != 5u && uBGMode != 6u) &&
		((pRegs->cgadsub & 0x3Fu) == 0) &&
		((pRegs->cgwsel & 0xC0u) == 0);
	const Bool bMode56HiresSimple =
		(uBGMode == 5u || uBGMode == 6u) &&
		((pRegs->cgadsub & 0x3Fu) == 0) &&
		((pRegs->cgwsel & 0xC0u) == 0);
#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE
	SnesPPUHiresLineCacheEntryT *pHiresLineCache = NULL;
	SnesPPUHiresLineStateT HiresLineState;
	Bool bHiresLineCachePromote = FALSE;
#endif

#if SNDBG_LOG
	{
		Uint8 uMode = (Uint8)pRegs->bgmode & 7u;
		Uint8 uSetIni = (Uint8)pRegs->setini;
		Uint8 uMainSub = ((Uint8)pRegs->tm | (Uint8)pRegs->ts) & 0x1Fu;

		g_DbgPPUModeLines[uMode]++;
		if (g_DbgPPULastMode != 0xFF && g_DbgPPULastMode != uMode)
			g_DbgPPUModeChanges++;
		g_DbgPPULastMode = uMode;

		if ((Uint8)pRegs->inidisp & 0x80u) g_DbgPPUForcedBlankLines++;
		if (((Uint8)pRegs->mosaic & 0x0Fu) &&
		    ((Uint8)pRegs->mosaic >> 4)) g_DbgPPUMosaicLines++;
		if ((uMode == 2u || uMode == 4u) &&
		    (uMainSub & (SNESPPU_MASK_BG1 | SNESPPU_MASK_BG2)))
			g_DbgPPUOffsetLines++;
		if (((Uint8)pRegs->tmw | (Uint8)pRegs->tsw) ||
		    ((Uint8)pRegs->cgwsel & 0xF0u)) g_DbgPPUWindowLines++;
		if ((Uint8)pRegs->cgadsub & 0x3Fu) g_DbgPPUColorMathLines++;
		if (((Uint8)pRegs->cgwsel & 0x01u) &&
		    (uMode == 3u || uMode == 4u || uMode == 7u))
			g_DbgPPUDirectColorLines++;
		if (uSetIni & 0x01u) g_DbgPPUInterlaceLines++;
		if (uSetIni & 0x02u) g_DbgPPUObjInterlaceLines++;
		if (uSetIni & 0x04u) g_DbgPPUOverscanLines++;
		if ((uSetIni & 0x08u) || uMode == 5u || uMode == 6u)
			g_DbgPPUHiresLines++;
		if (uSetIni & 0x40u) g_DbgPPUExtBGLines++;
	}
#endif

	/* OAM evaluation is part of PPU behavior even at brightness zero. Decode
	   changed OAM before the black-line shortcut and expose the sticky
	   STAT77 range/time-over flags for the line. Forced blank suppresses
	   sprite evaluation on hardware. */
	if (m_UpdateFlags & SNESPPURENDER_UPDATE_OBJ)
	{
#if SNDBG_LOG
		Uint32 _tObjUpdate = ProfCtrGetCycle();
#endif
		SNTARGET_BEGIN(_targetOBJUpdate);
		UpdateOBJ(pRenderInfo->uObjY, pRenderInfo->uObjSize);
		PROF_ENTER("UpdateOBJVisibility");
		UpdateOBJVisibility(pRenderInfo->uObjY, pRenderInfo->uObjSize,
			pRegs->oampri.w, SNESPPU_OBJ_NUM);
		PROF_LEAVE("UpdateOBJVisibility");
		SNTARGET_END(OBJ, _targetOBJUpdate);
#if SNDBG_LOG
		{
			Uint32 _dObjUpdate = ProfCtrGetCycle() - _tObjUpdate;
			g_TmgCycObj += _dObjUpdate;
			g_TmgCycObjUpdate += _dObjUpdate;
		}
#endif
		m_UpdateFlags &= ~SNESPPURENDER_UPDATE_OBJ;
	}
	if (!(pRegs->inidisp & 0x80u) &&
	    iLine >= 0 && iLine < SNPPU_MAXLINE)
	{
		m_pPPU->SetOBJStatus(m_ObjRangeOverLine[iLine],
		                     m_ObjTimeOverLine[iLine]);
	}

	/* Forced blank and master brightness zero both produce the same exact
	   black scanline. OAM evaluation above is retained for STAT77; BG,
	   window, palette and color-math dirty state is consumed on the first
	   later visible line, so fades cannot expose stale pixels. */
	if ((pRegs->inidisp & 0x80u) || !(pRegs->inidisp & 0x0Fu))
	{
		SNTARGET_BEGIN(_targetClear);
		m_pBlend->Clear(&m_pRenderInfo->BlendInfo, iLine);
		SNTARGET_END(Output, _targetClear);
		return;
	}

#if CODE_PLATFORM == CODE_PS2 && SNPPU_BG_CACHE
	/* The expensive native-hires path is reused only for exact, fully stable
	   Mode 5 lines.  Memory writes advance OutputGeneration; every visual PPU
	   register and the renderer's layer masks are compared byte-for-byte.
	   Sprites remain part of the cached final pixels, and any OAM change makes
	   the entry miss before it can be displayed. */
	if (uBGMode == 5u && bMode56HiresSimple &&
	    !(pRegs->inidisp & 0x80u) && pRegs->mosaic == 0 &&
	    iLine >= 0 && (Uint32)iLine < SNPPU_HIRES_LINE_CACHE_LINES)
	{
		Bool bSameState;

		_SnesPPUBuildHiresLineState(&HiresLineState, pRegs);
		pHiresLineCache = &_SnesPPU_HiresLineCache[iLine];
		bSameState = SnesPPUHiresLineCacheKeyMatches(
			&pHiresLineCache->Key, _SnesPPU_OutputGeneration,
			iLine, &HiresLineState);
		if (pHiresLineCache->uReady && bSameState)
		{
#if SNDBG_LOG
			g_DbgHiresLineCacheHits++;
#endif
			SNTARGET_BEGIN(_targetCachedHires);
			m_pBlend->ExecHires512(pHiresLineCache->uPixels, iLine);
			SNTARGET_END(Output, _targetCachedHires);
			return;
		}
		/* Two consecutive observations are required before paying the 1 KiB
		   store.  Animation and scrolling therefore miss without thrashing
		   EE memory, while a stable third frame takes the fast path. */
		bHiresLineCachePromote = bSameState;
		pHiresLineCache->uReady = FALSE;
#if SNDBG_LOG
		g_DbgHiresLineCacheMisses++;
#endif
	}
#if SNDBG_LOG
	else if (uBGMode == 5u)
	{
		g_DbgHiresLineCacheBypasses++;
	}
#endif
#endif

#if CODE_DEBUG && CODE_PLATFORM==CODE_PS2
static Bool bPrint = TRUE;
	if (bPrint)
	{
		printf("BlendInfo: %X\n", (Uint32)&pRenderInfo->BlendInfo);
		printf("Main: %X\n", (Uint32)pRenderInfo->Main);
		printf("Sub: %X\n", (Uint32)pRenderInfo->Sub);
		printf("BGPlanes: %X\n", (Uint32)pRenderInfo->BGPlanes);
		printf("Tiles: %X\n", (Uint32)pRenderInfo->Tiles);
		printf("Size= %X\n", sizeof(pRenderInfo));
		bPrint=FALSE;
	}
#endif

	{
		SNMaskT ColorMask[3];
		Bool bDirectMain = FALSE;
		Bool bFixedSub = FALSE;

		if (m_UpdateFlags & SNESPPURENDER_UPDATE_PAL)
		{
            m_pBlend->UpdatePalette(pBlendInfo, m_pPPU->GetCGData(), m_pPPU->GetIntensity());

			m_UpdateFlags &= ~SNESPPURENDER_UPDATE_PAL;
		}

		/* Tiles and decoded character rows are cached across scanlines. A VRAM
		   upload can replace either the tilemap or the character data without
		   changing scroll/base registers, so both update classes must invalidate
		   the cached VRAM addresses. This is especially visible after pause/map
		   screens and SuperFX text overlays. */
		if (m_UpdateFlags &
		    (SNESPPURENDER_UPDATE_BGSCR | SNESPPURENDER_UPDATE_BGCHR))
		{
            pRenderInfo->uBGVramAddr[0] = 0xFFFFFFFF;
            pRenderInfo->uBGVramAddr[1] = 0xFFFFFFFF;
            pRenderInfo->uBGVramAddr[2] = 0xFFFFFFFF;
            pRenderInfo->uBGVramAddr[3] = 0xFFFFFFFF;

			m_UpdateFlags &= ~(SNESPPURENDER_UPDATE_BGSCR |
			                   SNESPPURENDER_UPDATE_BGCHR);
		}

	    if (m_UpdateFlags & SNESPPURENDER_UPDATE_WINDOW)
        {
		DecodeWindows(pRenderInfo->WindowMask, pRenderInfo->BGWindow, iLine);
		m_UpdateFlags &= ~SNESPPURENDER_UPDATE_WINDOW;
        }

		// render line
		RenderLine8(iLine, pRenderInfo);
		m_iLastRenderedLine = iLine;
#if SNDBG_DEEP
        // Trace the source of the zoom/backdrop, before GS palette expansion.
        // Bounded to a few rows of periodic capture frames.
        // Also record dark-blue backdrop transitions between periodic captures.
        // Only two representative rows, with a cooldown, even in animated scenes.
        Bool zoomTransition = FALSE;
        if (iLine == 16 || iLine == 208)
        {
            static Bool previousBlue[2] = {FALSE, FALSE};
            static Uint32 lastTransition[2] = {0, 0};
            const unsigned slot = iLine == 16 ? 0 : 1;
            const Uint16 color = m_pPPU->GetCGData()[0];
            const unsigned r = color & 31u, g = (color >> 5) & 31u, b = color >> 10;
            const Bool blue = (uBGMode == 2 || uBGMode == 7) && b > r + 4 && b > g + 2;
            if (blue != previousBlue[slot] &&
                (!lastTransition[slot] || g_DbgCaptureFrameNo - lastTransition[slot] >= 60))
            {
                previousBlue[slot] = blue;
                lastTransition[slot] = g_DbgCaptureFrameNo;
                zoomTransition = TRUE;
            }
        }
        if ((g_DbgCaptureActive || zoomTransition) &&
            (uBGMode == 2 || uBGMode == 7) &&
            (iLine == 16 || iLine == 80 || iLine == 144 ||
             iLine == 168 || iLine == 169 || iLine == 208))
        {
            unsigned zero = 0;
            for (unsigned x = 0; x < 256; ++x)
                zero += pBlendInfo->uMain8[x] == 0;
            DLog("[snes-zoom-trace] f=%u y=%d mode=%u tm/ts/tmw/tsw=%02X/%02X/%02X/%02X cgw/cgad=%02X/%02X bright=%u pal0=%04X zero=%u px=%02X/%02X/%02X/%02X m7sel=%02X matrix=%04X/%04X/%04X/%04X center=%04X/%04X offset=%04X/%04X",
                 (unsigned)g_DbgCaptureFrameNo, (int)iLine, (unsigned)uBGMode,
                 (unsigned)pRegs->tm, (unsigned)pRegs->ts, (unsigned)pRegs->tmw,
                 (unsigned)pRegs->tsw, (unsigned)pRegs->cgwsel, (unsigned)pRegs->cgadsub,
                 (unsigned)m_pPPU->GetIntensity(), (unsigned)m_pPPU->GetCGData()[0], zero,
                 (unsigned)pBlendInfo->uMain8[0], (unsigned)pBlendInfo->uMain8[64],
                 (unsigned)pBlendInfo->uMain8[128], (unsigned)pBlendInfo->uMain8[255],
                 (unsigned)pRegs->m7sel, (unsigned)pRegs->m7a.w, (unsigned)pRegs->m7b.w,
                 (unsigned)pRegs->m7c.w, (unsigned)pRegs->m7d.w,
                 (unsigned)pRegs->m7x.w, (unsigned)pRegs->m7y.w,
                 (unsigned)pRegs->m7hofs.w, (unsigned)pRegs->m7vofs.w);
        }
#endif


#if CODE_PLATFORM == CODE_PS2
        /* Palette entry zero is the real backdrop, not transparent RGB.
           Guard its shadow against a stale transient palette after a
           mode/fade transition. Do not substitute black or change CGRAM. */
        const Uint16 backdrop = m_pPPU->GetCGData()[0];
        if (pBlendInfo->Pal->Color32[0] != SNPPUColorConvert15to32(backdrop))
        {
            m_pBlend->UpdatePaletteEntry(pBlendInfo, 0, backdrop, m_pPPU->GetIntensity());
#if SNDBG_LOG
            ++g_DbgCGRAMBackdropRepairs;
#endif
        }
#endif

#if SNDBG_LOG
		Uint32 _tColorMath = ProfCtrGetCycle();
#endif

#if CODE_PLATFORM == CODE_PS2
		/* If no main-screen source is selected by CGADSUB, the sub screen and
		   all add/sub masks are mathematically unable to change the result.
		   With main clipping disabled, the GS can expand the indexed main
		   line directly using a palette at the current brightness. */
		bDirectMain = !bPseudoHiresSimple && !bMode56HiresSimple &&
		              (pRegs->cgadsub & 0x3F) == 0 &&
		              (pRegs->cgwsel & 0xC0) == 0 &&
                      (m_pPPU->GetIntensity() == 15 ||
                       (!(pRegs->setini & SNESPPU_SETINI_PSEUDOHIR) &&
                        uBGMode != 5 && uBGMode != 6));
		/* CGWSEL.1 clear selects the fixed colour as the colour-math
		   operand.  In normal-resolution modes TS is not part of the picture,
		   so the PS2 backend can omit its empty texture while retaining the
		   exact window/add/sub masks. */
		bFixedSub = !bPseudoHiresSimple && !bMode56HiresSimple &&
		            !bDirectMain && !(pRegs->cgwsel & 0x02u);
#endif

		// determine color window mask for main screen
		// 0 = disabled (masked)
        // 1 = enabled
		if (!bDirectMain)
		{
			switch ((pRegs->cgwsel >> 6) & 3)
			{
			case 0:	// all the time
				SNMaskSet(&ColorMask[0]);
				break;
			case 1: // inside color window
				SNMaskCopy(&ColorMask[0], &pRenderInfo->BGWindow[SNPPU_BGWINDOW_COLOR]);
				break;
			case 2:	// outside color window
				SNMaskNOT(&ColorMask[0], &pRenderInfo->BGWindow[SNPPU_BGWINDOW_COLOR]);
				break;
			case 3: // confirmed: never.
			default:
				SNMaskClear(&ColorMask[0]);
				break;
			}

			// determine color window mask for sub screen
			// 0 = disabled (masked)
			// 1 = enabled
			switch ((pRegs->cgwsel >> 4) & 3)
			{
			case 0:	// enabled all the time (only when add/sub layers of main screen are opaque)
				SNMaskCopy(&ColorMask[1], &pRenderInfo->MainAddSubMask);
				break;
			case 1: // inside color window
				SNMaskAND(&ColorMask[1], &pRenderInfo->MainAddSubMask, &pRenderInfo->BGWindow[SNPPU_BGWINDOW_COLOR]);
				break;
			case 2:	// outside color window
				SNMaskANDN(&ColorMask[1], &pRenderInfo->MainAddSubMask, &pRenderInfo->BGWindow[SNPPU_BGWINDOW_COLOR]);
				break;
			case 3: // confirmed: never
			default:
				SNMaskClear(&ColorMask[1]);
				break;
			}

			// determine pixels that are subject to 1/2 color add/sub
			// these are the:
			//      layers of the mainscreen that are set in the cgadsub register that are not obscured by color window
			//      ANDed with the enabled pixels of the subscreen (opaque, fixed color, and windowed)
			// Quoth: "in the back color constant area on the sub screen, it does not	become 1/2"
			// there will never be a case where 1/2 is applied to a main or subscreen color that has been masked by color window
			if (pRegs->cgadsub & 0x40)
			{
				// 0 = disabled
				// 1 = 1/2 add sub enabled
				SNMaskAND(&ColorMask[2], &pRenderInfo->SubAddSubMask, &ColorMask[1]);
				SNMaskAND(&ColorMask[2], &ColorMask[2], &ColorMask[0]);
			} else
			{
				// 1/2 disabled
				SNMaskClear(&ColorMask[2]);
			}
		}

#if CODE_PLATFORM == CODE_PS2
		/* CGADSUB selects sources, not necessarily visible pixels. Once the
		   effective math mask is empty, an unclipped normal
		   line has exactly the same result as palette-expanded main pixels.
		   Native/pseudo hires still need both screens as visible dots. */
		if (!bDirectMain && !(pRegs->setini & SNESPPU_SETINI_PSEUDOHIR) &&
		    (pRegs->bgmode & 7) != 5 && (pRegs->bgmode & 7) != 6 &&
		    (pRegs->cgwsel & 0xC0) == 0 &&
		    (SNMaskIsEmpty(&ColorMask[1]) ||
		     SnesPPUMathIsIdentity(&ColorMask[1], &ColorMask[2],
		        &pRenderInfo->SubAddSubMask, (pRegs->cgwsel & 0x02u) != 0,
		        SNPPUColorConvert15to32(pRegs->coldata))))
		{
			bDirectMain = TRUE;
			bFixedSub = FALSE;
		}
#endif

		// perform color blending of main+sub
		SNTARGET_BEGIN(_targetOutput);
#if SNDBG_LOG
		g_TmgCycColorMath += ProfCtrGetCycle() - _tColorMath;
		Uint32 _tBlend = ProfCtrGetCycle();
#endif
#if CODE_PLATFORM == CODE_PS2
        /* The ordinary output texture is 512-dot BGR555. Use the existing
           finalized-line DMA path, keeping indexed CGRAM data unmodified.
           Math/clip/pseudo-hires combinations still require a separate compositor. */
        if (uBGMode == 7 && (pRegs->cgwsel & 1) &&
            !(pRegs->setini & SNESPPU_SETINI_PSEUDOHIR) &&
            !(pRegs->cgadsub & 0x3F) && !(pRegs->cgwsel & 0xC0))
        {
            Uint16 pixels[512] _ALIGN(64);
            SnesPPUMode7DirectLine(pixels, pBlendInfo->uMain8,
                pRenderInfo->Main[SNPPU_BGPLANE_LAYER0].uMask32,
                pRenderInfo->Main[SNPPU_BGPLANE_PLANE7].uMask32,
                m_pPPU->GetCGData(), m_pPPU->GetIntensity());
            m_pBlend->ExecHires512(pixels, iLine);
        }
        else
#endif
        if (bMode56HiresSimple)
        {
#if CODE_PLATFORM == CODE_PS2
			_SnesPPUPrepareHiresPalette(m_pPPU->GetCGData(), m_pPPU->GetIntensity());
			Uint16 *pCachePixels = NULL;
#if SNPPU_BG_CACHE
			if (pHiresLineCache && bHiresLineCachePromote)
				pCachePixels = pHiresLineCache->uPixels;
#endif
			Bool bProduced = m_pBlend->ExecHiresIndexed(
				pBlendInfo->uMain8, pBlendInfo->uSub8,
				_SnesPPU_HiresPalette16, iLine, pCachePixels);
#if SNPPU_BG_CACHE
			if (pHiresLineCache)
			{
				if (bHiresLineCachePromote)
					pHiresLineCache->uReady = bProduced;
				else
					SnesPPUHiresLineCacheSetKey(&pHiresLineCache->Key,
						_SnesPPU_OutputGeneration, iLine, &HiresLineState);
			}
#else
			(void)bProduced;
#endif
#else
			m_pBlend->Exec(
				pBlendInfo, iLine, pRegs->coldata, ColorMask,
				(pRegs->cgadsub & 0x80), m_pPPU->GetIntensity(),
				FALSE);
#endif
		}
		else if (bPseudoHiresSimple)
		{
			m_iLastRenderedLine = -1; // indexed data is replaced by a transient CLUT
			Uint16 PseudoCGRAM[256] _ALIGN(16);
			Int32 i;
			_SnesPPUBuildPseudoHiresLine(
				PseudoCGRAM, pBlendInfo, m_pPPU->GetCGData());
			for (i = 0; i < 256; ++i)
				pBlendInfo->uMain8[i] = (Uint8)i;

			/* Upload the collapsed line as a transient 256-entry CLUT. Exec
			   snapshots it into the DMA staging area, so restoring the real
			   CGRAM immediately afterward is safe for the next scanline. */
			m_pBlend->UpdatePalette(
				pBlendInfo, PseudoCGRAM, m_pPPU->GetIntensity());
			m_pBlend->Exec(
				pBlendInfo, iLine, 0, NULL, FALSE,
				m_pPPU->GetIntensity(), FALSE);
			/* Do not upload the real CGRAM again on every pseudo-hires line.
			   Mark it dirty instead; the normal path restores it only when a
			   subsequent non-pseudo line actually needs it. */
			m_UpdateFlags |= SNESPPURENDER_UPDATE_PAL;
		}
		else
		{
			m_pBlend->Exec(
				pBlendInfo,
				iLine,
				pRegs->coldata,
				bDirectMain ? NULL : ColorMask,
				(pRegs->cgadsub & 0x80),
				m_pPPU->GetIntensity(),
				bFixedSub
				);
		}
#if SNDBG_LOG
		g_TmgCycBlend += ProfCtrGetCycle() - _tBlend;
#endif
		SNTARGET_END(Output, _targetOutput);
	}
}

#if CODE_PLATFORM == CODE_PS2
#include "snppublend_gs.h"
/* TBPs of the blender scratchpad slab and the SNES output texture, both
   allocated via gsKit's VRAM allocator in MainLoopInit() after the
   mode-specific framebuffers. A zero address is a fatal boot-time VRAM
   allocation failure, so MainLoopInit() never reaches this renderer then. */
extern Uint32 _MainLoop_uOutTexTBP;
static SNPPUBlendGS *_Blend;

void SnesPPURenderResetVideoBackend()
{
    if (_Blend)
    {
        delete _Blend;
        _Blend = NULL;
    }
}
#else

#include "snppublend_c.h"
static SNPPUBlendC _Blend;

void SnesPPURenderResetVideoBackend()
{
}
#endif

#if !SNPPURENDER_INFOSCRATCHPAD
static SnesRender8pInfoT _RenderInfo;
#endif

//static SNPPUBlendMM _Blend;

void SnesPPURender::BeginRender(CRenderSurface *pTarget)
{
#if CODE_PLATFORM == CODE_PS2
	if (!_Blend)
	{
		_Blend = new SNPPUBlendGS(
		                          _MainLoop_uOutTexTBP);
	}
	m_pBlend = _Blend;
#else
	m_pBlend = &_Blend;
#endif

    #if SNPPURENDER_INFOSCRATCHPAD
    m_pRenderInfo = (SnesRender8pInfoT *)PS2_RENDERINFOADDR;
	#else
    m_pRenderInfo = &_RenderInfo;
	#endif

	for (Int32 iBG = 0; iBG < 4; ++iBG)
		m_pRenderInfo->BGMaskClass[iBG] = 0;

	m_pTarget = pTarget;
	m_iLastRenderedLine = -1;
	if (pTarget)
	{
		pTarget->Lock();
		pTarget->SetLineOffset(1);
        m_pBlend->Begin(pTarget);
	}

    SetUpdateFlags(SNESPPURENDER_UPDATE_ALL);

    if (!_SnesPPU_bInitialized)
    {
	    _BuildPlaneLookup();
        _SnesPPU_bInitialized = TRUE;
    }
}

void SnesPPURender::EndRender()
{
    #if CODE_PLATFORM == CODE_PS2
	if (m_pTarget)
		DmaSyncSprToRam();
    #endif

	if (m_pTarget)
	{
        m_pBlend->End();
        m_pBlend = NULL;
        m_pTarget->Unlock();
	}

    m_pRenderInfo=NULL;
	m_pTarget=NULL;
}

void SnesPPURender::UpdateVRAM(Uint32 uVramAddr)
{
	UpdateVRAMRange(uVramAddr, 1);
}

void SnesPPURender::UpdateVRAMRange(Uint32 uVramAddr, Uint32 nWords)
{
	SnesPPUInvalidateChrCache(uVramAddr, nWords);

	/* O cache CHR exclusivo de OBJ ja foi invalidado acima. Estes bits
	   atualizam os dados derivados de BG/tilemap na proxima scanline. */
	SetUpdateFlags(SNESPPURENDER_UPDATE_BGSCR |
	               SNESPPURENDER_UPDATE_BGCHR);
}
