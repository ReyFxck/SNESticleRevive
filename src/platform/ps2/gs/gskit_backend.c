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
#include "audio_log.h"

/* Legacy logical coordinate space the entire UI was written in.
   480i keeps the proven 640x480 framebuffer for the homebrew UI. During
   gameplay only, the PCRTC reads a 512-pixel-wide source window and the
   logical renderer switches to exact 2x horizontal scaling. 1080i keeps
   its existing 640x480 source path. */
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

/* Video mode + display offset (selectable in the Settings screen).
   480i uses the exact blit by default; legacy remains available for A/B. */
int g_GskVideoMode  = GSK_VIDMODE_480I;
int g_GskTvStandard = GSK_TV_STANDARD_AUTO;
int g_GskDispOffX  = 0;
int g_GskDispOffY  = 0;
int g_GskOverscan  = 0;   /* 0..100 shrink of display area */
int g_GskWidescreen = 0;  /* 0 = 4:3, 1 = safe 16:9 presentation */
int g_GskTextureFilter = 0; /* 0 = nearest/sharp, 1 = linear/smooth */
int g_GskRasterProbe = 0;
int g_GskScanlines = 0;     /* 0 = off, 1 = translucent scanline overlay */
static int _gsk_vck         = 4;   /* display-offset VCK units            */
static int _gsk_fb_width    = 640; /* active FB width                     */
static int _gsk_fb_height   = 480; /* active FB height                    */
static int _gsk_active_mode = GSK_VIDMODE_480I; /* mode the GS is in now   */
static int _gsk_gameplay_view = 0; /* UI/game presentation selector       */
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
    case GSK_VIDMODE_480P:
        /* Progressive comparison: no alternating fields, 640x480
           allocation comparable to the older field mode. Requires a compatible output. */
        _pGsGlobal->Mode      = GS_MODE_DTV_480P;
        _pGsGlobal->Interlace = GS_NONINTERLACED;
        _pGsGlobal->Field     = GS_FRAME;
        _gsk_fb_width         = 640;
        _gsk_fb_height        = 480;
        _gsk_vck              = 1;
        break;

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

    case GSK_VIDMODE_480I_FIXED:
        /* Use the same 512-pixel window for menus and games. In SD,
           512 * 5 VCK = 2560 VCK, equal to the legacy 640 * 4 window.
           Each SNES row is drawn twice into a full-height field buffer. */
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FIELD;
        _gsk_fb_width         = 512;
        _gsk_fb_height        = 480;
        _gsk_vck              = 5;
        break;

    case GSK_VIDMODE_480I_FRAME:
        /* gsKit modetest uses half-height buffers with interlaced GS_FRAME.
           Both fields scan the same source row grid, not alternating rows
           of a 480-line framebuffer. The video timing stays NTSC/PAL. */
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FRAME;
        _gsk_fb_width         = 640;
        _gsk_fb_height        = 240;
        _gsk_vck              = 4;
        break;

    case GSK_VIDMODE_480I_EXACT:
    case GSK_VIDMODE_480I_LEGACY:
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FIELD;
        /* Keep the physical framebuffer at 640x480 so the homebrew UI keeps
           its original 2.5x horizontal layout and VRAM geometry. Gameplay
           switches presentation only: the same framebuffer is drawn at 2x
           (512 source pixels) and PCRTC MAGH is raised so those 512 pixels
           still occupy the exact same TV output width. This avoids a costly
           GS/VRAM reinitialisation when entering/leaving the menu. */
        _gsk_fb_width         = 640;
        _gsk_fb_height        = 480;
        _gsk_vck              = 4;
        break;

    case GSK_VIDMODE_480I:
    default:
        /* Keep NTSC/PAL interlaced signalling but give both fields the
           same 240-line source grid. Never switch DISPLAY or the source
           width on transitions between the homebrew menu and gameplay. */
        g_GskVideoMode        = GSK_VIDMODE_480I;
        _pGsGlobal->Mode      = _gsk_ResolveTvMode();
        _pGsGlobal->Interlace = GS_INTERLACED;
        _pGsGlobal->Field     = GS_FRAME;
        _gsk_fb_width         = SD_FRAME_SOURCE_WIDTH;
        _gsk_fb_height        = SD_FRAME_SOURCE_HEIGHT;
        _gsk_vck              = SD_FRAME_VCK;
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

    /* Use the same centred 2560-VCK aperture as the old 640x480
       configuration. Do not depend on SDK-dependent MAGH rounding. */
    if (_gsk_active_mode == GSK_VIDMODE_480I)
    {
        const int dw = SD_FRAME_SOURCE_WIDTH * SD_FRAME_VCK;
        _pGsGlobal->StartX += (_pGsGlobal->DW - dw) / 2;
        _pGsGlobal->MagH = SD_FRAME_VCK - 1;
        _pGsGlobal->DW = dw;
    }

    /* Capture gsKit's computed DISPLAY params as the baseline for the
       overscan / widescreen transform. */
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

    /* Apply offset + overscan + widescreen (0/off = mode baseline). */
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

/* Only the old 640-wide SD modes need a gameplay aperture switch.
   The default uses a fixed 512-wide source for both UI and gameplay. */
static int _GskUsesShared640Window(int mode)
{
    return mode == GSK_VIDMODE_480I_LEGACY ||
           mode == GSK_VIDMODE_480I_EXACT ||
           mode == GSK_VIDMODE_480I_FRAME;
}

static void _GskApplyRenderTransform(void)
{
    float sx = (float)_gsk_fb_width / (float)GSK_LOGICAL_W;
    float sy = (float)_gsk_fb_height / (float)GSK_LOGICAL_H;

    if (_GskUsesShared640Window(_gsk_active_mode) && _gsk_gameplay_view)
        sx = 2.0f;

    GPPrimSetTransform(sx, sy, 0.0f, 0.0f);
}

static void _GskApplyDisplay(void)
{
    GSGLOBAL *gs = _pGsGlobal;
    int dw, dh, magh, startx, starty;

    if (!_gsk_initialised || !gs) {
        return;
    }

    dw     = _gsk_base_dw;
    dh     = _gsk_base_dh;
    magh   = _gsk_base_magh;
    startx = _gsk_base_startx;
    starty = _gsk_base_starty;

    /* 480i gameplay integer-scale path.
       NTSC and PAL SD both use the same 2560-VCK horizontal active width
       after gsKit normalisation. Raising MAGH from 3 to 4 makes DISPLAY read
       2560 / (4+1) = 512 framebuffer pixels instead of 640, while keeping
       the exact same output width and leaving PAL/NTSC timing untouched. */
    if (_GskUsesShared640Window(_gsk_active_mode) && _gsk_gameplay_view)
        magh = 4;

    /* Native SNES/NES 240p aperture.
       Keep the full 256x240 framebuffer untouched and narrow only the PCRTC
       sample width during gameplay. With a 256-wide 240p framebuffer gsKit
       normally resolves to 11 VCK/source-pixel; using 10 VCK/source-pixel
       keeps every source column uniform while pulling the picture inside a
       real CRT's visible aperture. The small X/Y bias follows the
       hardware-tested presentation used by SNESticle Aurora.
       Technique independently reimplemented for Revive; credit:
       Vinicius Nunes (@itsveenee), SNESticle Aurora. */
    if (_gsk_active_mode == GSK_VIDMODE_240P &&
        _gsk_gameplay_view &&
        g_GskOverscan == 0 &&
        _gsk_base_magh > 0)
    {
        int old_magh1 = _gsk_base_magh + 1;
        int new_magh1 = old_magh1 - 1;
        int srcpix = _gsk_base_dw / old_magh1;
        int new_dw = srcpix * new_magh1;

        if (new_magh1 < 1)
            new_magh1 = 1;

        startx += (dw - new_dw) / 2 - (2 * new_magh1);
        starty += 1;
        dw = new_dw;
        magh = new_magh1 - 1;
    }

    /* Overscan: shrink the active area and recentre (adds a border to
       compensate TVs that crop the edges). */
    if (g_GskOverscan > 0)
    {
        int sx = (_gsk_base_dw * g_GskOverscan) / 1300;
        int sy = (_gsk_base_dh * g_GskOverscan) / 1300;
        dw     = _gsk_base_dw - sx * 2;
        dh     = _gsk_base_dh - sy * 2;
        startx = _gsk_base_startx + sx;
        starty = _gsk_base_starty + sy;
    }

    /* Widescreen is a GAMEPLAY presentation choice. Keep the homebrew UI
       on the normal 4:3 aperture so CRT overscan cannot hide browser
       columns/buttons (GitHub #60). The game keeps the same anamorphic
       ~16:9 path as before. */
    if (g_GskWidescreen && _gsk_gameplay_view)
    {
        int magh1  = magh + 1;
        int srcpix = magh1 ? dw / magh1 : dw;
        int new_magh1 = (magh1 * 4 + 1) / 3;   /* ~ x1.333 (4:3 -> 16:9) */
        int new_dw1;

        if (new_magh1 > 16) new_magh1 = 16;    /* MAGH is a 4-bit field  */
        if (new_magh1 < 1)  new_magh1 = 1;
        new_dw1 = new_magh1 * srcpix;

        startx -= (new_dw1 - dw) / 2;          /* keep the picture centred */
        dw   = new_dw1;
        magh = new_magh1 - 1;
    }

    gs->DW     = dw;
    gs->DH     = dh;
    gs->MagH   = magh;
    gs->MagV   = _gsk_base_magv;
    gs->StartX = startx;
    gs->StartY = starty;

    /* Re-emit DISPLAY1/2 (also folds in the user X/Y offset). */
    /* The two fields must start on the same raster parity. gsKit aligns
       StartY at init, but the overscan transform and saved Y offset can
       undo that alignment. Progressive output retains its offset semantics. */
    int displayOffsetY = g_GskDispOffY;
    if (gs->Interlace == GS_INTERLACED)
    {
        /* gsKit masks StartYOffset to even, independently of StartY.
           Align the combined origin, then pass an even StartY and zero
           offset so gsKit cannot undo the correction. */
        gs->StartY = DisplayAlignInterlacedY(starty, displayOffsetY);
        starty = gs->StartY;
        displayOffsetY = 0;
    }
    gsKit_set_display_offset(gs, g_GskDispOffX * _gsk_vck, displayOffsetY);
    DLog("[video-layout] mode=%d interlace=%d field=%d fb=%dx%d display=%dx%d mag=%d/%d start=%d/%d game=%d overscan=%d filter=%d blit=%s",
           _gsk_active_mode, gs->Interlace, gs->Field, gs->Width, gs->Height,
           dw, dh, magh, gs->MagV, startx + g_GskDispOffX * _gsk_vck,
           starty + displayOffsetY, _gsk_gameplay_view, g_GskOverscan,
           g_GskTextureFilter,
           _gsk_active_mode == GSK_VIDMODE_480I_LEGACY ? "legacy" : "exact");
    _GskApplyRenderTransform();
}

void GSK_SetGameplayViewport(int on)
{
    int new_state = on ? 1 : 0;

    if (_gsk_gameplay_view == new_state)
        return;

    _gsk_gameplay_view = new_state;

    /* Gameplay/UI presentation can differ in every mode when widescreen is
       enabled. 480i also switches its 512-source integer window and 240p its
       CRT aperture; 1080i only needs the widescreen state change. */
    if (_gsk_initialised)
    {
        /* In fixed-window mode with normal aspect, the physical display
           geometry is identical. Avoid rewriting scanout on menu toggles. */
        if ((_gsk_active_mode == GSK_VIDMODE_480I ||
             _gsk_active_mode == GSK_VIDMODE_480I_FIXED) && !g_GskWidescreen)
        {
            _GskApplyRenderTransform();
            DLog("[video-viewport] fixed mode=%d game=%d scanout unchanged", _gsk_active_mode, _gsk_gameplay_view);
        }
        else
            _GskApplyDisplay();
    }
}

void GSK_SetDisplayOffset(int x, int y)
{
    g_GskDispOffX = x;
    g_GskDispOffY = y;
    _GskApplyDisplay();
}

void GSK_SetOverscan(int percent)
{
    if (percent < 0)   percent = 0;
    if (percent > 100) percent = 100;
    g_GskOverscan = percent;
    _GskApplyDisplay();
}

void GSK_SetWidescreen(int on)
{
    g_GskWidescreen = on ? 1 : 0;
    _GskApplyDisplay();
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
    if (_gsk_active_mode == GSK_VIDMODE_1080I ||
        _gsk_active_mode == GSK_VIDMODE_480P)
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

    gsKit_sync_flip(_pGsGlobal);
}

void GSK_ResetFrame(void)
{
    GSGLOBAL *gs;
    u64 *p_data;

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
       blender's End() restores it through the GPFifo chain, but that
       chain is dispatched *after* gsKit's queue has already drained
       (see GPFifoPause → GSK_DrainAndWait ordering).  Any gsKit
       textured prim queued between End() and GPFifoFlush therefore
       draws with the blender's stale XYOFFSET, which shifts the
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

    /* Clear the complete PHYSICAL framebuffer, not only the transformed
       256x240 canvas, so overscan borders never retain stale pixels. */
    {
        u8 previous_alpha = gs->PrimAlphaEnable;
        gs->PrimAlphaEnable = GS_SETTING_OFF;
        gsKit_clear(gs, 0);
        gs->PrimAlphaEnable = previous_alpha;
    }
}

void GSK_DrawScreen(Uint32 tbp, Uint32 width, Uint32 psm, int linear,
                    Uint32 firstLine, Uint32 lines, Uint32 rgba)
{
    GSGLOBAL *gs = _pGsGlobal;
    u64 *p;
    unsigned dstWidth;
    ScreenBlitRect r;

    if (!_gsk_initialised || !gs || !lines || lines > 240 ||
        firstLine > 256 - lines || (width != 256 && width != 512))
        return;
    dstWidth = (unsigned)(GPPrimGetScaleX() * GSK_LOGICAL_W);
    r = ScreenBlitGeometry(dstWidth, gs->Height, width, firstLine, lines);
    /* Preserve the gsKit filter bookkeeping for subsequent UI primitives.
       TEX0/UV/XYZ are emitted directly so the exclusive UV endpoint is
       never shortened by a generic texture helper. Region clamp prevents
       filtering from mixing unused rows or the opposite texture edge. */
    gsKit_set_texfilter(gs, linear ? GS_FILTER_LINEAR : GS_FILTER_NEAREST);
    p = (u64 *)gsKit_heap_alloc(gs, SCREEN_BLIT_REGS, SCREEN_BLIT_REGS * 16, GIF_AD);
    if (!p)
        return;
    *p++ = GIF_TAG_AD(SCREEN_BLIT_REGS);
    *p++ = GIF_AD;
    ScreenBlitRegisters(p, &r, gs->OffsetX, gs->OffsetY, tbp, width,
                        psm, linear, firstLine, lines, rgba);
    _gsk_invalidate_pending = 0;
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
