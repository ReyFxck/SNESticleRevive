/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements snrom behavior for SNES cartridge loading and mapping.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "snrom.h"
#include "snsufami.h"
#include "dataio.h"
#include "sndbglog.h"

/* CRC32 of headerless ROM data; compatibility quirks require an exact match. */
static Uint32 _SNRomCRC32(const Uint8 *pData, Uint32 nBytes)
{
	Uint32 crc = 0xFFFFFFFFu;
	while (nBytes--)
	{
		crc ^= *pData++;
		for (Uint32 bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
	}
	return crc ^ 0xFFFFFFFFu;
}

/* Pontua um header LoROM candidato em 'base' (deslocamento do $FFC0 da
   metade). Usado para descobrir QUAL metade de uma ROM ExLoROM contem o
   header/vetores reais, para normalizar a ordem (igual ao scoring do
   snes9x, porem simplificado). */
static int _ExLoRomHeaderScore(const Uint8 *pRom, Uint32 base, Uint32 romBytes)
{
	if ((base + 0x40) > romBytes) return -1000;

	int score = 0;

	// reset vector ($FFFC) deve apontar para a area de ROM (>= $8000)
	Uint16 reset = (Uint16)(pRom[base + 0x3C] | (pRom[base + 0x3D] << 8));
	if (reset >= 0x8000) score += 8; else score -= 8;

	// checksum + complemento == 0xFFFF
	Uint16 cmp = (Uint16)(pRom[base + 0x1C] | (pRom[base + 0x1D] << 8));
	Uint16 chk = (Uint16)(pRom[base + 0x1E] | (pRom[base + 0x1F] << 8));
	if (chk != 0 && (Uint16)(chk + cmp) == 0xFFFF) score += 8;

	// titulo em ASCII imprimivel
	int printable = 0;
	for (int i = 0; i < 21; i++) {
		Uint8 c = pRom[base + i];
		if (c >= 0x20 && c < 0x7F) printable++;
	}
	if (printable >= 16) score += 4;

	return score;
}

struct SNRomCountryT
{
	const char *pName;
	SNRomVideoE eVideoType;
};

struct SNRomLicenseT
{
	Uint8	uCode;
	const char *pName;
};

static SNRomCountryT _SNRom_Country[]=
{
    { "Japan"                                   ,   SNROM_VIDEO_NTSC    },
    { "USA"                                     ,   SNROM_VIDEO_NTSC    },
    { "Australia, Europe, Oceania and Asia"     ,   SNROM_VIDEO_PAL     },
    { "Sweden"                                  ,   SNROM_VIDEO_PAL     },
    { "Finland"                                 ,   SNROM_VIDEO_PAL     },
    { "Denmark"                                 ,   SNROM_VIDEO_PAL     },
    { "France"                                  ,   SNROM_VIDEO_PAL     },
    { "Holland"                                 ,   SNROM_VIDEO_PAL     },
    { "Spain"                                   ,   SNROM_VIDEO_PAL     },
    { "Germany, Austria and Switzerland"        ,   SNROM_VIDEO_PAL     },
    { "Italy"                                   ,   SNROM_VIDEO_PAL     },
    { "Hong Kong and China"                     ,   SNROM_VIDEO_PAL     },
    { "Indonesia"                               ,   SNROM_VIDEO_PAL     },
    { "Korea"                                   ,   SNROM_VIDEO_NTSC    },
    { "Common"                                  ,   SNROM_VIDEO_NTSC    },
    { "Canada"                                  ,   SNROM_VIDEO_NTSC    },
    { "Brazil"                                  ,   SNROM_VIDEO_NTSC    },
    { "Australia"                               ,   SNROM_VIDEO_PAL     },
};

static SNRomLicenseT _SNRom_License[]=
{
    { 1   , "Nintendo"                                  },
    { 3   , "Imagineer-Zoom"                            },
    { 5   , "Zamuse"                                    },
    { 6   , "Falcom"                                    },
    { 8   , "Capcom"                                    },
    { 9   , "HOT-B"                                     },
    { 10  , "Jaleco"                                    },
    { 11  , "Coconuts"                                  },
    { 12  , "Rage Software"                             },
    { 14  , "Technos"                                   },
    { 15  , "Mebio Software"                            },
    { 18  , "Gremlin Graphics"                          },
    { 19  , "Electronic Arts"                           },
    { 21  , "COBRA Team"                                },
    { 22  , "Human/Field"                               },
    { 23  , "KOEI"                                      },
    { 24  , "Hudson Soft"                               },
    { 26  , "Yanoman"                                   },
    { 28  , "Tecmo"                                     },
    { 30  , "Open System"                               },
    { 31  , "Virgin Games"                              },
    { 32  , "KSS"                                       },
    { 33  , "Sunsoft"                                   },
    { 34  , "POW"                                       },
    { 35  , "Micro World"                               },
    { 38  , "Enix"                                      },
    { 39  , "Loriciel/Electro Brain"                    },
    { 40  , "Kemco"                                     },
    { 41  , "Seta Co.,Ltd."                             },
    { 45  , "Visit Co.,Ltd."                            },
    { 49  , "Carrozzeria"                               },
    { 50  , "Dynamic"                                   },
    { 51  , "Nintendo"                                  },
    { 52  , "Magifact"                                  },
    { 53  , "Hect"                                      },
    { 60  , "Empire Software"                           },
    { 61  , "Loriciel"                                  },
    { 64  , "Seika Corp."                               },
    { 65  , "UBI Soft"                                  },
    { 70  , "System 3"                                  },
    { 71  , "Spectrum Holobyte"                         },
    { 73  , "Irem"                                      },
    { 75  , "Raya Systems/Sculptured Software"          },
    { 76  , "Renovation Products"                       },
    { 77  , "Malibu Games/Black Pearl"                  },
    { 79  , "U.S. Gold"                                 },
    { 80  , "Absolute Entertainment"                    },
    { 81  , "Acclaim"                                   },
    { 82  , "Activision"                                },
    { 83  , "American Sammy"                            },
    { 84  , "GameTek"                                   },
    { 85  , "Hi Tech Expressions"                       },
    { 86  , "LJN Toys"                                  },
    { 90  , "Mindscape"                                 },
    { 93  , "Tradewest"                                 },
    { 95  , "American Softworks Corp."                  },
    { 96  , "Titus"                                     },
    { 97  , "Virgin Interactive Entertainment"          },
    { 98  , "Maxis"                                     },
    {103  , "Ocean"                                     },
    {105  , "Electronic Arts"                           },
    {107  , "Laser Beam"                                },
    {110  , "Elite"                                     },
    {111  , "Electro Brain"                             },
    {112  , "Infogrames"                                },
    {113  , "Interplay"                                 },
    {114  , "LucasArts"                                 },
    {115  , "Parker Brothers"                           },
    {117  , "STORM"                                     },
    {120  , "THQ Software"                              },
    {121  , "Accolade Inc."                             },
    {122  , "Triffix Entertainment"                     },
    {124  , "Microprose"                                },
    {127  , "Kemco"                                     },
    {128  , "Misawa"                                    },
    {129  , "Teichio"                                   },
    {130  , "Namco Ltd."                                },
    {131  , "Lozc"                                      },
    {132  , "Koei"                                      },
    {134  , "Tokuma Shoten Intermedia"                  },
    {136  , "DATAM-Polystar"                            },
    {139  , "Bullet-Proof Software"                     },
    {140  , "Vic Tokai"                                 },
    {142  , "Character Soft"                            },
    {143  , "I''Max"                                    },
    {144  , "Takara"                                    },
    {145  , "CHUN Soft"                                 },
    {146  , "Video System Co., Ltd."                    },
    {147  , "BEC"                                       },
    {149  , "Varie"                                     },
    {151  , "Kaneco"                                    },
    {153  , "Pack in Video"                             },
    {154  , "Nichibutsu"                                },
    {155  , "TECMO"                                     },
    {156  , "Imagineer Co."                             },
    {160  , "Telenet"                                   },
    {164  , "Konami"                                    },
    {165  , "K.Amusement Leasing Co."                   },
    {167  , "Takara"                                    },
    {169  , "Technos Jap."                              },
    {170  , "JVC"                                       },
    {172  , "Toei Animation"                            },
    {173  , "Toho"                                      },
    {175  , "Namco Ltd."                                },
    {177  , "ASCII Co. Activison"                       },
    {178  , "BanDai America"                            },
    {180  , "Enix"                                      },
    {182  , "Halken"                                    },
    {186  , "Culture Brain"                             },
    {187  , "Sunsoft"                                   },
    {188  , "Toshiba EMI"                               },
    {189  , "Sony Imagesoft"                            },
    {191  , "Sammy"                                     },
    {192  , "Taito"                                     },
    {194  , "Kemco"                                     },
    {195  , "Square"                                    },
    {196  , "Tokuma Soft"                               },
    {197  , "Data East"                                 },
    {198  , "Tonkin House"                              },
    {200  , "KOEI"                                      },
    {202  , "Konami USA"                                },
    {203  , "NTVIC"                                     },
    {205  , "Meldac"                                    },
    {206  , "Pony Canyon"                               },
    {207  , "Sotsu Agency/Sunrise"                      },
    {208  , "Disco/Taito"                               },
    {209  , "Sofel"                                     },
    {210  , "Quest Corp."                               },
    {211  , "Sigma"                                     },
    {214  , "Naxat"                                     },
    {216  , "Capcom Co., Ltd."                          },
    {217  , "Banpresto"                                 },
    {218  , "Tomy"                                      },
    {219  , "Acclaim"                                   },
    {221  , "NCS"                                       },
    {222  , "Human Entertainment"                       },
    {223  , "Altron"                                    },
    {224  , "Jaleco"                                    },
    {226  , "Yutaka"                                    },
    {228  , "T&ESoft"                                   },
    {229  , "EPOCH Co.,Ltd."                            },
    {231  , "Athena"                                    },
    {232  , "Asmik"                                     },
    {233  , "Natsume"                                   },
    {234  , "King Records"                              },
    {235  , "Atlus"                                     },
    {236  , "Sony Music Entertainment"                  },
    {238  , "IGS"                                       },
    {241  , "Motown Software"                           },
    {242  , "Left Field Entertainment"                  },
    {243  , "Beam Software"                             },
    {244  , "Tec Magik"                                 },
    {249  , "Cybersoft"                                 },
    {255  , "Hudson Soft"                               },
	{0  , NULL                               }
};

static SNRomCountryT *_SNRomGetCountry(Uint8 uCode)
{
    if (uCode < sizeof(_SNRom_Country) / sizeof(_SNRom_Country[0]))
    {
        return &_SNRom_Country[uCode];
    }
    else
    {
        // invalid country code
        return NULL;
    }
}

static SNRomLicenseT *_SNRomGetLicense(Uint8 uCode)
{
    SNRomLicenseT *pLicense = _SNRom_License;

    while (pLicense->pName)
    {
        if (pLicense->uCode == uCode)
        {
            // found license
            return pLicense;
        }

        pLicense++;
    }

    // invalid license
    return NULL;
}

SNRomHdrTypeE SnesRom::SNRomGetHdrType(SNRomHdrU *pRomHdr)
{
	// check SWC tag
	if (pRomHdr->SWC.Tag[0] == 0xAA && pRomHdr->SWC.Tag[1] == 0xBB && pRomHdr->SWC.Tag[2] == 0x04)
	{
		return SNROM_HDRTYPE_SWC;
	}

	// ???

	return SNROM_HDRTYPE_UNKNOWN;
}

static Bool _SNRomIsValidCartInfo(SNRomInfoT *pCartInfo)
{
	return pCartInfo && ((pCartInfo->InverseChecksum ^ pCartInfo->Checksum) == 0xFFFF);
}

/* Score a checksum-valid candidate before deciding whether the image needs
   copier Type-1 deinterleaving.  Checking the map byte alone is unsafe: an
   ordinary game can contain a coincidental checksum/complement pair at the
   other header address.  Pinocchio (USA), a clean 3 MiB HiROM, is one such
   case; the inherited checksum-only selection accepted that false LoROM
   candidate as Type-1 and scrambled the real header before the SNES reset.

   The reset-vector/opcode tests mirror the conservative parts of the header
   scoring used by current reference emulators.  A bad reset vector rejects
   the candidate for normal selection, while the legacy Type-1 fallback below
   remains available when neither physical location can be scored yet. */
static Int32 _SNRomHeaderScore(const Uint8 *pRom, Uint32 uRomBytes,
	Uint32 uHeaderOffset, Bool bLoHeader, Bool bRequireChecksum = TRUE)
{
	const SNRomInfoT *pCartInfo;
	Uint16 uReset;
	Uint32 uResetBase;
	Uint32 uOpcodeOffset;
	Uint8 uOpcode;
	Uint8 uMapLow;
	Int32 nPrintable = 0;
	Int32 nScore = 0;
	Int32 i;

	if (!pRom || uHeaderOffset + 0x40 > uRomBytes)
		return -1000;

	pCartInfo = (const SNRomInfoT *)(pRom + uHeaderOffset);
	const Bool bValidChecksum =
		_SNRomIsValidCartInfo((SNRomInfoT *)pCartInfo);
	if (bRequireChecksum && !bValidChecksum)
		return -1000;

	/* Zero/FFFF is technically complementary but is much weaker evidence
	   than the non-zero checksum pair found in commercial dumps. */
	if (bValidChecksum && pCartInfo->Checksum && pCartInfo->InverseChecksum)
		nScore += 8;
	else if (bValidChecksum)
		nScore += 1;

	uMapLow = pCartInfo->RomMakeup & 0x0F;
	if ((bLoHeader && (uMapLow == 0 || uMapLow == 2 || uMapLow == 3)) ||
	    (!bLoHeader && (uMapLow == 1 || uMapLow == 5 || uMapLow == 0xA)))
		nScore += 4;

	if (pCartInfo->RomType < 0x08) nScore++;
	if (pCartInfo->RomSize < 0x10) nScore++;
	if (pCartInfo->SRAMSize < 0x08) nScore++;
	if (pCartInfo->Country < 14) nScore++;

	for (i = 0; i < 21; i++)
	{
		Uint8 c = pCartInfo->Title[i];
		if (c >= 0x20 && c < 0x7F) nPrintable++;
	}
	if (nPrintable >= 16) nScore += 4;
	else if (nPrintable >= 8) nScore += 1;

	/* Patched/homebrew images need not update the checksum pair. Only the
	   last-resort pass accepts them, with independent structural evidence.
	   Never let random data at another header location trigger deinterleave. */
	if (!bValidChecksum &&
	    (((pCartInfo->RomMakeup & 0xF0) != 0x20 &&
	      (pCartInfo->RomMakeup & 0xF0) != 0x30) ||
	     (bLoHeader ? !(uMapLow == 0 || uMapLow == 2 || uMapLow == 3)
	                : !(uMapLow == 1 || uMapLow == 5 || uMapLow == 0xA)) ||
	     nPrintable < 16 || pCartInfo->RomSize >= 0x10 ||
	     pCartInfo->SRAMSize > 8 || pCartInfo->Country >= 14))
		return -1000;

	uReset = (Uint16)(pRom[uHeaderOffset + 0x3C] |
	                  (pRom[uHeaderOffset + 0x3D] << 8));
	if (uReset < 0x8000)
		return -1000;

	/* Header candidates live at $7FC0/$FFC0 and, for extended maps,
	   $407FC0/$40FFC0.  Subtracting the LoROM header position yields the
	   physical 32 KiB reset window base used by all four layouts. */
	uResetBase = uHeaderOffset - 0x7FC0u;
	uOpcodeOffset = uResetBase + (uReset & 0x7FFF);
	if (uOpcodeOffset >= uRomBytes)
		return -1000;

	uOpcode = pRom[uOpcodeOffset];
	switch (uOpcode)
	{
	/* CLC, SEI, JMP, JML, JSR, JSL, STZ */
	case 0x18: case 0x78: case 0x4C: case 0x5C:
	case 0x20: case 0x22: case 0x9C:
		nScore += 8;
		break;
	/* REP, SEP, LDA, LDX, LDY */
	case 0xC2: case 0xE2: case 0xA9: case 0xA2: case 0xA0:
		nScore += 4;
		break;
	/* BRK, erased ROM, unlikely CPY immediate */
	case 0x00: case 0xFF: case 0xCC:
		nScore -= 8;
		break;
	default:
		if (!bValidChecksum) return -1000;
		break;
	}
	if (!bValidChecksum && (uOpcode == 0x00 || uOpcode == 0xFF || uOpcode == 0xCC))
		return -1000;

	return nScore;
}

/* A type-1 interleaved image places a header which claims the opposite
   mapper at the otherwise valid header location.  The checksum guard keeps
   random ROM data from being mistaken for a header. */
static Bool _SNRomHeaderSaysType1(SNRomInfoT *pCartInfo, Bool bLoHeader)
{
	Uint8 uMapMode;
	Uint8 uLow;

	if (!_SNRomIsValidCartInfo(pCartInfo))
		return FALSE;

	uMapMode = pCartInfo->RomMakeup;
	if ((uMapMode & 0xF0) != 0x20 && (uMapMode & 0xF0) != 0x30)
		return FALSE;

	uLow = uMapMode & 0x0F;
	return bLoHeader ? (uLow == 1 || uLow == 5)
	                 : (uLow == 0 || uLow == 3);
}

/* Convert the common copier type-1 layout to linear 32 KiB blocks. */
static Bool _SNRomDeinterleaveType1(Uint8 *pRom, Uint32 uRomBytes)
{
	Uint8 Blocks[256];
	Uint8 *pTmp;
	Uint32 nBlocks;
	Uint32 i;

	if (!pRom || uRomBytes < 0x10000 || (uRomBytes & 0xFFFF))
		return FALSE;

	nBlocks = uRomBytes >> 16;
	if (nBlocks == 0 || nBlocks > 128)
		return FALSE;

	for (i = 0; i < nBlocks; i++)
	{
		Blocks[i * 2]     = (Uint8)(i + nBlocks);
		Blocks[i * 2 + 1] = (Uint8)i;
	}

	pTmp = (Uint8 *)malloc(0x8000);
	if (!pTmp)
		return FALSE;

	for (i = 0; i < nBlocks * 2; i++)
	{
		Uint32 j;
		for (j = i; j < nBlocks * 2; j++)
		{
			if (Blocks[j] == i)
			{
				Uint8 uBlock;
				memcpy(pTmp, pRom + Blocks[j] * 0x8000, 0x8000);
				memmove(pRom + Blocks[j] * 0x8000,
				        pRom + Blocks[i] * 0x8000, 0x8000);
				memcpy(pRom + Blocks[i] * 0x8000, pTmp, 0x8000);
				uBlock = Blocks[j];
				Blocks[j] = Blocks[i];
				Blocks[i] = uBlock;
				break;
			}
		}
	}

	free(pTmp);
	return TRUE;
}

/*
 * Convert the odd 64 KiB block ordering historically seen in some SuperFX
 * copier images ("interleaved type 2") back to linear ROM order.
 *
 * Modern Snes9x/snes9x2010 use the same low-nibble permutation:
 *   0,4,8,C,1,5,9,D,2,6,A,E,3,7,B,F
 * within each 1 MiB group.  Reimplement the permutation here rather than
 * copying another emulator's routine.
 *
 * Only power-of-two 1/2/4/8 MiB images are accepted.  Those are the layouts
 * for which the permutation is complete and bounds-safe; rejecting odd sizes
 * is preferable to damaging a legitimate dump.
 */
static Bool _SNRomDeinterleaveType2(Uint8 *pRom, Uint32 uRomBytes)
{
	Uint8 Blocks[128];
	Uint8 *pTmp;
	Uint32 nBlocks;
	Uint32 i;

	if (!pRom || uRomBytes < 0x100000u || uRomBytes > 0x800000u)
		return FALSE;
	if (uRomBytes & (uRomBytes - 1u))
		return FALSE;
	if (uRomBytes & 0xFFFFu)
		return FALSE;

	nBlocks = uRomBytes >> 16; /* 64 KiB blocks */
	if (nBlocks < 16 || nBlocks > 128)
		return FALSE;

	for (i = 0; i < nBlocks; i++)
	{
		Uint32 uPermuted =
			(i & ~0x0Fu) |
			((i & 0x03u) << 2) |
			((i & 0x0Cu) >> 2);
		if (uPermuted >= nBlocks)
			return FALSE;
		Blocks[i] = (Uint8)uPermuted;
	}

	pTmp = (Uint8 *)malloc(0x10000);
	if (!pTmp)
		return FALSE;

	for (i = 0; i < nBlocks; i++)
	{
		Uint32 j;
		for (j = i; j < nBlocks; j++)
		{
			if (Blocks[j] == i)
			{
				Uint8 uBlock;
				memcpy(pTmp, pRom + (Uint32)Blocks[j] * 0x10000u, 0x10000);
				memmove(pRom + (Uint32)Blocks[j] * 0x10000u,
				        pRom + (Uint32)Blocks[i] * 0x10000u, 0x10000);
				memcpy(pRom + (Uint32)Blocks[i] * 0x10000u, pTmp, 0x10000);
				uBlock = Blocks[j];
				Blocks[j] = Blocks[i];
				Blocks[i] = uBlock;
				break;
			}
		}
	}

	free(pTmp);
	return TRUE;
}

static Bool _SNRomForceType2 = FALSE;

void SnesRom::SetForceType2(Bool bEnable)
{
	_SNRomForceType2 = bEnable ? TRUE : FALSE;
}

Bool SnesRom::GetForceType2()
{
	return _SNRomForceType2;
}

SnesRom::SnesRom()
{
	m_bLoaded	= false;
	m_pRomMem	= NULL;
	m_pRomData	= NULL;
	m_pCartInfo = NULL;
	m_uRomBytes	= 0;
	m_Flags      = SNROM_FLAG_ROM;
	m_eMapping   = SNROM_MAPPING_LOROM;
	m_eVideoType = SNROM_VIDEO_NTSC;
	m_uROMSize   = 0;
	m_uSRAMSize  = 0;
	memset(m_Name, 0, sizeof(m_Name));
}

SnesRom::~SnesRom()
{
	Unload();
}

SNRomInfoT *SnesRom::GetCartInfo(Uint32 uOffset)
{
	if (m_pRomData)
	{
		// make sure offset doest go past end of rom data
		if ((uOffset + sizeof(SNRomInfoT)) <= m_uRomBytes)
		{
			// return cartinfo at offset
			return (SNRomInfoT *)(m_pRomData + uOffset);
		}
	}
	return NULL;
}

void SnesRom::SetCartInfo(SNRomInfoT *pCartInfo)
{

	m_pCartInfo = pCartInfo;
	memset(m_Name, 0, sizeof(m_Name));
	/* Keep cartridge classification deterministic even for an unknown or
	   newly-added type.  Previously m_Flags retained uninitialised heap data
	   whenever RomType was not listed in the switch below.  SuperFX games
	   commonly use 14h/15h/1Ah, so the same ROM could accidentally enable the
	   GSU on a PC build and leave it disabled on a real PS2. */
	m_Flags = SNROM_FLAG_ROM;
	if (pCartInfo)
	{
		Int32 iTitle;
		Int32 nTitle = 21;
		SNRomLicenseT* pLicense __attribute__((unused));
		SNRomCountryT* pCountry;

		/* The cartridge title is a fixed 21-byte field, not a C string.
		   Copy it into the owned, terminated buffer used by the UI and logs;
		   replace control/high bytes which the PS2 font cannot render and
		   remove padding spaces from the right. */
		for (iTitle = 0; iTitle < 21; iTitle++)
		{
			Uint8 c = pCartInfo->Title[iTitle];
			m_Name[iTitle] = (c >= 0x20 && c <= 0x7E) ? c : '?';
		}
		while (nTitle > 0 && (m_Name[nTitle - 1] == ' ' ||
		                      m_Name[nTitle - 1] == '?'))
			m_Name[--nTitle] = 0;

		pCountry = _SNRomGetCountry(pCartInfo->Country);
		pLicense = _SNRomGetLicense(pCartInfo->License);

		m_eVideoType = pCountry ? pCountry->eVideoType : SNROM_VIDEO_NTSC;
		/* RomSize is an exponent and the historical display value is in
		   megabits.  Malformed/homebrew headers smaller than code 7 used to
		   shift by a negative amount here, which is undefined in C/C++ and
		   can behave differently between the host runner and R5900. */
		if (pCartInfo->RomSize >= 7 && pCartInfo->RomSize <= 38)
			m_uROMSize = (Uint32)1u << (pCartInfo->RomSize - 7);
		else
			m_uROMSize = 0;
		/* Header SRAMSize is an exponent. m_uSRAMSize is stored in
		   kilobits, so code N maps to 8 << N kbit.  The core already owns
		   a 256 KiB backing store, therefore codes 1..8 are representable. */
		if (pCartInfo->SRAMSize == 0)
			m_uSRAMSize = 0;
		else if (pCartInfo->SRAMSize <= 8)
			m_uSRAMSize = (Uint32)8 << pCartInfo->SRAMSize;
		else
			m_uSRAMSize = 0;
		/* 34h/35h overlap ordinary decimal type values, so SA-1 is selected
		   only when the cartridge map byte is the defining mode 23h. */
		if (pCartInfo->RomMakeup == 0x23 &&
		    (pCartInfo->RomType == 0x34 || pCartInfo->RomType == 0x35))
		{
			m_eMapping = SNROM_MAPPING_SA1;
			m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SA1 |
			          (pCartInfo->RomType == 0x35 ? SNROM_FLAG_SAVERAM : SNROM_FLAG_RAM);
		}
		else switch (pCartInfo->RomType)
		{
		case 0:
		case 53:
			m_Flags		 = SNROM_FLAG_ROM;
			break;
		case 1:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_RAM;
			break;
		case 2:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM;
			break;
		case 3:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_DSP1;
			break;
		case 4:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_RAM | SNROM_FLAG_DSP1;
			break;
		case 5:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_DSP1;
			break;
		/* SuperFX/GSU cartridge types.  The low nibble follows the normal
		   ROM/chip/RAM/battery convention; 1Ah is the additional type used by
		   a small group of commercial SuperFX cartridges. */
		case 0x13:
			m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SUPERFX;
			break;
		case 0x14:
		case 0x1A:
			m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_RAM | SNROM_FLAG_SUPERFX;
			break;
		case 0x15:
			m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_SUPERFX;
			break;
		case 227:
			m_Flags		 = SNROM_FLAG_ROM | SNROM_FLAG_RAM | SNROM_FLAG_GAMEBOY;
			break;
		case 0xF6:
			// SETA uPD96050 carts: 8 Mbit racing / 4 Mbit shogi.
			// Both have 4 KiB of battery-backed data RAM inside the chip.
			m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM |
			    (pCartInfo->RomSize == 0x09 ? SNROM_FLAG_ST011 : SNROM_FLAG_ST010);
			m_uSRAMSize = 32; // kilobits, irrespective of the header RAM field
			break;
		case 0xF5:
			// Extended chipset byte at FFBF distinguishes ST018 from SPC7110.
			if (((const Uint8 *)pCartInfo)[-1] == 0x02)
				m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_ST018;
            // SPC7110 program ROM occupies the first MiB, even on 5 MiB carts.
            if (m_Flags & SNROM_FLAG_ST018) break;
            [[fallthrough]];
        case 0xF9:
            if ((pCartInfo->RomMakeup & 0x0f) == 0x0a &&
                ((const Uint8 *)pCartInfo)[-1] == 0 &&
                (m_uRomBytes == 0x200000 || m_uRomBytes == 0x300000 || m_uRomBytes == 0x500000)) {
                m_eMapping = SNROM_MAPPING_HIROM;
                m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_SPC7110;
                if (pCartInfo->RomType == 0xf9) m_Flags |= SNROM_FLAG_SPC7110_RTC;
                m_uSRAMSize = 64;
            }
            break;
		}

		// O byte RomType nao distingue a variante do DSP (1/2/3/4): todos
		// os jogos de DSP reportam 0x03/0x04/0x05. Como cada variante so'
		// e' usada por pouquissimos jogos, detecta-se pelo titulo do
		// cabecalho e troca o flag de DSP-1 para a variante correta.
		//   - DSP-2: Dungeon Master (unico).
		//   - DSP-3: SD Gundam GX (unico, Japan).
		//   - DSP-4: Top Gear 3000 / The Planet's Champ TG3000 (unicos).
		if (m_Flags & SNROM_FLAG_DSP1)
		{
			char t[8];
			int k;
			for (k = 0; k < 7; k++)
			{
				char c = (char)pCartInfo->Title[k];
				if (c >= 'a' && c <= 'z') c -= 32;   // upper
				t[k] = c;
			}
			t[7] = 0;
			if (!strncmp(t, "DUNGEON", 7))
			{
				m_Flags &= ~SNROM_FLAG_DSP1;
				m_Flags |=  SNROM_FLAG_DSP2;
			}

			// Titulo completo (21 chars) em maiusculas para os demais
			// testes.  So' o ASCII a-z e' convertido; bytes altos (katakana
			// de meia-largura do cabecalho japones) ficam intactos.
			char ut[22];
			for (k = 0; k < 21; k++)
			{
				char c = (char)pCartInfo->Title[k];
				if (c >= 'a' && c <= 'z') c -= 32;
				ut[k] = c;
			}
			ut[21] = 0;

			// DSP-4: Top Gear 3000 (USA, "TOP GEAR 3000") e a versao
			// japonesa "The Planet's Champ TG3000" -- ambos carregam
			// "TG3000" no titulo.
			if (strstr(ut, "TOP GEAR 3000") || strstr(ut, "TG3000"))
			{
				m_Flags &= ~SNROM_FLAG_DSP1;
				m_Flags |=  SNROM_FLAG_DSP4;
			}
			// DSP-3: SD Gundam GX (Japan).  O titulo do cabecalho usa
			// katakana de meia-largura ("SD" + bytes >=0x80 + "GX").
			// Aceita tambem variantes/redumps em ASCII com "GUNDAM".
			// OBS: confirmar os bytes exatos do cabecalho com um dump real;
			// como estamos dentro do bloco de jogos-DSP, "SD"+katakana e'
			// um sinal seguro (nenhum outro jogo DSP comeca assim).
			else if (strstr(ut, "GUNDAM") ||
			         (ut[0] == 'S' && ut[1] == 'D' &&
			          (Uint8)pCartInfo->Title[2] >= 0x80))
			{
				m_Flags &= ~SNROM_FLAG_DSP1;
				m_Flags |=  SNROM_FLAG_DSP3;
			}
		}

		// OBC1 (Metal Combat: Falcon's Revenge): o cartucho reporta
		// RomType 0x13, que cairia no case de SuperFX. E' o unico jogo
		// OBC1 -> detecta pelo titulo e corrige o flag.
		{
			char t[13];
			int k;
			for (k = 0; k < 12; k++)
			{
				char c = (char)pCartInfo->Title[k];
				if (c >= 'a' && c <= 'z') c -= 32;
				t[k] = c;
			}
			t[12] = 0;
			if (!strncmp(t, "METAL COMBAT", 12))
			{
				m_Flags &= ~SNROM_FLAG_SUPERFX;
				m_Flags |=  SNROM_FLAG_OBC1;
			}
		}

		// CX4 (Mega Man X2/X3, Rockman X2/X3): o cartucho reporta RomType
		// 0xF3, que nao cai em nenhum case do switch acima (m_Flags ficaria
		// indefinido). E' detectado pelo titulo. Mega Man X1 e' "MEGAMAN X "
		// (com espaco), entao casar 10 chars de "MEGAMAN X2"/"X3" nao pega o X1.
		{
			char t[11];
			int k;
			for (k = 0; k < 10; k++)
			{
				char c = (char)pCartInfo->Title[k];
				if (c >= 'a' && c <= 'z') c -= 32;
				t[k] = c;
			}
			t[10] = 0;
			if (!strncmp(t, "MEGAMAN X2", 10) || !strncmp(t, "MEGAMAN X3", 10) ||
			    !strncmp(t, "ROCKMAN X2", 10) || !strncmp(t, "ROCKMAN X3", 10))
			{
				m_Flags = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_CX4;
			}
		}

		/* SuperFX stores the size of its Game Pak RAM in the extended
		   header byte at $7FBD when the new-license marker is present.
		   The ordinary SRAMSize field is commonly zero even though this RAM
		   is the framebuffer (Yoshi's Island is 05h = 32 KiB).  Older
		   headers have no extended value; those cartridges conventionally
		   contain 32 KiB, matching the hardware/reference-emulator fallback. */
		if (m_Flags & SNROM_FLAG_SUPERFX)
		{
			const Uint8 *pHeader = (const Uint8 *)pCartInfo;
			Uint8 uRamCode = (pCartInfo->License == 0x33) ? pHeader[-3] : 5;
			if (uRamCode == 0 || uRamCode > 7) uRamCode = 5;
			m_uSRAMSize = (Uint32)8 << uRamCode;  // kilobits
		}

		// S-DD1 (Star Ocean, Street Fighter Alpha 2 / Zero 2): detectado pelo
		// nibble alto do byte de tipo do cartucho (0x4x = coprocessador S-DD1;
		// 0x43 = sem save, 0x45 = com bateria). Isso e' confiavel mesmo quando
		// o titulo esta adulterado (ex.: watermark "Vimm's Lair: ..."). O
		// titulo serve so de reserva. makeup 0x32 = LoROM; o >4MB (Star Ocean,
		// 48Mbit) e' acessado pela troca de segmento do S-DD1, nao por ExLoROM.
		{
			Bool bSDD1 = ((pCartInfo->RomType & 0xF0) == 0x40);
			if (!bSDD1)
			{
				char t[22];
				int k;
				for (k = 0; k < 21; k++)
				{
					char c = (char)pCartInfo->Title[k];
					if (c >= 'a' && c <= 'z') c -= 32;
					t[k] = c;
				}
				t[21] = 0;
				if (!strncmp(t, "STAR OCEAN", 10) ||
				    !strncmp(t, "STREET FIGHTER ALPHA", 20) ||
				    !strncmp(t, "STREET FIGHTER ZERO", 19))
					bSDD1 = TRUE;
			}
			if (bSDD1)
			{
				m_eMapping = SNROM_MAPPING_LOROM;
				m_Flags    = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_SDD1;
			}
		}

		/* Wanderers from Ys uses the older NoMAD1 LoROM decode: cartridge SRAM
		   occupies the complete $70-$7D/$F0-$FF banks (with $7E-$7F still
		   overridden by WRAM). Current Snes9x still identifies this PCB by the
		   fixed internal title. */
		if (!strncmp((const char *)m_Name, "WANDERERS FROM YS", 17))
			m_Flags |= SNROM_FLAG_NOMAD1;

		/* Two LoROM titles use a 512-Kbit SRAM PCB with bank-wide windows in
		   $70-$73 instead of the standard LoROM SRAM decode. Current Snes9x
		   still selects this layout by internal title. */
		if (!strncmp((const char *)m_Name, "THOROUGHBRED BREEDER3", 21) ||
		    !strncmp((const char *)m_Name, "RPG-TCOOL 2", 11))
		{
			m_Flags |= SNROM_FLAG_SRAM128K_SPECIAL;
		}

		/* Two Nintendo BSC 24-Mbit LoROM boards use a non-standard 3 MiB
		   wiring where $80-$9F selects the third MiB while $A0-$BF mirrors
		   the second. This board layout is still handled explicitly by current
		   Snes9x; ordinary 24-Mbit carts must keep the generic LoROM map. */
		if (m_uRomBytes == 0x300000u &&
		    (!strncmp((const char *)m_Name, "SOUND NOVEL-TCOOL", 17) ||
		     !strncmp((const char *)m_Name, "DERBY STALLION 96", 17)))
		{
			m_Flags |= SNROM_FLAG_ROM24MBS;
		}

		// S-RTC (Daikaijuu Monogatari II): relogio de tempo real. Detectado
		// pelo nibble alto do tipo de cartucho (0x5x = S-RTC). E' um jogo
		// HiROM com bateria.
		if ((pCartInfo->RomType & 0xF0) == 0x50)
		{
			m_eMapping = SNROM_MAPPING_HIROM;
			m_Flags    = SNROM_FLAG_ROM | SNROM_FLAG_SAVERAM | SNROM_FLAG_SRTC;
		}

	} else
	{
		m_eVideoType = SNROM_VIDEO_NTSC;
		m_Flags		 = SNROM_FLAG_ROM;
		m_uROMSize   = 0;
		m_uSRAMSize  = 0;
	}
}

Uint32	SnesRom::GetNumRomRegions()
{
	return 1;
}

char *SnesRom::GetRomRegionName(Uint32 eRegion)
{
	switch (eRegion)
	{
		case 0:
			return (char *)"ROM";
		default:
			return NULL;
	}

}
Uint32 	SnesRom::GetRomRegionSize(Uint32 eRegion)
{
	switch (eRegion)
	{
		case 0:
			return m_uRomBytes;
		default:
			return 0;
	}
}

char   *SnesRom::GetRomTitle()
{
	return m_pCartInfo ? (char *)m_Name : NULL;
}

Emu::Rom::LoadErrorE SnesRom::LoadRom(CDataIO *pFileIO, Uint8 *pBuffer, Uint32 nBufferBytes)
{
	SNRomHdrU		RomHdr;
	SNRomHdrTypeE	eRomHdrType;
	size_t nBytesRead;
	Uint32 nFileBytes;
	Uint32 nHeaderBytes;
	Uint32 nRomBytes;

	// determine file size
	pFileIO->Seek(0, SEEK_END);
	nFileBytes= (Uint32)pFileIO->GetPos();
	pFileIO->Seek(0, SEEK_SET);
	if (nFileBytes <= 0)
	{
		return LOADERROR_BADHEADERSIZE;
	}

	// determine header size
	nHeaderBytes = (nFileBytes & 0x1FFF);
	nRomBytes    = nFileBytes - nHeaderBytes;

	// is header size valid?
	if (nHeaderBytes!=0 && nHeaderBytes!=sizeof(SNRomHdrU))
	{
		nHeaderBytes = 0;
	}

	m_eMapping = SNROM_MAPPING_LOROM;

	// does header exist?
	if (nHeaderBytes== sizeof(SNRomHdrU))
	{
		// header exists!

		// read rom header from file
		pFileIO->Read(&RomHdr, sizeof(RomHdr));

		// determine type of file (if possible)
		eRomHdrType = SNRomGetHdrType(&RomHdr);

		switch (eRomHdrType)
		{
		case SNROM_HDRTYPE_SWC:
			nRomBytes = RomHdr.SWC.uSize * 1024 * 1024 / 8 / 16;
			m_eMapping = (RomHdr.SWC.uImageInfo & 0x10)  ? SNROM_MAPPING_HIROM : SNROM_MAPPING_LOROM;
			break;
		default:
		case SNROM_HDRTYPE_UNKNOWN:
			m_eMapping = SNROM_MAPPING_LOROM;
			break;
		}
	}

	// set size of ROM
	m_uRomBytes = nRomBytes;
	if (m_uRomBytes == 0)
	{
		return LOADERROR_BADROMSIZE;
	}

	// try to get data pointer from file
	m_pRomMem = NULL;
	m_pRomData = pFileIO->ReadPtr(m_uRomBytes);

	if (m_pRomData == NULL)
	{
		if (pBuffer)
		{
			if (m_uRomBytes < nBufferBytes)
			{	// use provided buffer space
				m_pRomMem = NULL;
				m_pRomData = pBuffer;
			} else
			{
				// not enough buffer space provided
				return LOADERROR_OUTOFSPACE;
			}
		} else
		{

			// allocate memory for rom
			m_pRomMem =
			m_pRomData = (Uint8 *)malloc(m_uRomBytes);
			if (!m_pRomData)
			{
				return LOADERROR_OUTOFSPACE;
			}
		}

		// read rom data
		nBytesRead = pFileIO->Read(m_pRomData, m_uRomBytes);
		if (nBytesRead != m_uRomBytes)
		{
			Unload();
			return LOADERROR_READFILE;
		}
	}

    // Normalized Sufami images: mirrored BIOS in first MiB, slots A/B
    // in the following MiB windows. Accept historical 1.5/2/3 MiB dumps.
    if(SNSufami::Bios(m_pRomData,m_uRomBytes)){
        m_eMapping=SNROM_MAPPING_SUFAMI;
        m_Flags=SNROM_FLAG_ROM|SNROM_FLAG_SUFAMI;
        const unsigned a=GetSufamiROM(0), b=GetSufamiROM(1);
        if((m_uRomBytes>SNSufami::BiosBytes && !a && m_uRomBytes!=SNSufami::MiB)||
           (m_uRomBytes>2*SNSufami::MiB && !b)){
            Unload();return LOADERROR_BADROMSIZE;
        }
        const unsigned ram=GetSufamiRAM(0)+GetSufamiRAM(1);
        if(ram)m_Flags|=SNROM_FLAG_SAVERAM;
        m_uSRAMSize=ram/128;
        m_uROMSize=m_uRomBytes/0x20000;
        m_eVideoType=SNROM_VIDEO_NTSC;
        m_pCartInfo=GetCartInfo(0x7fc0);
        memset(m_Name,0,sizeof m_Name);
        if(a){
            for(unsigned i=0;i<14;++i){
                Uint8 c=m_pRomData[SNSufami::MiB+16+i];
                m_Name[i]=(c>=32&&c<127)?c:'?';
            }
        }else strcpy((char*)m_Name,"Sufami Turbo");
        m_bLoaded=true;return LOADERROR_NONE;
    }
    if(SNSufami::Mini(m_pRomData,m_uRomBytes)){
        // Raw mini-cartridge requires a BIOS; the PS2 loader assembles it.
        Unload();return LOADERROR_BADROMSIZE;
    }

	/* Type-2 is deliberately opt-in. Historical Snes9x documentation notes
	   that odd SuperFX Type-2 dumps are not safely distinguishable from a
	   normal image by header inspection alone. */
	if (_SNRomForceType2)
	{
		Bool bConverted = _SNRomDeinterleaveType2(m_pRomData, m_uRomBytes);
#if SNDBG_LOG
		DLog("[rom-map] forced type2=%d bytes=%u", bConverted ? 1 : 0,
		     (unsigned)m_uRomBytes);
#endif
	}

	SNRomInfoT *pCartInfo;
	SNRomInfoT *pCandidates[4];
	Int32 nScores[4];
	static const Uint32 uHeaderOffsets[4] = {
		0x007FC0u, 0x00FFC0u, 0x407FC0u, 0x40FFC0u
	};
	static const Bool bLoCandidate[4] = {
		TRUE, FALSE, TRUE, FALSE
	};
	static const SNRomMappingE eCandidateMap[4] = {
		SNROM_MAPPING_LOROM, SNROM_MAPPING_HIROM,
		SNROM_MAPPING_EXLOROM, SNROM_MAPPING_EXHIROM
	};
	Int32 iBest = -1;
	Int32 nBestScore = -1001;
	Int32 i;

	/* Evaluate all four physical header positions.  MesenCE uses the same
	   normal/extended LoROM+HiROM candidate model.  Later candidates win
	   equal scores so a >4 MiB image with duplicated legacy headers selects
	   the extended map rather than silently truncating its address space. */
	for (i = 0; i < 4; i++)
	{
		pCandidates[i] = GetCartInfo(uHeaderOffsets[i]);
		nScores[i] = _SNRomHeaderScore(m_pRomData, m_uRomBytes,
			uHeaderOffsets[i], bLoCandidate[i]);
		if (nScores[i] >= nBestScore)
		{
			nBestScore = nScores[i];
			iBest = i;
		}
	}

	/* Preserve copier Type-1 recovery for the normal header pair.  Extended
	   images are already linear cartridge data and must never be shuffled by
	   this legacy conversion. */
	if (nBestScore <= -1000)
	{
		if (_SNRomHeaderSaysType1(pCandidates[0], TRUE))
			iBest = 0;
		else if (_SNRomHeaderSaysType1(pCandidates[1], FALSE))
			iBest = 1;
		else
			iBest = -1;
	}

#if SNDBG_LOG
	DLog("[rom-map] raw lo/hi/exlo/exhi=%d/%d/%d/%d selected=%s type1=%d",
		(int)nScores[0], (int)nScores[1], (int)nScores[2], (int)nScores[3],
		iBest < 0 ? "none" :
		(iBest == 0 ? "Lo" : (iBest == 1 ? "Hi" : (iBest == 2 ? "ExLo" : "ExHi"))),
		(iBest == 0 || iBest == 1) &&
		_SNRomHeaderSaysType1(pCandidates[iBest], bLoCandidate[iBest]));
#endif

	if ((iBest == 0 || iBest == 1) &&
	    _SNRomHeaderSaysType1(pCandidates[iBest], bLoCandidate[iBest]))
	{
		if (_SNRomDeinterleaveType1(m_pRomData, m_uRomBytes))
		{
			iBest = -1;
			nBestScore = -1001;
			for (i = 0; i < 4; i++)
			{
				pCandidates[i] = GetCartInfo(uHeaderOffsets[i]);
				nScores[i] = _SNRomHeaderScore(m_pRomData, m_uRomBytes,
					uHeaderOffsets[i], bLoCandidate[i]);
				if (nScores[i] >= nBestScore)
				{
					nBestScore = nScores[i];
					iBest = i;
				}
			}
		}
	}

	if (iBest >= 0 && nScores[iBest] > -1000)
	{
		pCartInfo = pCandidates[iBest];
		m_eMapping = eCandidateMap[iBest];
	}
	else
	{
		/* Unusual homebrew/copier images can carry a checksum-valid header
		   with a reset prologue outside the scorer's conservative opcode set.
		   Keep the historical checksum fallback, now across all four maps. */
		pCartInfo = NULL;
		for (i = 0; i < 4; i++)
		{
			if (_SNRomIsValidCartInfo(pCandidates[i]))
			{
				pCartInfo = pCandidates[i];
				m_eMapping = eCandidateMap[i];
			}
		}
		if (!pCartInfo)
		{
			/* Preserve all checksum-valid and copier recovery decisions above.
			   Checksums are metadata, not a cartridge bus requirement: a linear
			   image with a coherent mapper/header/reset may still be runnable. */
			nBestScore = -1000;
			for (i = 0; i < 4; i++)
			{
				Int32 nScore = _SNRomHeaderScore(m_pRomData, m_uRomBytes,
					uHeaderOffsets[i], bLoCandidate[i], FALSE);
				if (nScore > -1000 && nScore >= nBestScore)
				{
					nBestScore = nScore;
					pCartInfo = pCandidates[i];
					m_eMapping = eCandidateMap[i];
				}
			}
		}
	}

    /* The preserved Batman prototype contains its metadata in the HiROM
       header area, but its reset vector and program actually use LoROM.
       Keep the valid metadata, change only the bus wiring, and do not
       deinterleave. This is a known exception documented by Snes9x.
       Restrict it to this 8-Mbit ROM-only layout with no valid Lo header. */
    if (m_uRomBytes == 0x100000u && m_eMapping == SNROM_MAPPING_HIROM &&
        pCartInfo == pCandidates[1] && pCartInfo &&
        pCartInfo->RomMakeup == 0x31 && pCartInfo->RomType == 0 &&
        nScores[0] <= -1000 &&
        !memcmp(pCartInfo->Title, "BATMAN--REVENGE JOKER", 21))
    {
        const Uint16 reset = (Uint16)(m_pRomData[0x7FFC] |
                                    (m_pRomData[0x7FFD] << 8));
        // Do not apply the exception to a broken/incomplete reset vector.
        if (reset >= 0x8000 && m_pRomData[reset & 0x7FFF] == 0x78)
            m_eMapping = SNROM_MAPPING_LOROM;
    }

	/* Map modes 25h/35h identify ExHiROM even when a legacy dump duplicates
	   its header in the ordinary HiROM position. */
	if (pCartInfo && m_eMapping == SNROM_MAPPING_HIROM &&
	    m_uRomBytes > 0x400000u &&
	    ((pCartInfo->RomMakeup & (Uint8)~0x10u) == 0x25u))
	{
		m_eMapping = SNROM_MAPPING_EXHIROM;
	}

#if SNDBG_LOG
	{
		const char *pMapper =
			m_eMapping == SNROM_MAPPING_LOROM ? "LoROM" :
			m_eMapping == SNROM_MAPPING_HIROM ? "HiROM" :
			m_eMapping == SNROM_MAPPING_EXLOROM ? "ExLoROM" :
			m_eMapping == SNROM_MAPPING_EXHIROM ? "ExHiROM" :
			m_eMapping == SNROM_MAPPING_SA1 ? "SA-1" : "unknown";
		DLog("[rom-map] final lo/hi/exlo/exhi=%d/%d/%d/%d mapper=%s title='%.21s'",
			(int)nScores[0], (int)nScores[1], (int)nScores[2], (int)nScores[3],
			pCartInfo ? pMapper : "none",
			pCartInfo ? (const char *)pCartInfo->Title : "");
	}
#endif

	SetCartInfo(pCartInfo);

	// ---- ExLoROM (Jumbo LoROM): LoROM maior que 4MB ----
	// Hacks grandes (ex.: SMW expandida pelo Lunar Magic) usam ExLoROM:
	// a metade de cima dos bancos ($80-$FF) deixa de ser espelho e passa a
	// conter dados extras, chegando a 8MB. Seguimos o snes9x
	// (Map_JumboLoROMMap): a ROM e' normalizada para que a metade que tem o
	// header/vetores fique em offset 0x400000 (mapeada em $00-$3F, de onde a
	// CPU le os vetores) e os outros 4MB em offset 0 ($80-$FF).
	// S-DD1 (Star Ocean tem 48Mbit): NAO e' ExLoROM. O >4MB e' acessado
	// pela troca de segmento de 1MB do S-DD1 na janela $C0-$FF, com a ROM
	// no formato linear original (sem rearranjo).
	if (m_eMapping == SNROM_MAPPING_LOROM && m_uRomBytes > 0x400000
	    && !(m_Flags & SNROM_FLAG_SDD1))
	{
		int score0  = _ExLoRomHeaderScore(m_pRomData, 0x007FC0, m_uRomBytes);
		int score4M = _ExLoRomHeaderScore(m_pRomData, 0x407FC0, m_uRomBytes);

		// header na frente do arquivo -> trocar as metades para coloca-lo
		// em 0x400000 (caso "SMALLFIRST" do snes9x).
		if (score0 > score4M)
		{
			Uint32 smallBytes = m_uRomBytes - 0x400000;
			Uint8 *pTmp = (Uint8 *)malloc(smallBytes);
			if (pTmp)
			{
				memcpy (pTmp, m_pRomData, smallBytes);                     // metade da frente (com header)
				memmove(m_pRomData, m_pRomData + smallBytes, 0x400000);    // 4MB de tras -> frente
				memcpy (m_pRomData + 0x400000, pTmp, smallBytes);          // header -> 0x400000
				free(pTmp);
			}
		}

		m_eMapping = SNROM_MAPPING_EXLOROM;
	}

	/* DSP revision quirks, restricted to exact normalized Pilotwings dumps.
	   Target-Y follows the real DSP microcode in all three revisions below.
	   USA/Japan shipped with the original DSP-1/1A op28 interpolation bug;
	   the preserved European board uses the corrected DSP-1B behavior.
	     266C44ED = Pilotwings (USA)
	     77871727 = Pilotwings (Japan)
	     DEF45776 = Pilotwings (Europe) */
	if ((m_Flags & SNROM_FLAG_DSP1) && m_pRomData && m_uRomBytes)
	{
		Uint32 crc = _SNRomCRC32(m_pRomData, m_uRomBytes);
		if (crc == 0x266C44EDu || crc == 0x77871727u ||
		    crc == 0xDEF45776u)
		{
			m_Flags |= SNROM_FLAG_DSP1_TARGET_Y_SUBTRACT;
			m_Flags |= SNROM_FLAG_PILOTWINGS_DYNAMIC_HVIRQ;
		}

		if (crc == 0x266C44EDu || crc == 0x77871727u)
			m_Flags |= SNROM_FLAG_DSP1_ORIGINAL_OP28;
	}

	m_bLoaded   = true;
	return LOADERROR_NONE;
}

void SnesRom::Unload()
{
	if (m_pRomMem)
	{
		free(m_pRomMem);
		m_pRomMem = NULL;
	}

	m_pCartInfo = NULL;
	m_pRomData = NULL;
	m_uRomBytes = 0;
	m_Flags = SNROM_FLAG_ROM;
	m_bLoaded   = false;
	memset(m_Name, 0, sizeof(m_Name));
}

Uint32 SnesRom::GetNumExts()
{
	/* The original iaddis SNESticle only registered .smc and .fig (the
	   two SNES ROM extensions that were common when it was written).
	   Modern dumps almost always come as .sfc (Super Famicom) and the
	   older Super Wild Card dumps use .swc; without these the browser
	   silently classifies those files as BROWSER_ENTRYTYPE_OTHER and
	   refuses to launch them. List all four flavours so the launcher
	   recognises the ROMs people actually have. */
	return 5;
}

char *SnesRom::GetExtName(Uint32 uExt)
{
	switch (uExt)
	{
		case 0:
			return (char *)"smc";
		case 1:
			return (char *)"sfc";
		case 2:
			return (char *)"swc";
		case 3:
			return (char *)"fig";
        case 4:return (char *)"st";
		default:
			return NULL;
	}
}

/* virtual */
char   *SnesRom::GetMapperName()
{
	if (!m_pCartInfo)
		return NULL;

	switch (m_eMapping)
	{
	case SNROM_MAPPING_LOROM:
		return (char *)"LoROM";
	case SNROM_MAPPING_HIROM:
		return (char *)"HiROM";
	case SNROM_MAPPING_EXLOROM:
		return (char *)"ExLoROM";
	case SNROM_MAPPING_EXHIROM:
		return (char *)"ExHiROM";
	case SNROM_MAPPING_SA1:
		return (char *)"SA-1";
    case SNROM_MAPPING_SUFAMI:return (char *)"Sufami Turbo";
	default:
		return NULL;
	}
}

Uint32 SnesRom::GetSufamiROM(unsigned slot) const {
    unsigned base=(slot+1)*SNSufami::MiB;
    return slot<2&&m_uRomBytes>base?SNSufami::RomBytes(m_pRomData+base,m_uRomBytes-base):0;
}
Uint32 SnesRom::GetSufamiRAM(unsigned slot) const {
    unsigned base=(slot+1)*SNSufami::MiB;
    return slot<2&&m_uRomBytes>base?SNSufami::RamBytes(m_pRomData+base,m_uRomBytes-base):0;
}
