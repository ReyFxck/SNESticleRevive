/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snppublend gs behavior for SNES picture processing.
 */

#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "prof.h"
#include "snmask.h"
#include "rendersurface.h"
#include "snppurender.h"
#include "snppublend_gs.h"
#include "snppucolor.h"
#include "snppudirectprobe.h"
#include "sndbglog.h"

#include <tamtypes.h>
extern "C" {

#include <kernel.h>
#include "ps2dma.h"
#include "gpfifo.h"
#include "gpprim.h"
#include "gs.h"
#include "gslist.h"
#include "ps2mem.h"
#include "gskit_backend.h"
#include "snes_carrier.h"
}

/* Native 512-dot lines are finalized by the EE and staged in scratchpad.
   The GS only transfers/presents them; no VIF/VU synchronization is needed
   for this branch-heavy indexed-pixel workload. */
#define SNPPU_DMA_HIRES_OFFSET (8 * 1024)
#define SNPPU_DMA_HIRES_ADDR \
	(PS2MEM_SCRATCHPAD + SNPPU_DMA_HIRES_OFFSET)
#define SNPPU_DMA_HIRES_BYTES (512 * sizeof(Uint16))

/* The PPU render info ends below 6 KiB. These 2 KiB are exclusively
   renderer-owned between Begin/End; the SPC mixer borrows scratchpad
   only after End. The GIF staging region still starts at 8 KiB. */
#define SNPPU_GS_PALETTE_OFFSET (6 * 1024)
#if SNPPU_GS_SCRATCH_LUT
typedef char SNPPUGSPaletteLayoutCheck[
    (sizeof(SnesRender8pInfoT) <= SNPPU_GS_PALETTE_OFFSET &&
     SNPPU_GS_PALETTE_OFFSET + sizeof(SnesPPUProbePaletteTables) <= SNPPU_DMA_HIRES_OFFSET) ? 1 : -1];
#endif

SnesPPUProbePaletteTables &SNPPUBlendGS::ProbeTables()
{
#if SNPPU_GS_SCRATCH_LUT
    return *(SnesPPUProbePaletteTables *)(PS2MEM_SCRATCHPAD + SNPPU_GS_PALETTE_OFFSET);
#else
    return m_ProbeTables;
#endif
}

/* Three contiguous carrier rows fit before the scratchpad lookup table. */
#define SNPPU_RAW_BATCH_LINES 3u
typedef char SNPPURawBatchLayoutCheck[
    (sizeof(SnesRender8pInfoT) <= SNPPU_DMA_HIRES_OFFSET &&
     SNPPU_DMA_HIRES_OFFSET + SNPPU_RAW_BATCH_LINES * SNPPU_DMA_HIRES_BYTES <= PS2MEM_SNES_LOOKUP_OFFSET &&
     PS2MEM_SNES_LOOKUP_OFFSET + PS2MEM_SNES_LOOKUP_SIZE <= 16 * 1024) ? 1 : -1];

#if SNDBG_LOG
#define SNPPU_GS_DIAG_SAMPLES 8
struct SNPPUGSDiagT
{
	Uint32 Session;
	Uint32 Frames;
	Uint32 Lines;
	Uint32 SyncCalls;
	Uint32 SyncCycles;
	Uint32 CopyCycles;
	Uint32 KickCycles;
	Uint32 CopyBytes;
	Uint32 PaletteUploads;
	Uint32 PaletteFullUploads;
	Uint32 PaletteSparseUploads;
	Uint32 PaletteTransferBytes;
	Uint32 IntensityLines;
	Uint32 BlackLines;
	Uint32 BlackSpans;
	Uint32 DirectMainLines;
	Uint32 DimDirectLines;
	Uint32 FixedSubLines;
	Uint32 StageMismatch;
    // Sparse samples of finalized RGB, separate from DMA staging checks.
    Uint32 PixelSamples, PixelMismatch, BackdropSamples, BackdropBlue, BlueSamples, BackdropLutRepairs, BackdropDarkBlue;
    Uint32 SampleLine, SampleX, SampleIndices, SampleFlags;
    Uint32 SamplePalette0, SampleFixed, SampleExpected, SampleOutput;
	Uint32 SourceHash;
	Uint32 StageHash;
	Uint32 Expected[SNPPU_GS_DIAG_SAMPLES];
	Bool   HasExpected;
};

static SNPPUGSDiagT _SNPPUGSDiag;

static void _SNPPUGSDiagEnsureSession(void)
{
	if (_SNPPUGSDiag.Session != g_DbgSessionId)
	{
		memset(&_SNPPUGSDiag, 0, sizeof(_SNPPUGSDiag));
		_SNPPUGSDiag.Session = g_DbgSessionId;
	}
}

#if SNDBG_DEEP
static Uint32 _SNPPUGSSample(const Uint32 *pInfo,
	                          Uint32 *pSamples)
{
	const Uint32 *pWords = (const Uint32 *)pInfo;
	const Uint32 nWords = SNPPU_DMA_HIRES_BYTES / sizeof(Uint32);
	Uint32 h = 2166136261u;
	Uint32 i;

	for (i = 0; i < SNPPU_GS_DIAG_SAMPLES; i++)
	{
		Uint32 uIndex = (nWords - 1) * i / (SNPPU_GS_DIAG_SAMPLES - 1);
		Uint32 uValue = pWords[uIndex];
		if (pSamples)
			pSamples[i] = uValue;
		h ^= uValue;
		h *= 16777619u;
	}
	return h;
}

static void _SNPPUGSValidateStage(const Uint32 *pInfo)
{
	Uint32 uSamples[SNPPU_GS_DIAG_SAMPLES];
	Uint32 i;

	if (!_SNPPUGSDiag.HasExpected)
		return;

	_SNPPUGSDiag.StageHash = _SNPPUGSSample(pInfo, uSamples);
	for (i = 0; i < SNPPU_GS_DIAG_SAMPLES; i++)
	{
		if (uSamples[i] != _SNPPUGSDiag.Expected[i])
		{
			_SNPPUGSDiag.StageMismatch++;
			break;
		}
	}
}
#endif
#endif

void SNPPUBlendGS::UpdatePaletteEntry(SNPPUBlendInfoT *pInfo, Uint32 uAddr, Uint32 uData, Uint32 uIntensity)
{
    PaletteT *pPal = pInfo->Pal;

	uData = SNPPUColorConvert15to32(uData & 0x7FFF);

	if (uAddr > 0)
	{
		uData |= 0x80000000;
	}

	// swap 8 and 0x10 of addr
	uAddr = (uAddr & ~0x18) | ((uAddr & 0x10) >> 1) | ((uAddr & 0x08) << 1);

	if (pPal->Color32[uAddr] != uData)
	{
		pPal->Color32[uAddr] = uData;
        m_ProbePairCache.Invalidate();
        if (m_bProbeLutReady) {
            unsigned i = (uAddr & ~0x18u) | ((uAddr & 0x10u) >> 1) | ((uAddr & 8u) << 1);
            ProbeTables().Set(i, uData, SNES_CARRIER_NATIVE_HIRES, m_ProbeFixedCache);
            m_DimLut.Set(i, ProbeTables().packed[i]);
            m_BackdropLut.PaletteEntry(ProbeTables(), i);
        }
        else
            m_BackdropLut.Invalidate();
	}
}

void SNPPUBlendGS::UpdatePalette(SNPPUBlendInfoT *pInfo, Uint16 *pCGRam, Uint32 uIntensity)
{
	Int32 iEntry;
    PaletteT *pPal = pInfo->Pal;

	PROF_ENTER("SNPPUBlendUpdatePalette");

	m_bProbeLutReady = FALSE;
    m_DimLut.Reset();
    m_BackdropLut.Invalidate();
    m_ProbePairCache.Invalidate();
	pPal->Color32[0] = SNPPUColorConvert15to32(pCGRam[0]);
	for (iEntry=1; iEntry < 256; iEntry++)
	{
		Uint32 uAddr = iEntry;

		uAddr = (uAddr & ~0x18) | ((uAddr & 0x10) >> 1) | ((uAddr & 0x08) << 1);

		// set palette entry (with alpha set)
		pPal->Color32[uAddr] = SNPPUColorConvert15to32(pCGRam[iEntry]) | 0x80000000;
	}

	PROF_LEAVE("SNPPUBlendUpdatePalette");
}

static void _GPFifoUploadTextureTracked(int TBP, int TBW, int xofs,
	int yofs, int pxlfmt, void *tex, int wpxls, int hpxls,
	Uint64 **ppTrxPos, SNPPURawTransferT *pDirectList = NULL)
{
    int numq;

    numq = wpxls * hpxls;
    switch (pxlfmt)
    {
    case 0x00: numq = (numq >> 2) + ((numq & 0x03) != 0 ? 1 : 0); break;
    case 0x02: numq = (numq >> 3) + ((numq & 0x07) != 0 ? 1 : 0); break;
    case 0x13: numq = (numq >> 4) + ((numq & 0x0f) != 0 ? 1 : 0); break;
    case 0x14: numq = (numq >> 5) + ((numq & 0x1f) != 0 ? 1 : 0); break;
    default:   numq = 0;
    }

    GSGifTagOpenAD();

    GSGifRegAD(GS_REG_BITBLTBUF,GS_SET_BITBLTBUF( 0, (TBW/64), pxlfmt,  (TBP/256), (TBW/64), pxlfmt));
	if (ppTrxPos)
		*ppTrxPos = (Uint64 *)GSListGetUncachedPtr();
    GSGifRegAD(GS_REG_TRXPOS,GS_SET_TRXPOS(0,0,xofs,yofs,0));
	if (pDirectList)
		pDirectList->pDirectTrxReg = (Uint64 *)GSListGetUncachedPtr();
    GSGifRegAD(GS_REG_TRXREG,GS_SET_TRXREG(wpxls, hpxls));
    GSGifRegAD(GS_REG_TRXDIR,GS_SET_TRXDIR(0));

    GSGifTagCloseAD();

    // image gif tag
	if (pDirectList)
		pDirectList->pDirectImageCount = (Uint16 *)GSListGetUncachedPtr();
    GSGifTagImage(numq);

    // close last dma cnt
    GSDmaCntClose();

    // dma image data
	if (pDirectList)
		pDirectList->pDirectRefCount = (Uint16 *)GSListGetUncachedPtr();
    GSDmaRef((Uint128 *)tex, numq);

    // start new dma cnt
    GSDmaCntOpen();
}

void SNPPUBlendGS::Begin(CRenderSurface *pTarget)
{
    m_bProbeLutReady = FALSE;
    m_DimLut.Reset();
    // Fixed-effect cache is keyed by real source color and effect; it lives in EE RAM.
#if SNDBG_LOG
	_SNPPUGSDiagEnsureSession();
	/* End() ja esperou a ultima chain. O mixer de audio tambem usa o
	   scratchpad entre quadros, portanto uma expectativa antiga nao deve ser
	   comparada com o primeiro scanline do quadro seguinte. */
	_SNPPUGSDiag.HasExpected = FALSE;
#endif
    m_pTarget = pTarget;
#if SNDBG_LOG
    if (m_pTarget) GSK_RasterBegin();
#endif
	if (!m_pTarget)
	{
		return;
	}
    GSGifTagOpenAD();

	/* gsKit's SCISSOR is sized for the display FB (256x240 in 240p),
       not the offscreen SNES carrier. Reset before raw drawing. */
    GSGifRegAD(GS_REG_SCISSOR_1, GS_SET_SCISSOR(0, SNES_CARRIER_WIDTH - 1, 0, 255));
    GSGifRegAD(GS_REG_TEXCLUT,256/64);

	GSGifRegAD(GS_REG_TEXA,GS_SET_TEXA(0x00,0,0x80));

    // clamp_1
	GSGifRegAD(GS_REG_CLAMP_1,GS_SET_CLAMP(0, 0, 0, 0, 0, 0));

    // tex1_1
    GSGifRegAD(GS_REG_TEX1_1, 0x000);

    GSGifTagCloseAD();

    GPFifoPause();
}

void SNPPUBlendGS::End()
{
	if (!m_pTarget)
	{
		return;
	}

	FlushRawLines();
#if SNDBG_LOG
    GSK_RasterEnd();
#endif
	// wait for previous dma to finish
#if SNDBG_LOG
	{
		Uint32 uStart = ProfCtrGetCycle();
		DmaSyncGIF();
		_SNPPUGSDiag.SyncCycles += ProfCtrGetCycle() - uStart;
		_SNPPUGSDiag.SyncCalls++;
		#if SNDBG_DEEP
		_SNPPUGSValidateStage(
			(const Uint32 *)SNPPU_DMA_HIRES_ADDR);
		#endif
		_SNPPUGSDiag.HasExpected = FALSE;
	}
#else
    DmaSyncGIF();
#endif

    GPFifoResume();

    /* MainLoopRender restores FRAME/XYOFFSET/SCISSOR in GSK_ResetFrame
       before queuing any frontend draw. The old raw restore reached GIF
       only AFTER that queue, adding an unnecessary DMA and cache flush.
       Keep the builder handoff, raw DMA wait and texture invalidate. */

    /* The blender has just uploaded final pixels into _OutTex via raw GIF
       DMA (BITBLTBUF.DBP = uOutAddr). The next gsKit textured prim that
       samples _OutTex (PolyTexture(&_OutTex) + PolyRect in
       MainLoopRender) needs an explicit TEXFLUSH before sampling, or
       the GS hardware texture cache will keep serving the stale
       texels it cached on the previous frame. Without this, on
       hardware and on emulators, the visible output is whatever was
       in the texture cache before the blender ran - typically a
       mostly-black screen, with a brief correct frame whenever some
       other path (e.g. menu font upload via GPPrimUploadTexture, on
       L2+R2 or on menu redraw) happens to call
       GSK_InvalidateTextureCache for an unrelated reason. Hooking
       the invalidate here closes that race so every gsKit sample of
       _OutTex sees the fresh blender output. */
    GSK_InvalidateTextureCache();

#if SNDBG_LOG
	_SNPPUGSDiagEnsureSession();
	_SNPPUGSDiag.Frames++;
	if (_SNPPUGSDiag.Frames >= SNDBG_FRAME_PERIOD)
	{
		Uint32 uLines = _SNPPUGSDiag.Lines ? _SNPPUGSDiag.Lines : 1;
		Uint32 uSync = _SNPPUGSDiag.SyncCalls ? _SNPPUGSDiag.SyncCalls : 1;
		DLog("[snes-gs] frames/lines=%u/%u avgcyc sync/copy/kick=%u/%u/%u avg-copy-bytes=%u pal-uploads/full/sparse=%u/%u/%u pal-gif-bytes=%u intensity-lines=%u direct-main-lines=%u fixed-sub-lines=%u black-lines=%u black-spans=%u ticks-sync/copy/kick=%u/%u/%u sync-calls=%u dim-direct-lines=%u",
			(unsigned)_SNPPUGSDiag.Frames, (unsigned)_SNPPUGSDiag.Lines,
			(unsigned)(_SNPPUGSDiag.SyncCycles / uSync),
			(unsigned)(_SNPPUGSDiag.CopyCycles / uLines),
			(unsigned)(_SNPPUGSDiag.KickCycles / uLines),
			(unsigned)(_SNPPUGSDiag.CopyBytes / uLines),
			(unsigned)_SNPPUGSDiag.PaletteUploads,
			(unsigned)_SNPPUGSDiag.PaletteFullUploads,
			(unsigned)_SNPPUGSDiag.PaletteSparseUploads,
			(unsigned)_SNPPUGSDiag.PaletteTransferBytes,
			(unsigned)_SNPPUGSDiag.IntensityLines,
			(unsigned)_SNPPUGSDiag.DirectMainLines,
			(unsigned)_SNPPUGSDiag.FixedSubLines,
			(unsigned)_SNPPUGSDiag.BlackLines,
			(unsigned)_SNPPUGSDiag.BlackSpans,
			(unsigned)_SNPPUGSDiag.SyncCycles,
			(unsigned)_SNPPUGSDiag.CopyCycles,
			(unsigned)_SNPPUGSDiag.KickCycles,
			(unsigned)_SNPPUGSDiag.SyncCalls,
            (unsigned)_SNPPUGSDiag.DimDirectLines);
        DLog("[snes-gs-pair] lookups/misses/skipped=%u/%u/%u",
            (unsigned)m_ProbePairCache.totalProbes, (unsigned)m_ProbePairCache.totalMisses,
            (unsigned)m_ProbePairCache.skipped);
        m_ProbePairCache.totalProbes = m_ProbePairCache.totalMisses = m_ProbePairCache.skipped = 0;
        DLog("[snes-gs-cell] lookups/misses/skipped=%u/%u/%u",
            (unsigned)m_ProbePairCache.totalCellProbes, (unsigned)m_ProbePairCache.totalCellMisses,
            (unsigned)m_ProbePairCache.cellSkipped);
        m_ProbePairCache.totalCellProbes = m_ProbePairCache.totalCellMisses = m_ProbePairCache.cellSkipped = 0;
        DLog("[snes-gs-pixels] samples/mismatch/backdrop/backdrop-blue/blue=%u/%u/%u/%u/%u lut-repairs=%u example y/x=%u/%u main/sub=%02X/%02X flags=%02X pal0/fixed/expected/output=%08X/%08X/%08X/%08X dark-backdrop-blue=%u",
            (unsigned)_SNPPUGSDiag.PixelSamples, (unsigned)_SNPPUGSDiag.PixelMismatch,
            (unsigned)_SNPPUGSDiag.BackdropSamples, (unsigned)_SNPPUGSDiag.BackdropBlue,
            (unsigned)_SNPPUGSDiag.BlueSamples, (unsigned)_SNPPUGSDiag.BackdropLutRepairs,
            (unsigned)_SNPPUGSDiag.SampleLine, (unsigned)_SNPPUGSDiag.SampleX,
            (unsigned)(_SNPPUGSDiag.SampleIndices & 255u),
            (unsigned)(_SNPPUGSDiag.SampleIndices >> 8),
            (unsigned)_SNPPUGSDiag.SampleFlags, (unsigned)_SNPPUGSDiag.SamplePalette0,
            (unsigned)_SNPPUGSDiag.SampleFixed, (unsigned)_SNPPUGSDiag.SampleExpected,
            (unsigned)_SNPPUGSDiag.SampleOutput, (unsigned)_SNPPUGSDiag.BackdropDarkBlue);
		#if SNDBG_DEEP
		DLog("[snes-gs-deep] mismatch stage/copy=%u/0",
			(unsigned)_SNPPUGSDiag.StageMismatch);
		DLog("[snes-gs-deep] sampled cpu/stage hash=%08X/%08X rowbytes=%u renderbytes=%u stage=%08X",
			(unsigned)_SNPPUGSDiag.SourceHash,
			(unsigned)_SNPPUGSDiag.StageHash,
			(unsigned)SNPPU_DMA_HIRES_BYTES,
			(unsigned)sizeof(SnesRender8pInfoT),
			(unsigned)SNPPU_DMA_HIRES_ADDR);
		#endif
		memset(&_SNPPUGSDiag, 0, sizeof(_SNPPUGSDiag));
		_SNPPUGSDiag.Session = g_DbgSessionId;
	}
#endif

    // The SPC mixer can overwrite scratchpad after End; no palette access
    // may trust those tables until the next rendered frame rebuilds them.
    m_bProbeLutReady = FALSE;
    m_pTarget = NULL;
}

SNPPUBlendGS::SNPPUBlendGS(Uint32 uOutAddr)
    : m_uOutAddr(uOutAddr), m_pHiresTrxPos(NULL), m_bHiresDmaListReady(FALSE),
      m_nRawLines(0), m_nRawTransferLines(0), m_iRawFirstLine(0), m_bProbeLutReady(FALSE)
{
    m_ProbeFixedCache.Reset();
    m_ProbePairCache.Reset();
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    // Check the actual MMI instructions once per renderer construction;
    // retain the bit-exact scalar path if a native check fails.
    SnesPPUProbeMmiReady = SnesPPUProbeCheckNativeMath();
#if SNDBG_LOG
    DLog("[snes-gs-mmi-math] self-test=%s vectors=4096",
         SnesPPUProbeMmiReady ? "pass" : "fallback");
#endif
#endif
#if SNDBG_LOG
    DLog("[snes-gs-layout] renderer=ee-raw vram out=%X scratch render/stage=%08X/%08X bytes=%u/%u carrier=%ux256 psm=%u scratch-lut=%u lut=%08X",
        (unsigned)uOutAddr, (unsigned)PS2MEM_SCRATCHPAD,
        (unsigned)SNPPU_DMA_HIRES_ADDR, (unsigned)sizeof(SnesRender8pInfoT),
        (unsigned)(SNPPU_RAW_BATCH_LINES * SNPPU_DMA_HIRES_BYTES),
        SNES_CARRIER_WIDTH, SNES_CARRIER_PSM, SNPPU_GS_SCRATCH_LUT,
        (unsigned)(unsigned long)&ProbeTables());
#endif
}

void SNPPUBlendGS::Exec(SNPPUBlendInfoT *pInfo, Int32 iLine,
    Uint32 uFixedColor32, SNMaskT *pColorMask, Bool bAddSub,
    Uint32 uIntensity, Bool bFixedSub, Bool bBackdropAdd)
{
    if (!m_pTarget || iLine < 0 || iLine >= 256) return;
    const Bool bApplyIntensity = uIntensity < 15;
    const Bool bDirectMain = pColorMask == NULL;
    Uint32 *pStage = BeginRawLine(iLine);
#if SNDBG_LOG
    Uint32 start = ProfCtrGetCycle();
#endif
    SnesPPUProbePaletteTables &tables = ProbeTables();
    if (!m_bProbeLutReady)
    {
        tables.Rebuild(pInfo->Pal->Color32, SNES_CARRIER_NATIVE_HIRES, m_ProbeFixedCache);
        m_ProbePairCache.Invalidate();
        m_bProbeLutReady = TRUE;
    }
    // The raw carrier uses two independent representations of CGRAM.
    // Keep entry zero coherent even if a transient line invalidated one.
    const Uint32 backdrop = pInfo->Pal->Color32[0];
    if (tables.RepairBackdrop(backdrop, SNES_CARRIER_NATIVE_HIRES, m_ProbeFixedCache))
    {
        m_DimLut.Set(0, tables.packed[0]);
        m_BackdropLut.Invalidate();
        m_ProbePairCache.Invalidate();
#if SNDBG_LOG
        ++_SNPPUGSDiag.BackdropLutRepairs;
#endif
    }
    const Uint32 *dimLut = bApplyIntensity ?
        m_DimLut.TryGet(tables.packed, uIntensity, SNES_CARRIER_NATIVE_HIRES) : NULL;
    const Uint32 *directLut = bDirectMain ? (bApplyIntensity ? dimLut : tables.lut) : NULL;
    const Uint8 *subRow = bBackdropAdd && pInfo->pBackdropSub ?
        pInfo->pBackdropSub : pInfo->uSub8;
    const Uint8 *subOpacity = bBackdropAdd ? pInfo->pBackdropOpacity : NULL;
    if (directLut)
        SnesPPUProbeFastDirect(pStage, pInfo->uMain8, directLut);
    else if (bBackdropAdd)
        m_BackdropLut.Compose(pStage, pInfo->uMain8, subRow,
            pColorMask[1].uMask8, tables, SNPPUColorConvert15to32(uFixedColor32), subOpacity);
    else
        SnesPPUProbeComposeFast<SNES_CARRIER_NATIVE_HIRES,true>(
            pStage, pInfo->uMain8, pInfo->uSub8, tables.lut,
            tables.packed,
            pColorMask ? pColorMask[0].uMask8 : NULL,
            pColorMask ? pColorMask[1].uMask8 : NULL,
            pColorMask ? pColorMask[2].uMask8 : NULL,
            SNPPUColorConvert15to32(uFixedColor32), bFixedSub,
            bAddSub, uIntensity, &m_ProbeFixedCache, &m_ProbePairCache, dimLut);
#if SNDBG_LOG
    const Uint32 ticks = ProfCtrGetCycle() - start;
    _SNPPUGSDiag.CopyCycles += ticks;
    const unsigned blendKind = bDirectMain ? 0u : bFixedSub ? 2u : 4u;
    g_DbgFrameBlendTicks[blendKind + unsigned(bApplyIntensity != FALSE)] += ticks;
    if (bDirectMain && !bApplyIntensity) ++_SNPPUGSDiag.DirectMainLines;
    if (directLut && bApplyIntensity) ++_SNPPUGSDiag.DimDirectLines;
    if (bApplyIntensity) ++_SNPPUGSDiag.IntensityLines;
    if (bFixedSub) ++_SNPPUGSDiag.FixedSubLines;

    // Check 8 spaced pixels on seven lines per rendered frame. Use the
    // original CLUT and scalar formula, never the optimized LUT/cache, so
    // a palette/backdrop issue can be distinguished from raw GIF/GS issues.
    // Alpha is not sampled by the RGB-only screen blit.
    if ((iLine & 31) == 16)
    {
        const Uint32 *pal = pInfo->Pal->Color32;
        const Uint32 fixed = SNPPUColorConvert15to32(uFixedColor32);
        for (unsigned x = 8; x < 256; x += 32)
        {
            const unsigned mi = pInfo->uMain8[x];
            const unsigned bit = 1u << (x & 7), group = x >> 3;
            const bool mainOn = !pColorMask || (pColorMask[0].uMask8[group] & bit);
            const bool subOn = pColorMask && (pColorMask[1].uMask8[group] & bit);
            const bool half = pColorMask && (pColorMask[2].uMask8[group] & bit);
            const unsigned si = subOn && !bFixedSub &&
                (!subOpacity || (subOpacity[group] & bit)) ? subRow[x] : 0;
            const Uint32 rgb = SnesPPUProbePalette(pal,mi);
            const Uint32 operand = si ? SnesPPUProbePalette(pal,si) : fixed;
            const Uint32 expected = SnesPPUProbeCarrier(
                (pColorMask || bApplyIntensity) ?
                SnesPPUProbeBlendPixel(rgb,operand,mainOn,subOn,half,bAddSub,uIntensity) : rgb,
                SNES_CARRIER_NATIVE_HIRES);
            const Uint32 rgbMask = SNES_CARRIER_NATIVE_HIRES ? 0x7fff7fffu : 0x00ffffffu;
            const Uint32 actual = pStage[x];
            const bool mismatch = ((expected ^ actual) & rgbMask) != 0;
            const unsigned r = SNES_CARRIER_NATIVE_HIRES ? (actual & 31u) << 3 : actual & 255u;
            const unsigned g = SNES_CARRIER_NATIVE_HIRES ? (actual >> 2) & 248u : (actual >> 8) & 255u;
            const unsigned b = SNES_CARRIER_NATIVE_HIRES ? (actual >> 7) & 248u : (actual >> 16) & 255u;
            const bool blue = b >= 160u && b > r + 64u && b > g + 64u;
            const bool backdropBlue = blue && mi == 0;
            const bool darkBackdropBlue = !blue && mi == 0 && b >= 24u &&
                b > r + 16u && b > g + 16u;
            if (darkBackdropBlue) ++_SNPPUGSDiag.BackdropDarkBlue;
            ++_SNPPUGSDiag.PixelSamples;
            if (mi == 0) ++_SNPPUGSDiag.BackdropSamples;
            // Prefer mismatches over merely blue (which may be legitimate).
            if ((mismatch && !_SNPPUGSDiag.PixelMismatch) ||
                (!_SNPPUGSDiag.PixelMismatch &&
                 ((backdropBlue && !_SNPPUGSDiag.BackdropBlue) ||
                  (darkBackdropBlue && _SNPPUGSDiag.BackdropDarkBlue == 1 && !_SNPPUGSDiag.BackdropBlue) ||
                  (blue && !_SNPPUGSDiag.BlueSamples))))
            {
                _SNPPUGSDiag.SampleLine = iLine;
                _SNPPUGSDiag.SampleX = x;
                _SNPPUGSDiag.SampleIndices = mi | (si << 8);
                _SNPPUGSDiag.SampleFlags = unsigned(mainOn) | (unsigned(subOn)<<1) |
                    (unsigned(half)<<2) | (unsigned(bAddSub != 0)<<3) | (uIntensity<<4);
                _SNPPUGSDiag.SamplePalette0 = pal[0];
                _SNPPUGSDiag.SampleFixed = fixed;
                _SNPPUGSDiag.SampleExpected = expected;
                _SNPPUGSDiag.SampleOutput = actual;
            }
            if (mismatch) ++_SNPPUGSDiag.PixelMismatch;
            if (blue) ++_SNPPUGSDiag.BlueSamples;
            if (backdropBlue) ++_SNPPUGSDiag.BackdropBlue;
        }
    }
#endif
    EndRawLine();
}

static void _SNPPUBlendBuildHiresList(Uint128 *pDmaList,
	Uint32 nDmaQwords, Uint32 uOutAddr, Uint64 **ppTrxPos,
    SNPPURawTransferT *pTracking)
{
	*ppTrxPos = NULL;

	GSListBegin(pDmaList, nDmaQwords, NULL);
	GSDmaCntOpen();
	_GPFifoUploadTextureTracked(
		uOutAddr * 0x100,
		SNES_CARRIER_WIDTH, 0, 0, SNES_CARRIER_PSM,
		(void *)(SNPPU_DMA_HIRES_ADDR | 0x80000000),
		SNES_CARRIER_WIDTH, 1, ppTrxPos, pTracking);
	GSDmaCntClose();
	GSDmaEnd();
	GSListEnd();
}

void SNPPUBlendGS::ExecHires512(const Uint16 *pLine512, Int32 iLine)
{
    if (!m_pTarget || !pLine512 || iLine < 0 || iLine >= 256) return;
    Uint32 *pStage = BeginRawLine(iLine);
#if SNDBG_LOG
    Uint32 start = ProfCtrGetCycle();
#endif
#if SNES_CARRIER_NATIVE_HIRES
    memcpy(pStage, pLine512, SNPPU_DMA_HIRES_BYTES);
#else
    SnesCarrierWriteHires(pStage, pLine512);
#endif
#if SNDBG_LOG
    _SNPPUGSDiag.CopyCycles += ProfCtrGetCycle() - start;
#endif
    EndRawLine();
}

void SNPPUBlendGS::ExecHiresCached(const Uint32 *pRow, Int32 iLine)
{
    if (!m_pTarget || !pRow || iLine < 0 || iLine >= 256) return;
    Uint32 *pStage = BeginRawLine(iLine);
#if SNDBG_LOG
    Uint32 start = ProfCtrGetCycle();
#endif
    memcpy(pStage, pRow, SNPPU_DMA_HIRES_BYTES);
#if SNDBG_LOG
    _SNPPUGSDiag.CopyCycles += ProfCtrGetCycle() - start;
#endif
    EndRawLine();
}

Bool SNPPUBlendGS::ExecHiresIndexed(const Uint8 *pMain, const Uint8 *pSub,
    const Uint16 *pPalette, Int32 iLine, Uint32 *pCache, const Uint32 *pPacked)
{
    if (!m_pTarget || iLine < 0 || iLine >= 256) return FALSE;
    Uint32 *pStage = BeginRawLine(iLine);
#if SNDBG_LOG
    Uint32 start = ProfCtrGetCycle();
#endif
    // Cache the final carrier, not a row requiring a second conversion.
    Uint32 *pOutput = pCache ? pCache : pStage;
#if !SNES_CARRIER_NATIVE_HIRES
    if (pPacked)
        SnesCarrierWriteHiresIndexedPacked(pOutput, pMain, pSub, pPacked);
    else
#else
    (void)pPacked;
#endif
        SnesCarrierWriteHiresIndexed(pOutput, pMain, pSub, pPalette);
    if (pCache) memcpy(pStage, pCache, SNPPU_DMA_HIRES_BYTES);
#if SNDBG_LOG
    _SNPPUGSDiag.CopyCycles += ProfCtrGetCycle() - start;
#endif
    EndRawLine();
    return TRUE;
}

Uint32 *SNPPUBlendGS::BeginRawLine(Int32 iLine)
{
    if (m_nRawLines && iLine != m_iRawFirstLine + (Int32)m_nRawLines)
        FlushRawLines();
    if (!m_nRawLines)
    {
#if SNDBG_LOG
        Uint32 start = ProfCtrGetCycle();
#endif
        DmaSyncGIF();
#if SNDBG_LOG
        _SNPPUGSDiag.SyncCycles += ProfCtrGetCycle() - start;
        ++_SNPPUGSDiag.SyncCalls;
#if SNDBG_DEEP
        _SNPPUGSValidateStage((const Uint32 *)SNPPU_DMA_HIRES_ADDR);
        _SNPPUGSDiag.HasExpected = FALSE;
#endif
#endif
        m_iRawFirstLine = iLine;
    }
    return (Uint32 *)(SNPPU_DMA_HIRES_ADDR + m_nRawLines * SNPPU_DMA_HIRES_BYTES);
}

void SNPPUBlendGS::EndRawLine()
{
    if (++m_nRawLines == SNPPU_RAW_BATCH_LINES) FlushRawLines();
}

void SNPPUBlendGS::FlushRawLines()
{
    if (!m_nRawLines) return;
    const Uint32 n = m_nRawLines;
    const Int32 iLine = m_iRawFirstLine;
    m_nRawLines = 0;

	/* The upload source, format and destination texture never change. Build
       once, then patch destination Y, height and matching GIF/DMA counts. */
	if (!m_bHiresDmaListReady)
	{
		SNPPURawTransferT tracking;
        _SNPPUBlendBuildHiresList(m_HiresDmaList,
			sizeof(m_HiresDmaList) / sizeof(m_HiresDmaList[0]),
			m_uOutAddr, &m_pHiresTrxPos, &tracking);
        m_pHiresTrxReg = tracking.pDirectTrxReg;
        m_pHiresImageCount = tracking.pDirectImageCount;
        m_pHiresRefCount = tracking.pDirectRefCount;

		/* GSList writes through the cached alias.  Publish the immutable chain
		   once; subsequent line patches use the uncached address captured above. */
		FlushCache(0);
		m_bHiresDmaListReady = TRUE;
        m_nRawTransferLines = 1; // the immutable template uploads one row
	}

	*m_pHiresTrxPos = GS_SET_TRXPOS(0, 0, 0, iLine, 0);
    // Almost every transfer is the same three-row batch. Only a change
    // of length needs the three uncached writes; Y still changes each kick.
    if (m_nRawTransferLines != n)
    {
        *m_pHiresTrxReg = GS_SET_TRXREG(SNES_CARRIER_WIDTH, n);
        *m_pHiresImageCount = (Uint16)(n * (SNPPU_DMA_HIRES_BYTES / 16));
        *m_pHiresRefCount = (Uint16)(n * (SNPPU_DMA_HIRES_BYTES / 16));
        m_nRawTransferLines = n;
    }
#if SNDBG_LOG
    GSK_RasterSubmit(iLine, n, 2);
#if SNDBG_DEEP
    _SNPPUGSDiag.SourceHash = _SNPPUGSSample(
        (const Uint32 *)SNPPU_DMA_HIRES_ADDR, _SNPPUGSDiag.Expected);
    _SNPPUGSDiag.HasExpected = TRUE;
#endif
#endif
	__asm__ __volatile__ ("sync.l");

#if SNDBG_LOG
	{
		Uint32 uStart = ProfCtrGetCycle();
		DmaExecGIFChain(m_HiresDmaList);
		_SNPPUGSDiag.KickCycles += ProfCtrGetCycle() - uStart;
		_SNPPUGSDiag.Lines += n;
		_SNPPUGSDiag.CopyBytes += n * SNPPU_DMA_HIRES_BYTES;
	}
#else
	DmaExecGIFChain(m_HiresDmaList);
#endif
}

void SNPPUBlendGS::Clear(SNPPUBlendInfoT *pInfo, Int32 iLine)
{
    (void)pInfo;
    if (!m_pTarget || iLine < 0 || iLine >= 256) return;
    Uint32 *pStage = BeginRawLine(iLine);
#if SNDBG_LOG
    Uint32 start = ProfCtrGetCycle();
#endif
    memset(pStage, 0, SNPPU_DMA_HIRES_BYTES);
#if SNDBG_LOG
    _SNPPUGSDiag.CopyCycles += ProfCtrGetCycle() - start;
    ++_SNPPUGSDiag.IntensityLines;
    ++_SNPPUGSDiag.BlackLines;
#endif
    EndRawLine();
}
