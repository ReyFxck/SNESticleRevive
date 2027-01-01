/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements gskit backend behavior for the PlayStation 2 Graphics Synthesizer backend.
 */

#include <stdio.h>
#include <string.h>
#include <assert.h>

#include <gsKit.h>
#include <dmaKit.h>
#include <gsInline.h>
#include <gsToolkit.h>

#include "types.h"
#include "ps2dma.h"
#include "gs.h"
#include "gskit_backend.h"
#include "gpprim.h"
#include "screen_blit.h"
#include "display_layout.h"
#include "raster_trace.h"
#include "raster_rect.h"
#include "audio_log.h"
#include "hw.h"
#include "profclock.h"

/* Frontend coordinates retain the original 256x240 logical canvas.
   Gameplay is drawn in a separate framebuffer rectangle, never by
   changing the frontend transform or PCRTC at a menu transition. */
#define GSK_LOGICAL_W   256
#define GSK_LOGICAL_H   240

/* The original headers use these constants for mode / interlace. They
   live in gs.h but we want this TU to compile without dragging the
   register-level header in, so re-declare the values that match. */
#ifndef GS_NTSC
#define GS_NTSC          2
#define GS_PAL           3
#define GS_INTERLACE     1
#define GS_NONINTERLACED  0
#endif

static GSGLOBAL *_pGsGlobal = NULL;
static int       _gsk_initialised = 0;
static int       _gsk_invalidate_pending = 0;
static Uint32    _gsk_last_flip_vblank = 0;
static u64       _gsk_last_flip_field = 0;
static Uint32    _gsk_flip_edge_cycle = 0;
static int       _gsk_flip_edge_known = 0;

/* Output mode is independent of the game viewport settings. */
int g_GskVideoMode  = GSK_VIDMODE_480I;
int g_GskTvStandard = GSK_TV_STANDARD_AUTO;
int g_GskDispOffX  = 0;
int g_GskDispOffY  = 0;
int g_GskOverscan  = 0;   /* 0..100 shrink of display area */
int g_GskWidescreen = 0;  /* 0 = 4:3, 1 = safe 16:9 presentation */
int g_GskTextureFilter = 0; /* 0 = nearest/sharp, 1 = linear/smooth */
int g_GskScanlines = 0;     /* 0 = off, 1 = translucent scanline overlay */
static int _gsk_vck         = 4;   /* display-offset VCK units            */
static int _gsk_fb_width    = 640; /* active FB width                     */
static int _gsk_fb_height   = 480; /* active FB height                    */
static int _gsk_active_mode = GSK_VIDMODE_480I; /* mode the GS is in now   */
static int _gsk_gameplay_view = 0; /* UI/game presentation selector       */
#if SNDBG_LOG
/* CSR.FIELD bit 13 is the hardware field sample, distinct from gsKit's
   static Field configuration. Sample after flip; no register writes. */
static unsigned _rasterFieldCount[2], _rasterFieldRepeat, _rasterFlipCount;
static unsigned _rasterReusedVblank;
static int _rasterPreviousField = -1;
static int _rasterPreviousBuffer = -1;
static unsigned _rasterBufferRepeat;
#endif
static int _gsk_content_region = GSK_CONTENT_UNKNOWN; /* loaded game region */

/* gsKit's computed DISPLAY params, captured after gsKit_init_screen so
   overscan/widescreen can be recomputed from a clean baseline. */
static int _gsk_base_dw, _gsk_base_dh, _gsk_base_magh, _gsk_base_magv;
static int _gsk_base_startx, _gsk_base_starty;

static void _GskApplyDisplay(void);   /* offset + overscan + widescreen */
static void _GskApplyRenderTransform(void);

/* Saved GSK_Init arguments so GSK_ReinitVideo() can replay them. */
static int _gsk_arg_w, _gsk_arg_h, _gsk_arg_dispx, _gsk_arg_dispy;
static int _gsk_arg_psm, _gsk_arg_psmz, _gsk_arg_mode, _gsk_arg_interlace;

GSGLOBAL *GSK_GetGlobal(void)
{
    return _pGsGlobal;
}

/* Detect the console's TV region from the BIOS ROMVER region byte.
 *
 * This is the well-known, public technique used by uLaunchELF / OPL /
 * Libito (LbFn): the character at BIOS address 0x1FC7FF52 is the region
 * letter of the ROMVER string -- 'E' on European consoles (PAL) and
 * J/A/C/H/K on the NTSC ones (Japan/USA/China/HongKong/Korea).
 *
 * Returns GS_MODE_PAL only when the byte is unambiguously 'E'; anything
 * else (including a BIOS that doesn't expose it) falls back to the safe
 * 60Hz GS_MODE_NTSC.  NTSC consoles therefore keep the EXACT behaviour
 * they had before this was added -- only PAL consoles take the new path.
 */
static int _gsk_DetectTvMode(void)
{
    volatile char region = *(volatile char *)0x1FC7FF52;
    return (region == 'E') ? GS_MODE_PAL : GS_MODE_NTSC;
}

static int _gsk_ResolveTvMode(void)
{
    switch (g_GskTvStandard)
    {
    case GSK_TV_STANDARD_NTSC:
        return GS_MODE_NTSC;
    case GSK_TV_STANDARD_PAL:
        return GS_MODE_PAL;
    case GSK_TV_STANDARD_CONSOLE:
        return _gsk_DetectTvMode();
    case GSK_TV_STANDARD_AUTO:
    default:
        if (_gsk_content_region == GSK_CONTENT_PAL)
            return GS_MODE_PAL;
        if (_gsk_content_region == GSK_CONTENT_NTSC)
            return GS_MODE_NTSC;
        return _gsk_DetectTvMode();
    }
}

void GSK_Init(int width, int height,
              int dispx, int dispy,
              int psm, int psmz,
              int mode, int interlace)
{
    if (_gsk_initialised) {
        return;
    }

    _gsk_arg_w     = width;  _gsk_arg_h        = height;
    _gsk_arg_dispx = dispx;  _gsk_arg_dispy    = dispy;
    _gsk_arg_psm   = psm;    _gsk_arg_psmz     = psmz;
    _gsk_arg_mode  = mode;   _gsk_arg_interlace = interlace;

    _pGsGlobal = gsKit_init_global();
    if (!_pGsGlobal) {
        return;
    }

    /* Map iaddis-style mode constants to gsKit's enum.
       The original code uses GS_NTSC=2 / GS_PAL=3 which happen to
       match GS_MODE_NTSC / GS_MODE_PAL exactly, but go through the
       check anyway in case a caller passes something else. */
    _pGsGlobal->Mode = (mode == GS_PAL) ? GS_MODE_PAL : GS_MODE_NTSC;

    /* The legacy caller still passes its old interlace argument, but the
       backend owns the interlace/field choice. */
    (void)interlace;
    switch (g_GskVideoMode)
    {
    case GSK_VIDMODE_1080I:
        /* A full 1920x1080 RGBA framebuffer cannot fit in the PS2's 4 MiB
           VRAM. Use a 640x480 source and let the PCRTC double it vertically.
           After gsKit computes the mode registers below, the horizontal
           display is reduced to 1280 pixels and centred: 1280x960 is 4:3,
           so the default no longer stretches the game across 16:9. */
        _pGsGlobal->Mode      = GS_MODE_DTV_1080I;
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FIELD;
        _gsk_fb_width         = 640;
        _gsk_fb_height        = 480;
        _gsk_vck              = 1;
        break;

    case GSK_VIDMODE_240P:
        /*
         * NTSC 256x240 progressive / PAL 256x240 inside a 288p raster.
         *
         * This is the native SNES/NES sample grid.  Keep the framebuffer
         * at 256x240 so the renderer's logical 256x240 canvas remains 1:1.
         *
         * Progressive output requires GS_FRAME rather than GS_FIELD.
         */
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_NONINTERLACED;
        _pGsGlobal->Field     = GS_FRAME;
        _gsk_fb_width         = 256;
        _gsk_fb_height        = 240;
        _gsk_vck              = 4;
        break;

    case GSK_VIDMODE_480I:
    default:
        /* Restore the 1.1.1 full-height UI framebuffer. Retired test
           IDs also resolve here without changing the saved config format. */
        g_GskVideoMode        = GSK_VIDMODE_480I;
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FIELD;
        _gsk_fb_width         = 640;
        _gsk_fb_height        = 480;
        _gsk_vck              = 4;
        break;
    }
    _gsk_active_mode = g_GskVideoMode;

    /* The caller still describes the legacy 256x240 logical canvas;
       physical dimensions come from the selected output mode above. */
    (void)width;
    (void)height;
    _pGsGlobal->Width  = _gsk_fb_width;
    _pGsGlobal->Height = _gsk_fb_height;
    _pGsGlobal->PSM    = psm;
    _pGsGlobal->PSMZ   = psmz;

    /* Match the original code's behaviour: no Z buffer is needed for
       the 2D blit-style rendering this app does. The Z buffer in the
       old draw_env was only there because GS_SetEnv set it up; the
       actual prims always use TEST_1 with Z disabled. */
    _pGsGlobal->ZBuffering      = GS_SETTING_OFF;
    _pGsGlobal->DoubleBuffering = GS_SETTING_ON;
    _pGsGlobal->PrimAAEnable    = GS_SETTING_OFF;
    _pGsGlobal->PrimAlphaEnable = GS_SETTING_ON;
    _pGsGlobal->Dithering       = GS_SETTING_OFF;
    _pGsGlobal->DrawOrder       = GS_PER_OS;

    /* DMA setup. The SNES blender (snppublend_gs.cpp) also kicks raw
       DMA chains on the GIF channel; gsKit and the blender share the
       same channel, so they must be serialised via GSK_DrainAndWait. */
    /* RCYC=8, no source/dest stall, no MFIFO. The "STS" channel is
       UNSPEC because we do not opt into source-stall behaviour. */
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    /* Reset gsKit's VRAM allocation cursor before init_screen reserves the
       mode-specific framebuffers. (Despite its historical name,
       gsKit_vram_clear resets allocation state; it does not erase 4 MiB.) */
    gsKit_vram_clear(_pGsGlobal);

    gsKit_init_screen(_pGsGlobal);

    /* gsKit maps a 640-wide source across all 1920 pixels in 1080i,
       which turns 4:3 content into a horizontally stretched 16:9 image.
       MAGH=1 reads all 640 source pixels into a 1280-pixel window. The
       640x480 framebuffer is already mapped to 960 output rows (MAGV=1),
       so the resulting centred 1280x960 window has the correct 4:3 ratio.
       Widescreen remains an explicit user choice handled later. */
    if (_gsk_active_mode == GSK_VIDMODE_1080I)
    {
        const int aspect_dw = 1280;
        _pGsGlobal->StartX += (_pGsGlobal->DW - aspect_dw) / 2;
        _pGsGlobal->MagH = 1;
        _pGsGlobal->DW   = aspect_dw;
    }

    /* Capture the fixed scanout geometry computed by gsKit. */
    _gsk_base_dw     = _pGsGlobal->DW;
    _gsk_base_dh     = _pGsGlobal->DH;
    _gsk_base_magh   = _pGsGlobal->MagH;
    _gsk_base_magv   = _pGsGlobal->MagV;
    _gsk_base_startx = _pGsGlobal->StartX;
    _gsk_base_starty = _pGsGlobal->StartY;

    /* GSK_Init is now usable. Mark it before applying the saved display
       transform: _GskApplyDisplay used to return early here, so offsets,
       overscan and widescreen silently failed whenever a saved mode caused
       a boot-time GS reinitialisation. */
    _gsk_initialised = 1;

    /* Apply the fixed frontend/display geometry. Game options are handled
       by the final game sprite only. */
    _GskApplyDisplay();

    /* PMODE / DISPLAY1 / DISPLAY2 are now left at the values that
       gsKit_init_screen programmed (PMODE=0x8046 with CRTMD=1,
       DISPLAY1/2 with gsKit's auto-computed magnification). The
       previous code re-emitted those three registers with the
       iaddis legacy layout (PMODE=0xFF61, DW=2560, MagV=0) to
       work around a NetherSX2-only artefact, but that combination
       puts the PCRTC in a non-standard mode (CRTMD=0, EN1=1,
       EN2=0) that the real PS2 silicon does not handle the same
       way as emulators - on real hardware the picture comes up
       small in the centre with vertical-stripe garbage around it,
       because gsKit_sync_flip only updates DISPFB2 and DISPFB1
       (the only one being read with EN1=1, EN2=0) is left at its
       initial value, breaking double buffering.

       picodrive and Open-PS2-Loader both let gsKit handle PMODE
       and DISPLAY entirely, and both render correctly on real
       PS2. We follow the same pattern.

       If the NetherSX2 visual issue resurfaces, gate the override
       behind a build flag (e.g. -DBUILD_FOR_NETHERSX2=1) instead
       of penalising real hardware. */
    (void)dispx;
    (void)dispy;
    (void)width;
    (void)height;

    /* COLCLAMP is re-emitted every frame in GSK_ResetFrame (see
       comment there). The original iaddis pipeline (gs.c) set
       COLCLAMP=1 as part of GS_SetEnv but gsKit_init_screen does
       not touch it, so it sits at the GS reset default (0). */

    gsKit_set_test (_pGsGlobal, GS_ZTEST_OFF);
    gsKit_set_clamp(_pGsGlobal, GS_CMODE_REPEAT);
    gsKit_set_primalpha(_pGsGlobal,
        GS_SETREG_ALPHA(0, 1, 0, 1, 0x80), 0); /* Cs*As + Cd*(1-As) */

    gsKit_TexManager_init(_pGsGlobal);
    gsKit_mode_switch(_pGsGlobal, GS_ONESHOT);

    /* Clear both buffers so the screen starts black. */
    gsKit_clear(_pGsGlobal, 0);
    gsKit_queue_exec(_pGsGlobal);
    gsKit_finish();
    gsKit_sync_flip(_pGsGlobal);
    gsKit_clear(_pGsGlobal, 0);
    gsKit_queue_exec(_pGsGlobal);
    gsKit_finish();
    gsKit_sync_flip(_pGsGlobal);

}

/* A fixed scanout and frontend transform for the selected output mode.
   Game overscan/aspect/position no longer program display registers. */
static void _GskApplyRenderTransform(void)
{
    GPPrimSetTransform((float)_gsk_fb_width / GSK_LOGICAL_W,
                       (float)_gsk_fb_height / GSK_LOGICAL_H, 0.0f, 0.0f);
}

static void _GskApplyDisplay(void)
{
    GSGLOBAL *gs = _pGsGlobal;
    if (!_gsk_initialised || !gs)
        return;
    gs->DW = _gsk_base_dw;
    gs->DH = _gsk_base_dh;
    gs->MagH = _gsk_base_magh;
    gs->MagV = _gsk_base_magv;
    gs->StartX = _gsk_base_startx;
    gs->StartY = gs->Interlace == GS_INTERLACED
        ? DisplayAlignInterlacedY(_gsk_base_starty, 0) : _gsk_base_starty;
    gsKit_set_display_offset(gs, 0, 0);
    _GskApplyRenderTransform();
    DLog("[video-layout] mode=%d interlace=%d field=%d fb=%dx%d display=%dx%d mag=%d/%d start=%d/%d ui=fixed",
         _gsk_active_mode, gs->Interlace, gs->Field, gs->Width, gs->Height,
         gs->DW, gs->DH, gs->MagH, gs->MagV, gs->StartX, gs->StartY);
}

void GSK_SetGameplayViewport(int on)
{
    int new_state = on ? 1 : 0;
    if (_gsk_gameplay_view == new_state)
        return;
    _gsk_gameplay_view = new_state;
    DLog("[video-viewport] game=%d scanout and frontend unchanged", new_state);
}

void GSK_SetDisplayOffset(int x, int y)
{
    g_GskDispOffX = x;
    g_GskDispOffY = y;
}

void GSK_SetOverscan(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g_GskOverscan = percent;
}

void GSK_SetWidescreen(int on)
{
    g_GskWidescreen = on ? 1 : 0;
}

void GSK_SetContentRegion(int region)
{
    if (region == GSK_CONTENT_NTSC || region == GSK_CONTENT_PAL)
        _gsk_content_region = region;
    else
        _gsk_content_region = GSK_CONTENT_UNKNOWN;
}

int GSK_TvStandardNeedsReinit(void)
{
    int target;

    if (!_gsk_initialised || !_pGsGlobal)
        return 0;
    if (_gsk_active_mode == GSK_VIDMODE_1080I)
        return 0;

    target = _gsk_ResolveTvMode();
    return (_pGsGlobal->Mode != target) ? 1 : 0;
}

void GSK_ReinitVideo(void)
{
    GSGLOBAL *oldGlobal;

    if (!_gsk_initialised) {
        return;
    }

    GSK_DrainAndWait();
    oldGlobal = _pGsGlobal;
    _gsk_initialised = 0;
    _pGsGlobal = NULL;
    if (oldGlobal)
        gsKit_deinit_global(oldGlobal);

    GSK_Init(_gsk_arg_w, _gsk_arg_h, _gsk_arg_dispx, _gsk_arg_dispy,
             _gsk_arg_psm, _gsk_arg_psmz, _gsk_arg_mode, _gsk_arg_interlace);
}

int GSK_GetActiveVideoMode(void)
{
    return _gsk_active_mode;
}

int GSK_GetRefreshHz(void)
{
    if (!_pGsGlobal)
        return 60;
    return (_pGsGlobal->Mode == GS_MODE_PAL) ? 50 : 60;
}

Uint32 GSK_VramAllocTBP(Uint32 nBytes)
{
    u32 addr;

    if (!_gsk_initialised || !_pGsGlobal) {
        return 0;
    }

    addr = gsKit_vram_alloc(_pGsGlobal, nBytes, GSKIT_ALLOC_USERBUFFER);
    if (addr == GSKIT_ALLOC_ERROR) {
        return 0;
    }
    return addr / 256;
}

void GSK_DrainAndWait(void)
{
    if (!_gsk_initialised) {
        return;
    }

    gsKit_queue_exec(_pGsGlobal);
    gsKit_finish();
    DmaSyncGIF();
}

void GSK_FlushFrame(void)
{
    if (!_gsk_initialised) {
        return;
    }

    gsKit_queue_exec(_pGsGlobal);
    gsKit_finish();
}

void GSK_SyncFlip(void)
{
    if (!_gsk_initialised) {
        return;
    }

    GSGLOBAL *gs = _pGsGlobal;
    const u64 vsint = 1u << 3;
    const u64 field = 1u << 13;
    const Uint32 earlyBlank = PROFCTR_COUNT_HZ / 1000u;
    // 480i NTSC uses 60000/1001 fields per second.
    const Uint32 ntscField = (Uint32)((Uint64)PROFCTR_COUNT_HZ * 1001u / 60000u);
    u64 csr;
    if (_gsk_gameplay_view && _gsk_active_mode == GSK_VIDMODE_480I &&
        gs->Mode == GS_MODE_NTSC && !gs->FirstFrame &&
        gs->DoubleBuffering == GS_SETTING_ON)
    {
        /* gsKit clears VSINT before it waits, even when a fresh edge
           arrives between our probe and that clear. Own the flag from
           the first read through the swap so an unobserved edge survives. */
        const Uint32 vblank = (Uint32)TestVRstart();
        csr = *GS_CSR;
        const Uint32 started = GetVRstartCycle();
        Uint32 now;
        __asm__ __volatile__("mfc0 %0, $9" : "=r"(now));
        const int eeFresh = vblank && vblank != _gsk_last_flip_vblank &&
            vblank == (Uint32)TestVRstart() &&
            now - started <= earlyBlank;
        const int nextField = (csr & field) != _gsk_last_flip_field;
        const Uint32 fromEdge = now - _gsk_flip_edge_cycle;
        // GS can expose the new field before the EE handler runs. Use the
        // direct GS edge measured by the previous wait to bound its age.
        const int gsFresh = _gsk_flip_edge_known && nextField &&
            fromEdge >= ntscField - earlyBlank / 8u &&
            fromEdge <= ntscField + earlyBlank;
        const int fieldAdvanced = nextField || ((csr & vsint) &&
            (!_gsk_flip_edge_known || fromEdge >= 2u * ntscField - earlyBlank / 8u));
        int reuse = (eeFresh && fieldAdvanced) || gsFresh;
        Uint32 edge = eeFresh ? started : _gsk_flip_edge_cycle + ntscField;
        if (!reuse)
        {
            if (csr & vsint)
            {
                *GS_CSR = vsint;
                // If the next field arrived during the acknowledgement,
                // its GS parity and the EE timestamp still identify it.
                csr = *GS_CSR;
                const Uint32 fresh = (Uint32)TestVRstart();
                const Uint32 freshStarted = GetVRstartCycle();
                __asm__ __volatile__("mfc0 %0, $9" : "=r"(now));
                reuse = fresh && fresh != vblank &&
                    fresh == (Uint32)TestVRstart() &&
                    now - freshStarted <= earlyBlank &&
                    (csr & field) != _gsk_last_flip_field;
                if (reuse) edge = freshStarted;
            }
            if (!reuse)
            {
                do { csr = *GS_CSR; } while (!(csr & vsint));
                __asm__ __volatile__("mfc0 %0, $9" : "=r"(edge));
            }
        }
        _gsk_flip_edge_cycle = edge;
        _gsk_flip_edge_known = 1;
        gsKit_display_buffer(gs);
        *GS_CSR = vsint;
        gs->ActiveBuffer ^= 1;
        gsKit_setactive(gs);
#if SNDBG_LOG
        if (reuse) ++_rasterReusedVblank;
#endif
    }
    else
    {
        gsKit_sync_flip(gs);
        csr = *GS_CSR;
        gsKit_vsync_nowait();
        _gsk_flip_edge_known = 0;
    }
    _gsk_last_flip_vblank = (Uint32)TestVRstart();
    _gsk_last_flip_field = csr & field;
#if SNDBG_LOG
    if (_gsk_gameplay_view && _pGsGlobal->Interlace == GS_INTERLACED)
    {
        unsigned field = (unsigned)((*(volatile u64 *)0x12001000u >> 13) & 1u);
        int buffer = _pGsGlobal->ActiveBuffer & 1;
        ++_rasterFieldCount[field];
        ++_rasterFlipCount;
        if (_rasterPreviousField == (int)field) ++_rasterFieldRepeat;
        if (_rasterPreviousBuffer == buffer) ++_rasterBufferRepeat;
        _rasterPreviousField = (int)field;
        _rasterPreviousBuffer = buffer;
    }
    else
    {
        _rasterPreviousField = _rasterPreviousBuffer = -1;
    }
#endif
}

static ScreenBlitRect _GskScreenRect(GSGLOBAL *gs, unsigned width, unsigned first, unsigned lines)
{
    GameViewport v = DisplayGameViewport(gs->Width, gs->Height, g_GskOverscan,
                            g_GskWidescreen, g_GskDispOffX, g_GskDispOffY,
                            _gsk_vck, gs->MagH + 1, gs->Interlace == GS_INTERLACED);
    return ScreenBlitGeometryViewport(v.x, v.y, v.width, v.height, width, first, lines);
}

static int _gsk_deferred_clear;

static void _GskClearFull(GSGLOBAL *gs)
{
    u8 previous_alpha = gs->PrimAlphaEnable;
    gs->PrimAlphaEnable = GS_SETTING_OFF;
    gsKit_clear(gs, 0);
    gs->PrimAlphaEnable = previous_alpha;
    _gsk_deferred_clear = 0;
}

void GSK_ResetFrame(int opaqueScreen)
{
    GSGLOBAL *gs;
    u64 *p_data;

    _gsk_deferred_clear = 0;
    if (!_gsk_initialised || !_pGsGlobal) {
        return;
    }

    gs = _pGsGlobal;

    /* Allocate a five-register A+D GIF tag in gsKit's heap.  The
       queue will dispatch it before any subsequent prim, so FRAME_1,
       XYOFFSET_1, ALPHA_1 and COLCLAMP are all refreshed before
       drawing actually happens.

       XYOFFSET_1 must be restored here because the SNES per-scanline
       blender (snppublend_gs.cpp) overwrites it on every Exec() call
       with a line-specific value (0x8000, 0x8000 - iLine*16).  The
       old End() restore through GPFifo reached GIF only *after*
       gsKit's queue drained (see GPFifoPause → GSK_DrainAndWait).
       The redundant raw restore is now omitted; without this reset,
       textured prims would draw with stale XYOFFSET, which shifts the
       sprite hundreds of pixels off-screen — the visible symptom is a
       permanently frozen menu image because the game output never
       lands inside the visible framebuffer area.

       ALPHA_1 must be restored here for the symmetric reason:  the
       blender's per-scanline DMA chain rewrites ALPHA_1 several times
       (snppublend_gs.cpp _SNPPUBlendBuildList) and leaves it at
       GS_SET_ALPHA(1, 2, 0, 2, 0x80), i.e. output = (Cd - 0) * As + 0
       = Cd * As.  The blender's End() does *not* restore ALPHA_1, and
       gsKit's prim helpers (gsKit_prim_sprite,
       gsKit_prim_sprite_texture_3d, ...) emit only PRIM / color / XY
       per draw — they never re-emit ALPHA_1.  The gsKit init value
       set via gsKit_set_primalpha (GS_SETREG_ALPHA(0, 1, 0, 1, 0x80)
       = standard (Cs - Cd) * As + Cd) therefore stays clobbered for
       the rest of the session.  Any subsequent gsKit prim drawn with
       ABE = 1 (every font draw, every PolyBlend(TRUE) rect, the menu
       selection bar, the "SRAM saved." modal, ...) ends up computing
       output = Cd, which leaves the framebuffer unchanged and makes
       the entire menu overlay invisible — the visible symptom on the
       L2+R2 game-exit path is a frozen darkened game frame with no
       menu UI on top, while audio and input keep responding.  This
       is the same class of bug PR #60 fixed for FRAME_1 / XYOFFSET_1
       but in the opposite (game → menu) direction. */
    /* COLCLAMP = 1 clamps per-channel alpha-blend / colour-math
       results to 0..255.  The GS reset default is 0 (wrap on
       overflow); the original iaddis pipeline (gs.c) programmed
       COLCLAMP = 1 in GS_SetEnv but the gsKit migration dropped
       that write.  Without it, any final composition draw that
       saturates a channel (sprite or BG2/BG3 region overlapping
       BG1 with alpha) ends up wrapping the high bits, which on
       the visible framebuffer appears as banded/striped corruption
       in those regions while BG1-only pixels (the borders) stay
       intact.  Restoring it per-frame here matches the cadence of
       the FRAME / XYOFFSET / ALPHA restores. */
    p_data = (u64 *)gsKit_heap_alloc(gs, 5, 80, GIF_AD);
    if (!p_data) {
        return;
    }

    *p_data++ = GIF_TAG_AD(5);
    *p_data++ = GIF_AD;
    *p_data++ = GS_SETREG_FRAME_1(
        gs->ScreenBuffer[gs->ActiveBuffer & 1] / 8192,
        gs->Width / 64,
        gs->PSM,
        0);
    *p_data++ = GS_REG_FRAME_1;
    *p_data++ = GS_SETREG_XYOFFSET_1(gs->OffsetX, gs->OffsetY);
    *p_data++ = GS_XYOFFSET_1;
    /* Standard alpha blend: output = (Cs - Cd) * As + Cd.  Matches the
       value gsKit_set_primalpha() programmed at GSK_Init() time. */
    *p_data++ = GS_SETREG_ALPHA(0, 1, 0, 1, 0x80);
    *p_data++ = GS_REG_ALPHA_1;
    /* COLCLAMP = 1 (clamp).  Register 0x46 takes a single bit. */
    *p_data++ = (u64)1;
    *p_data++ = (u64)GS_REG_COLCLAMP;

    *p_data++ = GS_GetScissorReg();
    *p_data++ = GS_REG_SCISSOR_1;

    /* The game blit is opaque (ABE=0, full FB mask). Avoid painting
       its interior twice, but never defer for menus, black screens
       or a test state that could discard pixels of the blit. */
    _gsk_deferred_clear = opaqueScreen && !gs->Test->ATE && !gs->Test->DATE;
    if (!_gsk_deferred_clear)
        _GskClearFull(gs);
}

void GSK_DrawScreen(Uint32 tbp, Uint32 width, Uint32 psm, int linear,
                    Uint32 firstLine, Uint32 lines, Uint32 rgba, int scanlines,
                    int aimX, int aimY)
{
    GSGLOBAL *gs = _pGsGlobal;
    u64 *p;
    ScreenBlitRect r;
    RasterRect clear[4];
    unsigned clearCount = 0, clearRegs, totalRegs;

    if (!_gsk_initialised || !gs)
        return;
    if (!lines || lines > 240 || firstLine > 256 - lines ||
        (width != 256 && width != 512))
    {
        if (_gsk_deferred_clear) _GskClearFull(gs);
        return;
    }
    r = _GskScreenRect(gs, width, firstLine, lines);
    if (_gsk_deferred_clear)
        clearCount = ScreenBlitClearRects(&r, gs->Width, gs->Height, clear);
    clearRegs = ScreenClearRegisterCount(clearCount);
    totalRegs = SCREEN_BLIT_REGS + clearRegs;
    /* Preserve the gsKit filter bookkeeping for subsequent UI primitives.
       TEX0/UV/XYZ are emitted directly so the exclusive UV endpoint is
       never shortened by a generic texture helper. Region clamp prevents
       filtering from mixing unused rows or the opposite texture edge. */
    gsKit_set_texfilter(gs, linear ? GS_FILTER_LINEAR : GS_FILTER_NEAREST);
    p = (u64 *)gsKit_heap_alloc(gs, totalRegs, totalRegs * 16, GIF_AD);
    if (!p)
    {
        if (_gsk_deferred_clear) _GskClearFull(gs);
        return;
    }
    *p++ = GIF_TAG_AD(totalRegs);
    *p++ = GIF_AD;
    /* One packet guarantees the complement and the game sprite are
       queued together. The existing texture/filter/overlay path follows. */
    ScreenClearRegisters(p, clear, clearCount, gs->OffsetX, gs->OffsetY);
    p += clearRegs * 2;
    _gsk_deferred_clear = 0;
    ScreenBlitRegisters(p, &r, gs->OffsetX, gs->OffsetY, tbp, width,
                        psm, linear, firstLine, lines, rgba);
    _gsk_invalidate_pending = 0;

    if (scanlines)
    {
        u8 previous_alpha = gs->PrimAlphaEnable;
        gs->PrimAlphaEnable = GS_SETTING_ON;
        for (unsigned y = 0; y < lines; y += 2)
        {
            int y0 = r.y + (int)(y * r.height / lines);
            int y1 = r.y + (int)((y + 1) * r.height / lines);
            if (y1 > y0)
                gsKit_prim_sprite(gs, r.x, y0, r.x + r.width, y1,
                                  10, 0x3f80000029000000ULL);
        }
        gs->PrimAlphaEnable = previous_alpha;
    }

    if (aimX >= 0 && aimX < 256 && aimY >= 0 && (Uint32)aimY < lines)
    {
        const int x = r.x + aimX * r.width / 256;
        const int y = r.y + aimY * r.height / (int)lines;
        const int left = x - 6 < r.x ? r.x : x - 6;
        const int top = y - 6 < r.y ? r.y : y - 6;
        const int right = x + 7 > r.x + r.width ? r.x + r.width : x + 7;
        const int bottom = y + 7 > r.y + r.height ? r.y + r.height : y + 7;
        const u64 color = 0x3f80000080ffffffULL;
        gsKit_prim_sprite(gs, left, y, right, y + 1, 11, color);
        gsKit_prim_sprite(gs, x, top, x + 1, bottom, 11, color);
    }
}

void GSK_InvalidateTextureCache(void)
{
    _gsk_invalidate_pending = 1;
}

/* Internal: callers in gpprim.c should consult this and emit a
   TEXFLUSH register write before binding a texture if a blender
   chain has run since the last bind. */
int GSK_TakeInvalidatePending(void)
{
    int p = _gsk_invalidate_pending;
    _gsk_invalidate_pending = 0;
    return p;
}

void *GSK_AsUncached(void *ptr)
{
    Uint32 addr = (Uint32)ptr;

    /* NULL stays NULL. */
    if (!addr) {
        return ptr;
    }

    /* Only KSEG0 / KUSEG cached pointers (top nibble 0x0..0x1, i.e.
       byte address < 0x20000000) can be aliased through KSEG1 by
       setting bit 29. Anything in 0x20000000+ is already uncached
       (KSEG1) or is a kernel/io segment that must not be touched
       through the alias trick.

       PS2 main RAM is 32MB at 0x00000000-0x01FFFFFF, so any legitimate
       pointer into a buffer the EE allocates falls well below the
       0x10000000 threshold. We assert a tighter bound (<256MB) to
       catch accidental use with stack/scratchpad/IO addresses while
       still allowing future memory-map changes. The assert is
       compile-out in CODE_RELEASE so it has zero hot-path cost. */
    assert((addr & 0xF0000000) == 0 &&
           "GSK_AsUncached: pointer is outside physical RAM (<256MB)");

    return (void *)(addr | 0x20000000);
}

#if SNDBG_LOG
static RasterTrace _raster;
static unsigned _rasterSerial, _rasterReported, _rasterLastMissing, _rasterLastDuplicate, _rasterLastInvalid;
static unsigned _rasterLastLines;
static unsigned _rasterLastLog;
static int _rasterLayoutValid;
static int _rasterLastGeometry[14];
static unsigned _rasterWindowFrames, _rasterWindowBad, _rasterWindowMaxMissing, _rasterWindowMaxDuplicate;
static int _rasterWindowFirstMissing = -1;

void GSK_RasterBegin(void) { RasterTraceReset(&_raster); }
void GSK_RasterSubmit(int first, unsigned count, unsigned kind)
{ RasterTraceMark(&_raster, first, count, kind); }
void GSK_RasterEnd(void) { ++_rasterSerial; }
void GSK_RasterReport(unsigned first, unsigned count)
{
    GSGLOBAL *gs = _pGsGlobal;
    if (!gs || _rasterReported == _rasterSerial || !count || first >= 256 || count > 256-first) return;
    _rasterReported = _rasterSerial;
    RasterCoverage c = RasterTraceCoverage(&_raster, first, count);
    ++_rasterWindowFrames;
    if (c.missing || c.duplicate || _raster.invalid) ++_rasterWindowBad;
    if (c.missing > _rasterWindowMaxMissing) {
        _rasterWindowMaxMissing = c.missing;
        _rasterWindowFirstMissing = c.firstMissing;
    }
    if (c.duplicate > _rasterWindowMaxDuplicate) _rasterWindowMaxDuplicate = c.duplicate;
    int changed = c.missing != _rasterLastMissing || c.duplicate != _rasterLastDuplicate ||
        _raster.invalid != _rasterLastInvalid || count != _rasterLastLines;
    if (!_rasterLastLog || _rasterSerial % 120 == 0 ||
        (changed && _rasterSerial - _rasterLastLog >= 15))
    {
        ScreenBlitRect r = _GskScreenRect(gs, 256, first, count);
        _rasterLastLog = _rasterSerial;
        DLog("[raster] frame=%u mode=%d producer=%d visible=%u+%u missing=%u first=%d dup=%u first=%d invalid=%u",
             _rasterSerial, 2, 2, first, count, c.missing, c.firstMissing,
             c.duplicate, c.firstDuplicate, _raster.invalid);
        DLog("[raster-gif] submits math/direct/raw/black=%u/%u/%u/%u rows=%u/%u/%u/%u",
            _raster.submits[0], _raster.submits[1], _raster.submits[2], _raster.submits[3],
            _raster.rows[0], _raster.rows[1], _raster.rows[2], _raster.rows[3]);
        int geometry[14] = {gs->Width, gs->Height, gs->Field, gs->Interlace,
            r.x, r.y, r.width, r.height, (int)r.u0, (int)r.v0, (int)r.u1, (int)r.v1,
            g_GskTextureFilter, _gsk_active_mode};
        if (!_rasterLayoutValid || memcmp(geometry, _rasterLastGeometry, sizeof geometry))
        {
            DLog("[raster-fit] fb=%dx%d field-mode=%d int=%d rect=%d,%d %dx%d uv=%u,%u-%u,%u filter=%d",
                gs->Width, gs->Height, gs->Field, gs->Interlace,
                r.x,r.y,r.width,r.height,r.u0,r.v0,r.u1,r.v1,g_GskTextureFilter);
            memcpy(_rasterLastGeometry, geometry, sizeof geometry);
            _rasterLayoutValid = 1;
        }
        DLog("[raster-flip] flips=%u field0/1=%u/%u repeated-field=%u repeated-buffer=%u drawbuf=%d reused-vblank=%u",
            _rasterFlipCount, _rasterFieldCount[0], _rasterFieldCount[1],
            _rasterFieldRepeat, _rasterBufferRepeat, gs->ActiveBuffer, _rasterReusedVblank);
        _rasterFlipCount = _rasterFieldCount[0] = _rasterFieldCount[1] = _rasterReusedVblank = 0;
        _rasterFieldRepeat = _rasterBufferRepeat = 0;
        DLog("[raster-window] frames=%u bad=%u max-missing=%u first=%d max-dup=%u",
             _rasterWindowFrames, _rasterWindowBad, _rasterWindowMaxMissing,
             _rasterWindowFirstMissing, _rasterWindowMaxDuplicate);
        _rasterWindowFrames = _rasterWindowBad = _rasterWindowMaxMissing = _rasterWindowMaxDuplicate = 0;
        _rasterWindowFirstMissing = -1;
        _rasterLastMissing=c.missing; _rasterLastDuplicate=c.duplicate; _rasterLastInvalid=_raster.invalid;
        _rasterLastLines=count;
    }
}

#endif
