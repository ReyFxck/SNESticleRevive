/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snppu interface for SNES picture processing.
 */

#ifndef _SNPPU_H
#define _SNPPU_H

#include "snesreg.h"
#include "snmask.h"
#include "snppurenderi.h"
#include "snqueue.h"
#include "sndbglog.h"

#define SNPPU_WRITEQUEUE (TRUE)

#define SNESPPU_VRAM_NUMWORDS	0x8000
#define SNESPPU_CGRAM_NUM			256
#define	SNESPPU_OBJ_NUM			128

/* $2133 SETINI screen-mode bits.  Names mirror the hardware behavior and
   are shared by the renderer and frame scheduler. */
#define SNESPPU_SETINI_INTERLACE       0x01u
#define SNESPPU_SETINI_OBJ_INTERLACE   0x02u
#define SNESPPU_SETINI_OVERSCAN        0x04u
#define SNESPPU_SETINI_PSEUDOHIR       0x08u
#define SNESPPU_SETINI_EXTBG           0x40u

#define SNESPPU_VISIBLE_LINES_NORMAL   224u
#define SNESPPU_VISIBLE_LINES_OVERSCAN 239u

enum SnesPPULayerE
{
	SNESPPU_LAYER_BG1 = 0,
	SNESPPU_LAYER_BG2 = 1,
	SNESPPU_LAYER_BG3 = 2,
	SNESPPU_LAYER_BG4 = 3,
	SNESPPU_LAYER_OBJ = 4,
	SNESPPU_LAYER_BACK = 5,

	SNESPPU_LAYER_NUM
};

#define SNESPPU_MASK_BG1            (1 << SNESPPU_LAYER_BG1)
#define SNESPPU_MASK_BG2            (1 << SNESPPU_LAYER_BG2)
#define SNESPPU_MASK_BG3            (1 << SNESPPU_LAYER_BG3)
#define SNESPPU_MASK_BG4            (1 << SNESPPU_LAYER_BG4)
#define SNESPPU_MASK_OBJ            (1 << SNESPPU_LAYER_OBJ)
#define SNESPPU_MASK_BACK           (1 << SNESPPU_LAYER_BACK)

typedef Uint16 SnesColor16T;

struct SnesPPUOBJT
{
	Uint8	uX;
	Uint8	uY;
	Uint8	uTile;
	Uint8	uAttrib;
};

struct SnesOAMT
{
	SnesPPUOBJT	Objs[SNESPPU_OBJ_NUM];
	Uint8		ObjEx[SNESPPU_OBJ_NUM / 4];
};

struct SnesPPUTile2T
{
	Uint8	uPlane01[8][2];
};

struct SnesPPUTile4T
{
	Uint8	uPlane01[8][2];
	Uint8	uPlane23[8][2];
};

struct SnesPPUTile8T
{
	Uint8	uPlane01[8][2];
	Uint8	uPlane23[8][2];
	Uint8	uPlane45[8][2];
	Uint8	uPlane67[8][2];
};

struct SnesPPUScreenT
{
	Uint16	uTile[32][32];
};

// ppu registers
struct SnesPPURegsT
{
	SnesReg8T   	        inidisp;
	SnesReg8T   	        obsel;
	SnesReg16T   	        oamaddr;
	SnesReg16T   	        oamaddrlatch;
	SnesReg16T   	        oampri;
	SnesReg8T   	        bgmode;
	SnesReg8T   	        mosaic;
	SnesReg8T   	        bg1sc;
	SnesReg8T   	        bg2sc;
	SnesReg8T   	        bg3sc;
	SnesReg8T   	        bg4sc;
	SnesReg8T   	        bg12nba;
	SnesReg8T   	        bg34nba;

	SnesReg8T		        bgofslo;
	SnesReg16T   	        bg1hofs;
	SnesReg16T   	        bg1vofs;
	SnesReg16T   	        bg2hofs;
	SnesReg16T   	        bg2vofs;
	SnesReg16T   	        bg3hofs;
	SnesReg16T   	        bg3vofs;
	SnesReg16T   	        bg4hofs;
	SnesReg16T   	        bg4vofs;

	SnesReg8T   	        vmain;
	SnesReg16T   	        vmaddr;
	SnesReg16T   	        vmreadlatch; // word-sized VRAM prefetch data
	Uint8			        vminc[2];

	SnesReg8T   	        m7sel;
	SnesReg16T   	        m7a;
	SnesReg16T   	        m7b;
	SnesReg16T   	        m7c;
	SnesReg16T   	        m7d;
	SnesReg16T   	        m7x;
	SnesReg16T   	        m7y;

	SnesReg8T   	        mpyl;
	SnesReg8T   	        mpym;
	SnesReg8T   	        mpyh;

	SnesReg16T   	        cgadd;

	SnesReg8T   	        w12sel;
	SnesReg8T   	        w34sel;
	SnesReg8T   	        wobjsel;
	SnesReg8T   	        wh0;
	SnesReg8T   	        wh1;
	SnesReg8T   	        wh2;
	SnesReg8T   	        wh3;
	SnesReg8T   	        wbglog;
	SnesReg8T   	        wobjlog;

	SnesReg8T   	        tm;
	SnesReg8T   	        ts;
	SnesReg8T   	        tmw;
	SnesReg8T   	        tsw;
	SnesReg8T   	        cgwsel;
	SnesReg8T   	        cgadsub;
	SnesColor16T   	        coldata;

	SnesReg8T   	        setini;

	SnesReg16FT		        ophct;
	SnesReg16FT		        opvct;
	SnesReg8T		        stat77;
	SnesReg8T		        stat78;

	/* Internal PPU write latches.  Keep these at the end so the offsets of
	   the long-standing public register image remain stable. */
	SnesReg8T              bghofslo;  // low 3 bits used only by BGxHOFS
	SnesReg8T              m7latch;   // shared by $210D/$210E and $211B-$2120
	SnesReg16T             m7hofs;
	SnesReg16T             m7vofs;
};

class SnesPPU
{
public:
	SnesPPU();

	void                    Reset();
	void                    SetVideoRegion(Bool bPAL);
	void                    BeginFrame();
	void                    EndFrame();
	void                    AdvanceField();
	void                    SetPPURender(ISnesPPURender *pPPURender)    {m_pRender=pPPURender;}

	const SnesPPURegsT *    GetRegs() const                             {return &m_Regs;}
	SnesOAMT *              GetOAM()                                    {return &m_OAM;}
	Uint16 *                GetVramPtr(Uint32 uVramAddr)                {return &m_VRAM[uVramAddr & 0x7FFF];}
	Bool                    IsForceBlank() const                        {return (m_Regs.inidisp & 0x80) != 0;}
	Bool                    InVBlank() const                            {return m_bVBlank;}
	Uint32                  GetIntensity()  const                       {return m_Regs.inidisp & 0xF;}
	Int32                   GetMode7MosaicLine(Int32 line) const
	{
		return (m_Regs.mosaic & 1) && m_uMosaicCounter ?
			line - ((Int32)(m_Regs.mosaic >> 4) + 1 - (Int32)m_uMosaicCounter) : line;
	}
	Uint32                  GetFrameVisibleLines() const                {return m_uFrameVisibleLines;}
	Bool                    IsFrameInterlace() const                    {return m_bFrameInterlace;}
	Bool                    GetField() const                             {return (m_Regs.stat78 & 0x80) != 0;}
	Bool                    IsPseudoHires() const                       {return (m_Regs.setini & SNESPPU_SETINI_PSEUDOHIR) != 0;}
	Bool                    IsObjInterlace() const                       {return (m_Regs.setini & SNESPPU_SETINI_OBJ_INTERLACE) != 0;}

	#if SNPPU_WRITEQUEUE
	_INLINE Bool            EnqueueWrite(Uint32 uLine, Uint32 uAddr, Uint8 uData,
	                                    Bool bCountFailure = TRUE)
	{
		Bool bQueued = m_Queue.Enqueue(uLine, uAddr, uData);
#if SNDBG_LOG
		if (bQueued)
			g_DbgPPUQueuedWrites++;
		else if (bCountFailure)
		{
			g_DbgPPUQueueFull++;
			SnesDbgRequestCapture(SNDBG_CAPTURE_PPU_QUEUE);
		}
#else
		(void)bCountFailure;
#endif
		return bQueued;
	}
    _INLINE Bool EnqueueWritePair(Uint32 line, Uint32 addr, Uint8 low, Uint8 high)
    {
        const Bool queued=m_Queue.EnqueuePair(line,addr,low,high);
#if SNDBG_LOG
        if (queued) g_DbgPPUQueuedWrites += 2;
#endif
        return queued;
    }

    _INLINE Bool EnqueueHDMAGroup(Uint32 line, Uint32 base,
                                const Uint8 *offsets, const Uint8 *data,
                                Uint32 count)
    {
        const Bool queued = m_Queue.EnqueueHDMAGroup(line, base, offsets, data, count);
#if SNDBG_LOG
        if (queued) g_DbgPPUQueuedWrites += count;
#endif
        return queued;
    }

	#endif
	/* Sync drains even same-line queued writes. Only skip empty work. */
	_INLINE Bool            NeedsSync(Uint32 uLine)
	{
		return HasPendingLines(uLine) || !m_Queue.IsEmpty();
	}
    _INLINE Bool HasPendingLines(Uint32 line) const
    {
        return !m_bVBlank && m_uLine <= line;
    }
    /* The caller has verified the canonical bus mapping and HBlank.
       Do not pass queued writes or render the current line early. */
    _INLINE void WriteCGADDAlreadySynced(Uint8 data)
    {
#if SNDBG_DEEP
        Write8(0x2121, data); // preserve per-port tracing
#else
        m_Regs.cgadd.w = (Uint16)data << 1;
#endif
    }
    _INLINE Bool TryWriteCGADDAfterSync(Uint32 line, Uint8 data)
    {
        if (NeedsSync(line)) return FALSE;
        WriteCGADDAlreadySynced(data);
        return TRUE;
    }
    // The first visible output pixel begins at H=22 (88 master clocks).
    // A CGRAM write before it must not render the current scanline first.
    static _INLINE Uint32 CGRAMSyncLine(Uint32 line, Uint32 clock)
    {
        return (line && clock < 88u) ? line - 1 : line;
    }
	void                    Sync(Uint32 uLine);

	void                    WriteCGDATA(Uint8 uData);
    // The HDMA caller has already established canonical HBlank access and
    // an empty/synchronized raster queue. Low bytes only latch; skip the
    // timed-port call/address decode until the high byte actually commits.
    _INLINE void WriteCGDATAAlreadySynced(Uint8 data)
    {
        if (m_Regs.cgadd.w & 1u) {
            WriteCGDATA(data);
            return;
        }
#if SNDBG_LOG
        ++g_DbgCGRAMWrites;
#endif
#if SNDBG_DEEP
        ++g_DbgPPURegWrites[0x22];
#endif
        m_CGRAMLatch = data;
        ++m_Regs.cgadd.w;
    }

#if SNPPU_WRITEQUEUE
    // CGADD and the first CGDATA byte only touch CPU-visible latch state.
    // They may pass pending *render lines*, but never older register writes.
    _INLINE Bool TryWriteCGADDLatch(Uint8 data)
    {
        if (!m_Queue.IsEmpty()) return FALSE;
        WriteCGADDAlreadySynced(data);
        return TRUE;
    }
    _INLINE Bool TryWriteCGDATALatch(Uint8 data)
    {
        if (!m_Queue.IsEmpty() || (m_Regs.cgadd.w & 1u)) return FALSE;
        WriteCGDATAAlreadySynced(data);
        return TRUE;
    }
    _INLINE Bool TryWriteCGDATAUnchanged(Uint8 data, Uint32 line, Uint32 clock)
    {
        if (!m_Queue.IsEmpty() || !(m_Regs.cgadd.w & 1u) ||
            !CanAccessCGRAM(line, clock)) return FALSE;
        const Uint16 color = (Uint16)m_CGRAMLatch | ((Uint16)(data & 0x7fu) << 8);
        if (m_CGRAM[(m_Regs.cgadd.w >> 1) & 255u] != color) return FALSE;
        WriteCGDATAAlreadySynced(data);
        return TRUE;
    }
#endif

	void                    WriteOAMDATA(Uint8 uData);
	void                    WriteOAMBlock(const Uint8 *pData, Int32 nBytes);
	void                    WriteVMDATAL(Uint8 uData);
	void                    WriteVMDATAH(Uint8 uData);
	void                    WriteVMDATALH(Uint8 uDataL, Uint8 uDataH);
	void                    WriteVMDATABlock(const Uint8 *pData, Int32 nBytes);
	void                    Write8(Uint32 uAddr, Uint8 uData);
	/* CPU/DMA timed B-bus accessors. These preserve port-address side effects
	   even when active display redirects or blocks the underlying memory. */
	void                    WriteCGRAMTimed(Uint8 uData, Uint32 uLine, Uint32 uHClock);
	void                    WriteTimed(Uint32 uAddr, Uint8 uData,
	                                   Uint32 uLine, Uint32 uHClock);
	Uint8                   ReadTimed(Uint32 uAddr, Uint8 uCpuOpenBus,
	                                  Bool bCounterLatchEnabled,
	                                  Uint32 uLine, Uint32 uHClock);
	Bool                    CanAccessVRAM(Uint32 uLine) const;
	Bool                    CanAccessCGRAM(Uint32 uLine, Uint32 uHClock) const;
	Bool                    IsActiveDisplay(Uint32 uLine) const;
	/* Read-side PPU bus state is independent from the CPU data bus.  The
	   caller supplies the current CPU open-bus value for write-only ports and
	   tells us whether the external H/V latch line ($4201.7) is high. */
	Uint8                   Read8(Uint32 uAddr, Uint8 uCpuOpenBus = 0,
	                             Bool bCounterLatchEnabled = TRUE);
	void                    LatchCounters(Uint16 uHCounter, Uint16 uVCounter);
	void                    SetOBJStatus(Bool bRangeOver, Bool bTimeOver)
	{
		if (bRangeOver) m_Regs.stat77 |= 0x40;
		if (bTimeOver)  m_Regs.stat77 |= 0x80;
	}
	Uint8                   ReadOAMDATA();
	Uint8                   ReadCGDATA();
	Uint8                   ReadVMDATAL();
	Uint8                   ReadVMDATAH();

	SnesColor16T            GetCG(Uint32 uEntry)  const                       {return m_CGRAM[uEntry];}
	SnesColor16T *          GetCGData()                                       {return m_CGRAM;}

	void                    SaveState(struct SNStatePPUT *pState);
	void                    RestoreState(struct SNStatePPUT *pState);

	static Char *           GetRegName(Uint32 uAddr);

private:
    friend class SnesDMAC;

    Uint32			        m_uLine;
    Uint8                   m_uMosaicCounter;
    Bool                    m_bVBlank;
    Uint32                  m_uFrameVisibleLines;
    Bool                    m_bFrameInterlace;

    SnesPPURegsT	        m_Regs;
    SnesColor16T	        m_CGRAM[SNESPPU_CGRAM_NUM] _ALIGN(16);			// 16-bit palette
    Uint16			        m_VRAM[SNESPPU_VRAM_NUMWORDS] _ALIGN(16);
    SnesOAMT		        m_OAM;
	Uint8                   m_OAMLatch;
	Uint8                   m_CGRAMLatch;
	/* 5C77 and 5C78 retain separate values on their read buses.  These are
	   transient electrical latches, not part of the long-standing save-state
	   image; restore reconstructs a deterministic idle value. */
	Uint8                   m_PPU1OpenBus;
	Uint8                   m_PPU2OpenBus;
	Bool                    m_bCountersLatched;

    ISnesPPURender *        m_pRender;

#if SNPPU_WRITEQUEUE
    SNPPUQueue			    m_Queue;	// raster write queue
#endif

    void                    UpdateMatMul();
	void                    UpdateOAMPriority();
	Uint16                  ResolveActiveOAMAddress(Uint32 uLine, Uint32 uHClock);
	void                    WriteVMDATALTimed(Uint8 uData, Bool bAllow);
	void                    WriteVMDATAHTimed(Uint8 uData, Bool bAllow);
	Uint8                   ReadVMDATALTimed(Bool bAllow);
	Uint8                   ReadVMDATAHTimed(Bool bAllow);
	void                    WriteCGDATATimed(Uint8 uData, Uint32 uAddress);
	Uint8                   ReadCGDATATimed(Uint32 uAddress);
	void                    WriteOAMDATATimed(Uint8 uData, Uint32 uAddress,
	                                         Bool bActive);
	Uint8                   ReadOAMDATATimed(Uint32 uAddress);
};

#endif
