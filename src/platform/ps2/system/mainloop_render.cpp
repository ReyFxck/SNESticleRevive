/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements mainloop render behavior for the PlayStation 2 application runtime.
 */

#include <stdio.h>
#include <string.h>

#include "mainloop_debug.h"
#include "mainloop_shared.h"
#include "mainloop_ui.h"
#include "mainloop_bgm.h"
#include "mainloop_safe_frameskip.h"
#include "mainloop_target_profile.h"
#include "mainloop_telemetry.h"

#include "types.h"
#include "console.h"
#include "snes.h"
#include "rendersurface.h"
#include "texture.h"
#include "font.h"
#include "poly.h"
#include "prof.h"
#include "snstate.h"
#include "snppublend_gs.h"
#include "sndbglog.h"
#include "common/debug/dbgterm.h"

#include "mainloop_iop.h"

extern "C" {
#include "hw.h"
#include "gs.h"
#include "gpfifo.h"
#include "gpprim.h"
#include "gskit_backend.h"
};

extern "C" {
#include "mcsave_ee.h"
#include "audio.h"
};

/* Same MAINLOOP_SCREENWIDTH / HEIGHT pair as mainloop_init.cpp. The
   render path uses these to size the output blit; the init path uses
   them to size the GS framebuffer. Three other historical layouts are
   kept commented out in mainloop_init.cpp for reference. */
#define MAINLOOP_SCREENWIDTH 256
#define MAINLOOP_SCREENHEIGHT 240

#define MODAL_MAX_LINES 6
#define MODAL_LINE_CHARS 96
#define MODAL_MAX_TEXT_PX 220

/* Wrap a modal into bounded lines before rendering. This keeps long paths,
   error strings and user-controlled filenames inside the 256px UI and avoids
   feeding arbitrary text back to FontPrintf as a format string. */
static Int32 _MainLoopWrapModalText(
        const Char *pText,
        Char Lines[MODAL_MAX_LINES][MODAL_LINE_CHARS])
{
    Int32 nLines = 0;
    const Char *p = pText ? pText : "";

    Lines[0][0] = 0;
    while (*p && nLines < MODAL_MAX_LINES)
    {
        Char work[MODAL_LINE_CHARS];
        Int32 len = 0;
        work[0] = 0;
        Int32 lastSpace = -1;
        const Char *start = p;
        const Char *next = p;

        while (*next && *next != '\n' && len < MODAL_LINE_CHARS - 1)
        {
            work[len++] = *next;
            work[len] = 0;
            if (*next == ' ' || *next == '\t')
                lastSpace = len - 1;

            if (FontGetStrWidth(work) > MODAL_MAX_TEXT_PX)
            {
                if (lastSpace > 0)
                {
                    len = lastSpace;
                    next = start + lastSpace + 1;
                }
                else if (len > 1)
                {
                    /* Keep 'next' on the character that did not fit so the
                       following line consumes it exactly once. */
                    len--;
                }
                break;
            }
            next++;
        }

        while (len > 0 && (work[len - 1] == ' ' || work[len - 1] == '\t'))
            len--;
        work[len] = 0;

        if (len == 0 && *next && *next != '\n')
        {
            work[0] = *next++;
            work[1] = 0;
        }

        snprintf(Lines[nLines], MODAL_LINE_CHARS, "%s", work);
        nLines++;

        p = next;
        if (*p == '\n')
            p++;
        while (*p == ' ' || *p == '\t')
            p++;
    }

    if (*p && nLines > 0)
    {
        Char *last = Lines[nLines - 1];
        Int32 len = (Int32)strlen(last);
        if (len > 3)
        {
            last[len - 3] = '.';
            last[len - 2] = '.';
            last[len - 1] = '.';
        }
    }

    return nLines > 0 ? nLines : 1;
}

static void _MainLoopDrawModal(void)
{
    Char lines[MODAL_MAX_LINES][MODAL_LINE_CHARS];
    Int32 nLines;
    Int32 i;
    Int32 maxWidth = 0;
    Int32 fontH;
    Int32 boxW;
    Int32 boxH;
    Int32 boxX;
    Int32 boxY;
    Int32 textY;

    FontSelect(0);
    nLines = _MainLoopWrapModalText(_MainLoop_ModalStr, lines);
    fontH = FontGetHeight();

    for (i = 0; i < nLines; i++)
    {
        Int32 w = FontGetStrWidth(lines[i]);
        if (w > maxWidth) maxWidth = w;
    }

    boxW = maxWidth + 16;
    if (boxW < 112) boxW = 112;
    if (boxW > 240) boxW = 240;
    boxH = 18 + 8 + nLines * (fontH + 2) + 6;
    boxX = (MAINLOOP_SCREENWIDTH - boxW) / 2;
    boxY = (MAINLOOP_SCREENHEIGHT - boxH) / 2;

    PolyTexture(NULL);
    PolyBlend(TRUE);

    /* Semi-transparent black body requested for readability over the live UI. */
    PolyColor4f(0.0f, 0.0f, 0.0f, 0.82f);
    PolyRect((Float32)boxX, (Float32)boxY, (Float32)boxW, (Float32)boxH);

    /* Errors keep the original red ERROR title; synchronous save-state
       progress uses a neutral INFO title instead of reporting a false error. */
    FontColor4f(
        _MainLoop_ModalIsError ? 1.0f : 0.35f,
        _MainLoop_ModalIsError ? 0.35f : 0.85f,
        _MainLoop_ModalIsError ? 0.35f : 0.85f,
        1.0f
    );
    {
        const Char *title = _MainLoop_ModalIsError ? "ERROR.." : "INFO";
        FontPrintf(
                boxX + (boxW - FontGetStrWidth(title)) / 2,
                boxY + 2,
                "%s",
                title
        );
    }

    FontColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    textY = boxY + 20;
    for (i = 0; i < nLines; i++)
    {
        Int32 w = FontGetStrWidth(lines[i]);
        Int32 x = boxX + (boxW - w) / 2;
        if (x < boxX + 5) x = boxX + 5;
        FontPrintf(x, textY, "%s", lines[i]);
        textY += fontH + 2;
    }
}

static Uint32 _uVblankCycle;

static MainLoopSafeFrameskipScheduler _SafeFrameskip;
static Bool _bSafeFrameskipEnabled = FALSE;

Bool MainLoopSafeFrameskipIsEnabled()
{
#if SNESTICLE_SAFE_FRAMESKIP
	return _bSafeFrameskipEnabled;
#else
	return FALSE;
#endif
}

void MainLoopSafeFrameskipSetEnabled(Bool bEnabled)
{
#if SNESTICLE_SAFE_FRAMESKIP
	Bool bNewValue = bEnabled ? TRUE : FALSE;
	if (_bSafeFrameskipEnabled != bNewValue)
	{
		_bSafeFrameskipEnabled = bNewValue;
		_SafeFrameskip.Reset();
	}
#else
	(void)bEnabled;
	_bSafeFrameskipEnabled = FALSE;
#endif
}

Uint32 MainLoopSafeFrameskipTake(Bool bAllowed)
{
#if SNESTICLE_SAFE_FRAMESKIP
	if (_bSafeFrameskipEnabled && bAllowed)
		return _SafeFrameskip.TakeCatchupFrames();
#else
	(void)bAllowed;
#endif
	_SafeFrameskip.CancelRecovery();
	return 0;
}

void MainLoopSafeFrameskipAfterFlip()
{
#if SNESTICLE_SAFE_FRAMESKIP
	if (!_bSafeFrameskipEnabled)
		return;

	const int hz = GSK_GetRefreshHz();
	if (hz > 0) _SafeFrameskip.SetHostPeriod(PROFCTR_COUNT_HZ / (Uint32)hz);
	Bool bSnesGameplay = (!_bMenu && _pSystem == _pSnes &&
	                      !_MainLoop_BlackScreen) ? TRUE : FALSE;
	_SafeFrameskip.AfterFlip(ProfCtrGetCycle(), bSnesGameplay);
#endif
}

static void _FPSColor()
{
    static const Float32 colors[][3] = {
        {1,1,1}, {0.25f,1,0.25f}, {0.25f,1,1}, {1,1,0.25f}, {1,0.35f,0.35f}, {1,0.35f,1}
    };
    int c = MainLoopFPSNormalizeColor(MainLoopFPSGetColor());
    FontColor4f(colors[c][0], colors[c][1], colors[c][2], 1.0f);
}
/* Logical spacing for the compact, pixel-aligned profiler font. */
static Int32 _FPSCompactLineHeight()
{
    const int scale = (int)(GPPrimGetScaleY() + 0.999f);
    const int line = FontGetHeight() + 1;
    return scale > 1 ? (line * ((scale + 1) / 2) + scale - 1) / scale : line;
}
#if SNDBG_LOG
static void _FPSHitText(char out[5], Uint32 pct)
{
    if (pct > 100u) { strcpy(out, "--"); return; }
    snprintf(out, 5, "%u", (unsigned)pct);
}
static void _DrawDiagnosticFPS()
{
    const SnesDbgHUDT &p = g_SnesDbgHUD;
    FontSelect(2);
    // Match the transparent FPS header. Compact glyphs only in high modes;
    // native 240p remains readable at 1:1.
    PolyBlend(TRUE);
    FontSetCompact(TRUE);
    const int h = _FPSCompactLineHeight();
    int y = 12 + h;
    _FPSColor();
    if (!p.Ready)
    {
        FontPrintf(6,y,"Measuring SNES...");
        FontSetCompact(FALSE);
        return;
    }
    FontPrintf(6,y,"CAP %u.%u FPS (core)",p.Capacity10/10,p.Capacity10%10); y+=h;
    FontPrintf(6,y,"EE kcy AVG %u MAX %u",p.Avg/1000,p.Max/1000); y+=h;
    FontPrintf(6,y,"BUD %u SLOW %u/%u",p.Budget/1000,p.Slow,p.Frames); y+=h;
    FontPrintf(6,y,"CPU %u%% PPU %u%% SPC %u%%",p.CPU,p.PPU,p.APU); y+=h;
    FontPrintf(6,y,"MIX %u%% DMA %u%% HDMA %u%%",p.Mix,p.MDMA,p.HDMA); y+=h;
    FontPrintf(6,y,"SA1 %u%% GSU %u%% M7 %u%%",p.SA1,p.GSU,p.M7); y+=h;
    FontPrintf(6,y,"CHR %u%% MAP %u%% OBJ %u%%",p.BGChr,p.BGMap,p.Obj); y+=h;
    FontPrintf(6,y,"BG M/S %u/%u%% BL %u%%",p.BGMain,p.BGSub,p.Blend); y+=h;
    char bg[5], chr[5], obj[5];
    _FPSHitText(bg,p.LineHitPct); _FPSHitText(chr,p.ChrHitPct); _FPSHitText(obj,p.ObjHitPct);
    FontPrintf(6,y,"HIT%% BG %s CHR %s OBJ %s",bg,chr,obj); y+=h;
    FontPrintf(6,y,"CACHE V/R/S %u/%u/%u k",p.Validate/1000,p.Restore/1000,p.Store/1000); y+=h;
    FontPrintf(6,y,"DRAW %u SKIP %u QFULL %u",p.Rendered,p.Skipped,p.QueueFull); y+=h;
    const MainLoopDiagFrontT &f = g_MainLoopDiagFront;
    if (f.Ready)
    {
#define HUD10(v) (unsigned)((v)/10u), (unsigned)((v)%10u)
        FontPrintf(6,y,"WORK %u.%u MAX %u.%u ms",HUD10(f.Work10),HUD10(f.MaxWork10)); y+=h;
        FontPrintf(6,y,"PREP %u.%u SUB %u.%u FLIP %u.%u",HUD10(f.Prep10),HUD10(f.Submit10),HUD10(f.Flip10));
#undef HUD10
    }
    FontSetCompact(FALSE);
}
#endif

// The HUD is compiled only into the explicit target-profile ELF.
#if SNES_TARGET_PROFILE
static void _MainLoopDrawTargetProfile()
{
    if (!SnesTargetProfileIsEnabled() || _bMenu || _pSystem != _pSnes || _MainLoop_BlackScreen) return;
    const MainLoopTargetProfileSnapshotT *p = &g_MainLoopTargetProfile;
    FontSelect(2);
    PolyBlend(TRUE);
    FontSetCompact(TRUE);
    const Int32 h = _FPSCompactLineHeight();
    /* Gameplay crops the 240-line UI canvas. Keep the complete panel
       above line 216 so the 224-line SNES aperture includes its footer. */
    const Int32 rows = AUDIO_RFAUDS2 ? 9 : 8;
    Int32 y = 216 - h * rows;
    _FPSColor();
    if (!p->Ready)
    {
        FontPrintf(6, y, "Measuring target frames...");
        FontSetCompact(FALSE);
        return;
    }
    // All times are inclusive means in milliseconds per PS2 iteration.
#define TARGET_FMT(v) (unsigned)((v) / 10u), (unsigned)((v) % 10u)
    FontPrintf(6, y, "SNES %u.%u DRAW %u.%u PS2 %u.%u",
        TARGET_FMT(p->SourceRate10), TARGET_FMT(p->RenderRate10), TARGET_FMT(p->PresentRate10));
    y += h;
    FontPrintf(6, y, "WORK %u.%u  CORE %u.%u ms",
        TARGET_FMT(p->WorkMs10), TARGET_FMT(p->CoreMs10));
    y += h;
    FontPrintf(6, y, "CPU %u.%u MDMA %u.%u HDMA %u.%u",
        TARGET_FMT(p->CPUMs10), TARGET_FMT(p->MDMAMs10), TARGET_FMT(p->HDMAMs10));
    y += h;
    FontPrintf(6, y, "PPU %u.%u OBJ %u.%u GIF %u.%u",
        TARGET_FMT(p->PPUMs10), TARGET_FMT(p->OBJMs10), TARGET_FMT(p->GIFWaitMs10));
    y += h;
    FontPrintf(6, y, "FETCH %u.%u BG %u.%u OUT %u.%u",
        TARGET_FMT(p->BGFetchMs10), TARGET_FMT(p->BGDrawMs10), TARGET_FMT(p->OutputMs10));
    y += h;
    FontPrintf(6, y, "BEGIN %u.%u END %u.%u",
        TARGET_FMT(p->RenderBeginMs10), TARGET_FMT(p->RenderEndMs10));
    y += h;
    FontPrintf(6, y, "SPC %u.%u MIX %u.%u IOP %u.%u",
        TARGET_FMT(p->SPCMs10), TARGET_FMT(p->MixMs10), TARGET_FMT(p->AudioMs10));
    y += h;
    FontPrintf(6, y, "PREP %u.%u SUBMIT %u.%u FLIP %u.%u",
        TARGET_FMT(p->PrepMs10), TARGET_FMT(p->SubmitMs10), TARGET_FMT(p->FlipMs10));
#if AUDIO_RFAUDS2
    AudOutputStatsT audio;
    y += h;
    if (Aud_GetOutputStats(&audio))
        FontPrintf(6, y, "Q EE %u IO %u UND %u", audio.queued_ee_frames,
            audio.queued_iop_frames, audio.underruns);
    else
        FontPrintf(6, y, "RFAuds2 output unavailable");
#endif
#undef TARGET_FMT
    FontSetCompact(FALSE);
}
#endif

#if SNDBG_LOG || SNES_TARGET_PROFILE
Uint32 _MainLoop_DiagPrepCount;
Uint32 _MainLoop_DiagSubmitCount;
Uint32 _MainLoop_DiagFlipCount;
#if SNDBG_LOG
Uint32 _MainLoop_DiagVRBefore, _MainLoop_DiagVRAfter;
#endif
#endif

void MainLoopRender()
{
#if SNDBG_LOG || SNES_TARGET_PROFILE
    Bool measure = (SNDBG_LOG || SnesTargetProfileIsEnabled()) ? TRUE : FALSE;
    Uint32 uFrontendStart = measure ? ProfCtrGetCycle() : 0;
#endif
	static Uint32 _iFrame=0;
        static int whichdrawbuf = 0;

    /* Keep the homebrew/menu on each mode's normal presentation. During
       gameplay the backend uses the exact-2x 480i source window and the
       native 240p CRT aperture; 1080i is left unchanged. */
    GSK_SetGameplayViewport(_bMenu ? 0 : 1);

    /* Re-anchor FRAME_1 to gsKit's current draw buffer before any
       primitive runs this frame. The legacy GS_SetDrawFB used to do
       this implicitly per frame; gsKit_sync_flip only swaps the
       display buffer, not the draw buffer. Without this, prims drew
       to a stale (or, after the SNES blender ran, completely wrong)
       buffer and the visible framebuffer flickered black on every
       other frame. See gskit_backend.h for the longer rationale. */
    GSK_ResetFrame();

    // render frame
    GPPrimDisableZBuf();

    /* Per-frame full-screen clear to black.
     *
     * MainLoopRender historically NEVER cleared the framebuffer: it
     * relied on the full-screen _OutTex blit below to repaint every
     * pixel.  But that blit is (a) skipped entirely when
     * _MainLoop_BlackScreen is set (boot log + menus) and (b) even when
     * drawn it starts at dy=8, so the top rows are never touched.  With
     * DoubleBuffering=ON each draw goes to the alternate buffer, so any
     * row we don't repaint shows stale content from two frames ago --
     * which appears as a fixed-position horizontal "faixa"/stripe
     * through the text (worst in the log and menus, where nothing
     * covers the background).  Clearing to black first costs a single
     * sprite and removes the band entirely.  GSK_ResetFrame now clears
     * the complete PHYSICAL framebuffer, including any overscan borders.
     * Keep the Poly state reset here, but do not queue a duplicate
     * logical-canvas clear. */
    PolyTexture(NULL);
    PolyBlend(FALSE);
    PolyColor4f(0.0f, 0.0f, 0.0f, 1.0f);

	if (!_MainLoop_BlackScreen)
	{
//		Float32 fDestColor = (_bMenu || _MainLoop_ModalCount) ? 0.10f : 0.80f;
		Float32 fDestColor = 0.10f;

		if  (!_bMenu && !_MainLoop_ModalCount)
		{
			fDestColor = _MainLoop_fOutputIntensity;
		}

		static Float32 fColor=0.0f;

		if (fColor < fDestColor)
		{
			fColor+=0.06f;
			if (fColor > fDestColor)
			{
				fColor = fDestColor;
			}
		}

		if (fColor > fDestColor)
		{
			fColor-=0.06f;
			if (fColor < fDestColor)
			{
				fColor = fDestColor;
			}
		}

        /* Restore the pre-experiment path for the default 480i mode.
           Keep the exact blit accessible for an A/B test in the same
           binary (no CPU, HDMA, PPU or timing changes). */
        if (GSK_GetActiveVideoMode() == GSK_VIDMODE_480I)
        {
            PolyBlend(FALSE);
            PolyTexture(&_OutTex);
            PolyUV(0, 0, (Int32)_OutTex.uWidth, 240);
            PolyColor4f(fColor, fColor, fColor, 1.0f);
            PolyRect(0.0f, 7.0f, 256.0f, 240.0f);
            if (g_GskScanlines && !_bMenu)
            {
                PolyTexture(NULL);
                PolyBlend(TRUE);
                PolyColor4f(0.0f, 0.0f, 0.0f, 0.32f);
                for (Int32 y = 0; y < 120; ++y)
                    PolyRect(0.0f, 7.0f + (Float32)(y * 2), 256.0f, 1.0f);
            }
        }
        else
        {
            /* The SNES GS carrier stores visible lines at rows 1..224/239.
               The NES carrier starts at row zero. Draw only meaningful rows,
               centred without extending beyond the 240-line logical canvas.
               The final GS sprite uses explicit integer XY and fixed-point UV,
               not the legacy PolyRect half-texel convention. */
            Uint32 firstLine = 0;
            Uint32 lines = 240;
            if (_pSystem == _pSnes && _OutTex.uWidth == 512)
            {
                firstLine = 1;
                lines = _pSnes->GetPPU()->GetFrameVisibleLines();
                if (lines != 224 && lines != 239) lines = 224;
            }
            const Uint32 shade = (Uint32)(fColor * 128.0f);
            GSK_DrawScreen(_OutTex.uVramAddr, _OutTex.uWidth, _OutTex.eFormat,
                           _OutTex.eFilter, firstLine, lines,
                           shade | (shade << 8) | (shade << 16) | (0x80u << 24));

            /* Optional CRT-style scanline overlay. Kept disabled by default and
               hidden while menus are open so configuration text stays clean. */
            if (g_GskScanlines && !_bMenu)
            {
                Int32 y;
                PolyTexture(NULL);
                PolyBlend(TRUE);
                PolyColor4f(0.0f, 0.0f, 0.0f, 0.32f);
                for (y = 0; y < (Int32)lines; y += 2)
                    PolyRect(0.0f, (Float32)((240 - lines) / 2 + y), 256.0f, 1.0f);
            }

        }

        PolyBlend(TRUE);
    }

    if (!_bMenu)
    {

		if (s_pMovieClip->IsPlaying())
		{
	        FontSelect(2);
	        FontColor4f(0.5, 0.5f, 0.5f, 1.0f);
	        FontPrintf(240,220, ">");
		}

		if (s_pMovieClip->IsRecording())
		{
	        FontSelect(2);
	        FontColor4f(1.0, 0.0f, 0.0f, 1.0f);
	        FontPrintf(240,220, "O");
		}

		switch (_MainLoop_uDebugDisplay)
        {
		case 0:
/*	        FontSelect(2);
	        FontColor4f(1.0, 1.0f, 1.0f, 1.0f);
	        FontPrintf(40,170, "%08X", InputGetPadData(0));
  */

			break;
		case 1:
		/*
	        FontSelect(2);
	        FontColor4f(1.0, 1.0f, 1.0f, 1.0f);
	        FontPrintf(40,190, "%3d %3d", NetInput.InputSize[0], NetInput.OutputSize[0]);
	        FontPrintf(40,200, "%3d %3d", NetInput.InputSize[1], NetInput.OutputSize[1]);
	        FontPrintf(40,210, "%3d %3d", NetInput.InputSize[2], NetInput.OutputSize[2]);
	        FontPrintf(40,220, "%3d %3d", NetInput.InputSize[3], NetInput.OutputSize[3]);
			*/
			break;
		case 2:
	        FontSelect(2);
	        FontColor4f(1.0, 1.0f, 1.0f, 1.0f);
	        FontPrintf(40,170, "%08X", _uInputFrame);
	        FontPrintf(40,180, "%08X", _uInputChecksum[0]);
	        FontPrintf(40,190, "%08X", _uInputChecksum[1]);
	        FontPrintf(40,200, "%08X", _uInputChecksum[2]);
	        FontPrintf(40,210, "%08X", _uInputChecksum[3]);
	        FontPrintf(40,220, "%08X", _uInputChecksum[4]);
			break;
		case 3:
			FontColor4f(1.0, 0.0f, 0.0f, 1.0f);
			FontPrintf(195, 210, "%8d", _uVblankCycle / 1024);
			break;
        }

        FontSelect(2);
		FontColor4f(1.0, 1.0f, 1.0f, 1.0f);
		{

/*
		FontPrintf(15, 180, "%08X %08X Y", (Int32)(_ColorCalib.y_mul * 0x10000), (Int32)(_ColorCalib.y_add * 0x10000));
		FontPrintf(15, 190, "%08X %08X I", (Int32)(_ColorCalib.i_mul * 0x10000), (Int32)(_ColorCalib.i_add * 0x10000));
		FontPrintf(15, 200, "%08X %08X Q", (Int32)(_ColorCalib.q_mul * 0x10000), (Int32)(_ColorCalib.q_add * 0x10000));
  */

		/*
		FontPrintf(195, 180, "%6.3f %6.3f", _ColorCalib.y_mul, _ColorCalib.y_add);
		FontPrintf(195, 190, "%6.3f %6.3f", _ColorCalib.i_mul, _ColorCalib.i_add);
		FontPrintf(195, 200, "%6.3f %6.3f", _ColorCalib.q_mul, _ColorCalib.q_add);
		*/
		}

    }

	/* Rendering may be nested inside a storage modal or boot marker.
	   Never start BGM discovery here; only the outer process loop may do so. */
	if (_bMenu)
	{
		if (_MainLoop_ModalCount > 0) BgmServicePCM();
		_MenuDraw();
	}

	if (_MainLoop_ModalCount > 0)
	{
		_MainLoopDrawModal();
		_MainLoop_ModalCount--;
	}
	else
	{
		if (_MainLoop_StatusCount > 0)
		{
			FontSelect(0);
			FontColor4f(0.0, 0.8f, 0.8f, 1.0f);
			FontPrintf(20, 200, "%s", _MainLoop_StatusStr);

			_MainLoop_StatusCount--;
		}
	}

	#if CODE_DEBUG
	if (_MainLoop_bMCSaveReady && MCSave_WriteSync(FALSE, NULL))
	{
		FontSelect(1);
		FontColor4f(1.0, 0.0f, 0.0f, 1.0f);
		if (_iFrame & 4)
			FontPrintf(235,216, "#");
	}
	#endif

    if (MainLoopFPSIsEnabled() && !_bMenu && _pSystem && !_MainLoop_BlackScreen)
    {
        FontSelect(2); _FPSColor();
        const MainLoopFPSModeE mode = MainLoopFPSGetMode();
        // The full profiler header uses exactly the same font scale as its body.
        FontSetCompact(mode == MAINLOOP_FPS_PROFILER);
        if (g_MainLoopFPS.Ready && mode == MAINLOOP_FPS_SIMPLE)
            FontPrintf(6, 12, "FPS %u.%u",
                (unsigned)(g_MainLoopFPS.DrawRate10 / 10), (unsigned)(g_MainLoopFPS.DrawRate10 % 10));
        else if (g_MainLoopFPS.Ready)
            FontPrintf(6, 12, "EMU %u.%u DRAW %u.%u PS2 %u.%u",
                (unsigned)(g_MainLoopFPS.SourceRate10 / 10), (unsigned)(g_MainLoopFPS.SourceRate10 % 10),
                (unsigned)(g_MainLoopFPS.DrawRate10 / 10), (unsigned)(g_MainLoopFPS.DrawRate10 % 10),
                (unsigned)(g_MainLoopFPS.PresentRate10 / 10), (unsigned)(g_MainLoopFPS.PresentRate10 % 10));
        else FontPrintf(6, 12, "FPS...");
        if (mode == MAINLOOP_FPS_PROFILER)
        {
#if SNDBG_LOG
            if (_pSystem == _pSnes) _DrawDiagnosticFPS();
            else FontPrintf(6,12 + _FPSCompactLineHeight(),"SNES profiler only");
#elif SNES_TARGET_PROFILE
            if (_pSystem != _pSnes) FontPrintf(6,12 + _FPSCompactLineHeight(),"SNES profiler only");
#else
            FontPrintf(6,12 + _FPSCompactLineHeight(),"Profiler build required");
#endif
        }
        FontSetCompact(FALSE);
    }
    #if SNES_TARGET_PROFILE
    _MainLoopDrawTargetProfile();
    #endif

#if SNDBG_LOG || SNES_TARGET_PROFILE
    Uint32 uSubmitStart = measure ? ProfCtrGetCycle() : 0;
    _MainLoop_DiagPrepCount = measure ? uSubmitStart - uFrontendStart : 0;
#endif
    PROF_ENTER("GPFlush");
    GPFifoFlush();
    PROF_LEAVE("GPFlush");
#if SNDBG_LOG || SNES_TARGET_PROFILE
    _MainLoop_DiagSubmitCount = measure ? ProfCtrGetCycle() - uSubmitStart : 0;
#endif

    /* gsKit_sync_flip waits for vsync, swaps the display buffer
       and resets gsKit's draw queue for the next frame. The
       legacy WaitForNextVRstart / GS_SetCrtFB / GS_SetDrawFB
       block is now subsumed by this single call. */
    Aud_ServicePending();
    PROF_ENTER("WaitVBlank");
    if ( (_iFrame&15)==0)   _uVblankCycle = ProfCtrGetCycle();
#if SNDBG_LOG || SNES_TARGET_PROFILE
    Uint32 uFlipStart = measure ? ProfCtrGetCycle() : 0;
#endif
#if SNDBG_LOG
    _MainLoop_DiagVRBefore = (Uint32)TestVRstart();
#endif
    GSK_SyncFlip();
#if SNDBG_LOG
    _MainLoop_DiagVRAfter = (Uint32)TestVRstart();
#endif
#if SNDBG_LOG || SNES_TARGET_PROFILE
    _MainLoop_DiagFlipCount = measure ? ProfCtrGetCycle() - uFlipStart : 0;
#endif
    if ( (_iFrame&15)==0)   _uVblankCycle = ProfCtrGetCycle() - _uVblankCycle;
	MainLoopSafeFrameskipAfterFlip();
    PROF_LEAVE("WaitVBlank");
    Aud_ServicePending();

    /* whichdrawbuf is now decorative - gsKit owns the active
       framebuffer index via gsGlobal->ActiveBuffer. Keep it
       alive so the diff against the original is small. */
    whichdrawbuf ^= 1;
    (void)whichdrawbuf;

    _iFrame++;
}
