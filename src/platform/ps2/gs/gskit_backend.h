/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the gskit backend interface for the PlayStation 2 Graphics Synthesizer backend.
 */

#ifndef _GSKIT_BACKEND_H
#define _GSKIT_BACKEND_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fully initialise the GS via gsKit. Mirrors the parameter set used
   by the original GS_InitGraph + GS_SetDispMode + GS_SetEnv calls.

   width/height : framebuffer size in pixels (e.g. 256x240).
   dispx/dispy  : display position (matches MAINLOOP_DISPX/Y).
   psm/psmz     : pixel formats (GS_PSMCT32 / GS_PSMZ16S, etc).
   mode         : 2 = NTSC, 3 = PAL (matches GS_NTSC / GS_PAL).
   interlace    : 0 = non-interlaced, 1 = interlaced.

   After this returns, GSK_GetGlobal() returns a usable GSGLOBAL *.
*/
void GSK_Init(int width, int height,
              int dispx, int dispy,
              int psm, int psmz,
              int mode, int interlace);

/* ---- Video mode + display offset (selectable in the Settings screen) ----
 *
 * Preserve existing video.cfg IDs; ID 2 (old 480p) remains reserved.
 * IDs 4 and 5 are opt-in presentation diagnostics. */
#define GSK_VIDMODE_240P  0   /* NTSC/PAL 256x240 progressive (CRT/AV)        */
#define GSK_VIDMODE_480I  1   /* NTSC/PAL interlaced, 512x240 FRAME source */
#define GSK_VIDMODE_480I_FRAME 4 /* SD interlaced, 640x240 source (test) */
#define GSK_VIDMODE_480I_FIXED 6 /* SD interlaced, fixed 512x480 window */
#define GSK_VIDMODE_480I_EXACT 5 /* SD interlaced, old 640x480 FIELD path */
#define GSK_VIDMODE_480P 7 /* DTV progressive 640x480 (component/compatible display) */
#define GSK_VIDMODE_480I_LEGACY 8 /* SD interlaced legacy screen blit control */
#define GSK_VIDMODE_1080I 3   /* DTV 1280x960 4:3 window in a 1080i raster     */

/* SD TV-standard policy. AUTO follows the loaded game's region; CONSOLE
   follows the BIOS region. Forced NTSC/PAL are useful for unusual displays. */
#define GSK_TV_STANDARD_AUTO     0
#define GSK_TV_STANDARD_CONSOLE  1
#define GSK_TV_STANDARD_NTSC     2
#define GSK_TV_STANDARD_PAL      3

#define GSK_CONTENT_UNKNOWN     -1
#define GSK_CONTENT_NTSC         0
#define GSK_CONTENT_PAL          1

extern int g_GskVideoMode;    /* one of GSK_VIDMODE_*    */
extern int g_GskTvStandard;   /* one of GSK_TV_STANDARD_* */
extern int g_GskDispOffX;     /* horizontal display offset (0 = centred) */
extern int g_GskDispOffY;     /* vertical display offset   (0 = centred) */
extern int g_GskOverscan;     /* 0..100 shrink of the display area (0 = none) */
extern int g_GskWidescreen;   /* 0 = 4:3, 1 = safe mode-specific 16:9           */
extern int g_GskTextureFilter;/* 0 = nearest/sharp, 1 = linear/smooth           */
/* Volatile diagnostic only: 0 normal, 1 CPU direct-color carrier,
   2 direct-color carrier plus framebuffer row ruler. */
extern int g_GskRasterProbe;
extern int g_GskScanlines;    /* 0 = off, 1 = translucent scanline overlay      */

/* Switch gameplay presentation without changing the underlying video mode:
   Default 480i uses a fixed 512x240 FRAME source for both views; old
   640-wide modes switch the aperture. Native 240p adjusts only the
   PCRTC aperture. */
void GSK_SetGameplayViewport(int on);

/* Set the display offset live (no VRAM realloc) and remember it for the
   next GSK_Init. X is in VCK units, matching FCEUmm-PS2. */
void GSK_SetDisplayOffset(int x, int y);

/* Apply overscan (0..100) live by re-emitting the GS DISPLAY register.
   0 reproduces gsKit's normal output exactly. */
void GSK_SetOverscan(int percent);

/* Toggle the PCRTC 16:9 presentation live (1 = on, 0 = 4:3). */
void GSK_SetWidescreen(int on);

/* Tell the backend which TV cadence the loaded content was authored for.
   AUTO uses this region to choose 50/60 Hz in SD modes. */
void GSK_SetContentRegion(int region);

/* True when the selected TV-standard policy resolves to a different physical
   SD standard than the GS is currently outputting. */
int GSK_TvStandardNeedsReinit(void);

/* Tear down and rebuild the GS for the current video mode / TV-standard
   policy. The caller MUST re-upload every VRAM-owned texture afterwards. */
void GSK_ReinitVideo(void);

/* The video mode the GS is currently programmed for (set by GSK_Init).
   Differs from g_GskVideoMode after the settings are loaded but before
   GSK_ReinitVideo() runs. */
int GSK_GetActiveVideoMode(void);

/* Refresh cadence of the active physical output. PAL SD modes are 50 Hz;
   NTSC and DTV modes are 60 Hz. Returns 60 before initialisation. */
int GSK_GetRefreshHz(void);

/* Returns the active gsKit global, or NULL if GSK_Init has not run. */
struct gsGlobal *GSK_GetGlobal(void);

/* Allocate a region of VRAM via gsKit's user buffer pool and return the
   address in TBP units (i.e. byte_offset / 256). 0 on failure. */
Uint32 GSK_VramAllocTBP(Uint32 nBytes);

/* Drain gsKit's draw queue, wait for path-3 DMA to finish, and clear
   the GIF channel. Use this before the SNES blender kicks its own raw
   DMA chain on the GIF channel. */
void GSK_DrainAndWait(void);

/* Drain gsKit's draw queue and wait. Equivalent to GSK_DrainAndWait
   but kept as a separate name for clarity in the per-frame flush. */
void GSK_FlushFrame(void);

/* Wait for VBlank, swap framebuffers and reset draw queues. Must be
   called once per frame, after GSK_FlushFrame. */
void GSK_SyncFlip(void);

/* Emit FRAME_1 and XYOFFSET_1 register writes into gsKit's queue,
   pointing at the currently active draw buffer and restoring the
   coordinate origin gsKit expects. Use this at the start of a render
   frame so that subsequent gsKit primitives draw to the right buffer
   at the right position.

   Why FRAME_1: the SNES per-scanline blender steers FRAME_1 to its
   render-to-texture target every frame and only restores it through
   the legacy gpfifo chain, which is dispatched *after* gsKit's queue.

   Why XYOFFSET_1: the blender overwrites XYOFFSET_1 on every scanline
   with (0x8000, 0x8000 - iLine*16). Its restore also goes through
   the gpfifo chain, so any gsKit prim queued before gpfifo dispatch
   draws with the blender's stale offset — shifting the sprite
   hundreds of pixels off-screen (the frozen-menu symptom). */
void GSK_ResetFrame(void);

/* Final game/background texture: exact fixed-point UV and integer vertical
   replication, independent of gsKit's generic sprite conversion. */
void GSK_DrawScreen(Uint32 tbp, Uint32 width, Uint32 psm, int linear,
                    Uint32 firstLine, Uint32 lines, Uint32 rgba);

/* Force a TEXFLUSH next time we draw a textured prim. Used by the
   SNES blender after it overwrites texture VRAM via raw DMA. */
void GSK_InvalidateTextureCache(void);

/* Returns the uncached (KSEG1) alias of a kernel-space pointer that
   currently points into cached physical RAM (KSEG0, <256MB). The alias
   is the same byte address with bit 29 set: the EE bus reads/writes
   bypass the data cache, so a peripheral DMA reading the same physical
   line sees stores immediately without a FlushCache.

   Used (or about to be used) by the SNES blender when it patches
   per-scanline parameters into a chain that the GIF DMA is about to
   read. The legacy gslist path achieves the same with
   GSListGetUncachedPtr; this helper is the gsKit-side equivalent that
   does not depend on a gslist context. Returns the input pointer
   unchanged (with an assert in CODE_DEBUG builds) if the address is
   already uncached or otherwise outside physical RAM.

   Fase 1B GS->gsKit migration. */
void *GSK_AsUncached(void *ptr);

#ifdef __cplusplus
}
#endif

#endif /* _GSKIT_BACKEND_H */
