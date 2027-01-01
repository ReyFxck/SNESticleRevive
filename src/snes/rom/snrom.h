/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snrom interface for SNES cartridge loading and mapping.
 */

#ifndef _SNROM_H
#define _SNROM_H

#include "emurom.h"

enum SNRomHdrTypeE
{
	SNROM_HDRTYPE_UNKNOWN,
	SNROM_HDRTYPE_SWC,
	SNROM_HDRTYPE_FIG,
	SNROM_HDRTYPE_GAMEDOCTOR,

	SNROM_HDRTYPE_NUM
};

enum SNRomVideoE
{
	SNROM_VIDEO_NTSC,
	SNROM_VIDEO_PAL,

	SNROM_VIDEO_NUM
};

enum SNRomMappingE
{
	SNROM_MAPPING_LOROM,
	SNROM_MAPPING_HIROM,
	SNROM_MAPPING_EXLOROM,	// extended LoROM / Jumbo LoROM
	SNROM_MAPPING_EXHIROM,	// extended HiROM (>4 MiB, map modes 25h/35h)
	SNROM_MAPPING_SA1, // SA-1 map mode 23h
    SNROM_MAPPING_SUFAMI,

	SNROM_MAPPING_NUM
};

#define SNROM_FLAG_ROM		0x01
#define SNROM_FLAG_RAM		0x02
#define SNROM_FLAG_SAVERAM	0x04
#define SNROM_FLAG_DSP1		0x08
#define SNROM_FLAG_SUPERFX	0x10
#define SNROM_FLAG_GAMEBOY	0x20
#define SNROM_FLAG_DSP2		0x40
#define SNROM_FLAG_OBC1		0x80
#define SNROM_FLAG_CX4		0x100
#define SNROM_FLAG_SDD1		0x200
#define SNROM_FLAG_SRTC		0x400
#define SNROM_FLAG_DSP3		0x800
#define SNROM_FLAG_DSP4		0x1000
#define SNROM_FLAG_DSP1_TARGET_Y_SUBTRACT 0x2000
#define SNROM_FLAG_DSP1_ORIGINAL_OP28      0x4000
#define SNROM_FLAG_PILOTWINGS_DYNAMIC_HVIRQ 0x8000
#define SNROM_FLAG_SA1                       0x10000
#define SNROM_FLAG_ROM24MBS                  0x20000
#define SNROM_FLAG_SRAM128K_SPECIAL          0x40000
#define SNROM_FLAG_NOMAD1                    0x80000
#define SNROM_FLAG_ST010                    0x100000
#define SNROM_FLAG_ST011                    0x200000
#define SNROM_FLAG_ST018                    0x400000
#define SNROM_FLAG_SPC7110                  0x800000
#define SNROM_FLAG_SPC7110_RTC             0x1000000
#define SNROM_FLAG_SUFAMI                 0x2000000

struct SNRomInfoT
{
	Uint8	Title[21];
	Uint8	RomMakeup;
	Uint8	RomType;
	Uint8	RomSize;
	Uint8	SRAMSize;
	Uint8	Country;
	Uint8	License;
	Uint8	GameVersion;
	Uint16	InverseChecksum;
	Uint16	Checksum;
};

struct SNRomHdrUnknownT
{
	Uint16	uSize;			// size in MegaBits * 16
};

struct SNRomHdrSWCT
{
	Uint16	uSize;			// size in MegaBits * 16
	Uint8	uImageInfo;		// image info flags
	Uint8	Reserved[5];
	Uint8	Tag[3];			// AA BB 04
};

struct SNRomHdrFIGT
{
	Uint16	uSize;			// size in MegaBits * 16
	Uint8	uMultiImage;	// 40=Multi 00=LastImage
	Uint8	uHiRom;			// 80=HiROM 00=LoROM
	Uint8	uSRAM0;			// FD=SRAM,DSP 47=DSP 77=-
	Uint8	uSRAM1;			// 82=SRAM,DSP 83=DSP 83=-
};

union SNRomHdrU
{
	Uint8				uData[512];
	SNRomHdrUnknownT	Unknown;
	SNRomHdrSWCT		SWC;
	SNRomHdrFIGT		FIG;
};

class SnesRom  : public Emu::Rom
{
private:
	Uint32	m_uRomBytes;		// size of rom in bytes
	Uint8	*m_pRomMem;
	Uint8	*m_pRomData;	// pointer to rom data
	SNRomInfoT *m_pCartInfo;

public:
	Uint8			m_Name[256];	// Name of ROM
	Uint32			m_Flags;
	SNRomMappingE	m_eMapping;		// mapping (lo,hi rom)
	SNRomVideoE		m_eVideoType;
	Uint32			m_uROMSize;		// nominal size from header (in megabits)
	Uint32			m_uSRAMSize;	// size of SRAM (in kilobits)

public:
	SnesRom();
	~SnesRom();

	//SNRomErrorE	LoadRom(Char *pFileName, Uint8 *pBuffer = NULL, Uint32 nBufferBytes = 0);
	LoadErrorE LoadRom(class CDataIO *pFileIO, Uint8 *pBuffer = NULL, Uint32 nBufferBytes = 0);
	void	Unload();
	Bool	IsLoaded() {return m_bLoaded;}

	Uint8	*GetData() {return m_pRomData;}
	Uint32	GetBytes() {return m_uRomBytes;}
	Uint32    GetSRAMBytes() {return m_uSRAMSize * 1024 / 8;}
    Uint32 GetSufamiROM(unsigned slot) const;
    Uint32 GetSufamiRAM(unsigned slot) const;

	SNRomInfoT *GetCartInfo(Uint32 uOffset);
	void SetCartInfo(SNRomInfoT *pCartInfo);

	static SNRomHdrTypeE SNRomGetHdrType(SNRomHdrU *pRomHdr);
	/* Type-2 cannot be identified reliably from the cartridge header because
	   its first 64 KiB (including $7FC0) may remain in place.  Expose an
	   explicit loader override, matching the safe behavior of reference
	   emulators instead of guessing and corrupting a clean dump. */
	static void SetForceType2(Bool bEnable);
	static Bool GetForceType2();

	virtual Uint32  GetNumExts();
	virtual Char    *GetExtName(Uint32 uExt);
	virtual Uint32	GetNumRomRegions();
	virtual Char   *GetRomRegionName(Uint32 uRegion);
	virtual Uint32 	GetRomRegionSize(Uint32 uRegion);
	virtual Char   *GetRomTitle();
	const char *GetRawRomTitle() const
	{
		return m_pCartInfo ? (const char *)m_pCartInfo->Title : nullptr;
	}
	virtual Char   *GetMapperName();
};

#endif
