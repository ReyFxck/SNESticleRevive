/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises rom test behavior in the romtest regression suite.
 */

#include <stdio.h>
#include <string.h>
#include <vector>

#include "types.h"
#include "dataio.h"
#include "snrom.h"

static int g_Failures = 0;

#define CHECK(condition, message) do { \
	if (!(condition)) { \
		fprintf(stderr, "FAIL: %s (%s:%d)\n", message, __FILE__, __LINE__); \
		g_Failures++; \
	} \
} while (0)

static void PutHeader(std::vector<Uint8> &rom, Uint32 headerOffset,
	const char *title, Uint8 mapMode, Uint16 checksum, Uint16 resetVector,
	Uint32 resetBase)
{
	SNRomInfoT *info = (SNRomInfoT *)&rom[headerOffset];
	memset(info, 0, sizeof(*info));
	memset(info->Title, ' ', sizeof(info->Title));
	if (title)
	{
		size_t length = strlen(title);
		if (length > sizeof(info->Title)) length = sizeof(info->Title);
		memcpy(info->Title, title, length);
	}
	info->RomMakeup = mapMode;
	info->RomType = 0x00;
	info->RomSize = 0x0C;
	info->SRAMSize = 0x00;
	info->Country = 0x01;
	info->License = 0x33;
	info->GameVersion = 0x00;
	info->Checksum = checksum;
	info->InverseChecksum = (Uint16)(checksum ^ 0xFFFF);

	rom[headerOffset + 0x3C] = (Uint8)resetVector;
	rom[headerOffset + 0x3D] = (Uint8)(resetVector >> 8);
	if (resetVector >= 0x8000)
		rom[resetBase + (resetVector & 0x7FFF)] = 0x78; // SEI
}

static void PutFalseOppositeHeader(std::vector<Uint8> &rom,
	Uint32 headerOffset, Uint8 mapMode)
{
	SNRomInfoT *info = (SNRomInfoT *)&rom[headerOffset];
	memset(info, 0, sizeof(*info));
	info->RomMakeup = mapMode;
	info->RomSize = 0xFF;
	info->SRAMSize = 0xFF;
	info->Country = 0xFF;
	info->Checksum = 0x0000;
	info->InverseChecksum = 0xFFFF;
	rom[headerOffset + 0x3C] = 0x00;
	rom[headerOffset + 0x3D] = 0x00;
}

static std::vector<Uint8> MakeType1Image(const std::vector<Uint8> &linear)
{
	const Uint32 blockBytes = 0x8000;
	const Uint32 halfBlockCount = (Uint32)linear.size() >> 16;
	const Uint32 blockCount = halfBlockCount * 2;
	std::vector<Uint8> interleaved(linear.size());

	CHECK(linear.size() >= 0x10000 && !(linear.size() & 0xFFFF),
		"imagem Type-1 de teste deve usar blocos completos de 64 KiB");
	for (Uint32 outputBlock = 0; outputBlock < blockCount; outputBlock++)
	{
		Uint32 inputBlock = (outputBlock & 1)
			? (outputBlock >> 1)
			: (halfBlockCount + (outputBlock >> 1));
		memcpy(&interleaved[inputBlock * blockBytes],
		       &linear[outputBlock * blockBytes], blockBytes);
	}
	return interleaved;
}

static std::vector<Uint8> MakeType2Image(const std::vector<Uint8> &linear)
{
	const Uint32 blockBytes = 0x10000;
	const Uint32 blockCount = (Uint32)linear.size() / blockBytes;
	std::vector<Uint8> interleaved(linear.size());

	CHECK(linear.size() >= 0x100000 && !(linear.size() & (blockBytes - 1)),
		"imagem Type-2 de teste deve usar blocos completos de 64 KiB");

	for (Uint32 inputBlock = 0; inputBlock < blockCount; inputBlock++)
	{
		Uint32 linearBlock =
			(inputBlock & ~0x0Fu) |
			((inputBlock & 0x03u) << 2) |
			((inputBlock & 0x0Cu) >> 2);
		CHECK(linearBlock < blockCount,
			"permutacao Type-2 deve ficar dentro da imagem");
		if (linearBlock < blockCount)
			memcpy(&interleaved[inputBlock * blockBytes],
			       &linear[linearBlock * blockBytes], blockBytes);
	}
	return interleaved;
}

static void TestCleanLoRom(void)
{
	std::vector<Uint8> rom(0x100000, 0xFF);
	PutHeader(rom, 0x7FC0, "TEST LOROM", 0x20, 0x1234, 0x8000, 0x0000);

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"LoROM limpa deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_LOROM,
		"LoROM limpa deve selecionar LoROM");
	CHECK(snesRom.GetRomTitle() && !strcmp(snesRom.GetRomTitle(), "TEST LOROM"),
		"LoROM limpa deve preservar o titulo");
}

static void TestCleanHiRom(void)
{
	std::vector<Uint8> rom(0x300000, 0xFF);
	PutHeader(rom, 0xFFC0, "TEST HIROM", 0x31, 0x5258, 0x8000, 0x8000);

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"HiROM limpa deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_HIROM,
		"HiROM limpa deve selecionar HiROM");
	CHECK(snesRom.GetRomTitle() && !strcmp(snesRom.GetRomTitle(), "TEST HIROM"),
		"HiROM limpa deve preservar o titulo");
}

static void TestCleanExLoRom(void)
{
	std::vector<Uint8> rom(0x600000, 0xFF);
	PutHeader(rom, 0x407FC0, "TEST EXLOROM", 0x32, 0x4567,
		0x8000, 0x400000);
	((SNRomInfoT *)&rom[0x407FC0])->RomSize = 0x0D;

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"ExLoROM limpa deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_EXLOROM,
		"header em 0x407FC0 deve selecionar ExLoROM");
	CHECK(snesRom.GetMapperName() && !strcmp(snesRom.GetMapperName(), "ExLoROM"),
		"diagnostico deve identificar ExLoROM");
}

static void TestCleanExHiRom(void)
{
	std::vector<Uint8> rom(0x600000, 0xFF);

	/* Muitos dumps/compilacoes grandes conservam uma copia plausivel do
	   header em $00FFC0. O candidato estendido precisa vencer o empate para
	   que os bytes acima de 4 MiB continuem enderecaveis. */
	PutHeader(rom, 0x00FFC0, "LEGACY HI MIRROR", 0x35, 0x5678,
		0x8000, 0x008000);
	PutHeader(rom, 0x40FFC0, "TEST EXHIROM", 0x35, 0x6789,
		0x8000, 0x408000);
	((SNRomInfoT *)&rom[0x40FFC0])->RomSize = 0x0D;

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"ExHiROM limpa deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_EXHIROM,
		"header em 0x40FFC0 deve selecionar ExHiROM");
	CHECK(snesRom.GetRomTitle() && !strcmp(snesRom.GetRomTitle(), "TEST EXHIROM"),
		"ExHiROM deve usar o header estendido");
	CHECK(snesRom.GetMapperName() && !strcmp(snesRom.GetMapperName(), "ExHiROM"),
		"diagnostico deve identificar ExHiROM");
}

static void TestSramExponent(void)
{
	std::vector<Uint8> rom(0x100000, 0xFF);
	PutHeader(rom, 0x7FC0, "SRAM EXP TEST", 0x20, 0x789A,
		0x8000, 0x0000);
	((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 8;

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"fixture SRAM deve carregar");
	CHECK(snesRom.GetSRAMBytes() == 256u * 1024u,
		"SRAM code 8 deve representar 256 KiB");
}

static void TestSmallRomSizeExponent(void)
{
	std::vector<Uint8> rom(0x8000, 0xFF);
	PutHeader(rom, 0x7FC0, "SMALL HOMEBREW", 0x20, 0x2468,
		0x8000, 0x0000);
	((SNRomInfoT *)&rom[0x7FC0])->RomSize = 5;

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"32 KiB homebrew ROM must load");
	CHECK(snesRom.m_uROMSize == 0,
		"small ROM exponent must not perform a negative shift");
}

static void TestSA1HeaderDetection(void)
{
	for (int battery = 0; battery < 2; battery++)
	{
		std::vector<Uint8> rom(0x200000, 0xFF);
		PutHeader(rom, 0x7FC0, battery ? "SA1 TYPE35" : "SA1 TYPE34",
		          0x23, 0x4567, 0x8000, 0x0000);
		SNRomInfoT *info = (SNRomInfoT *)&rom[0x7FC0];
		info->RomType = battery ? 0x35 : 0x34;
		info->SRAMSize = 0x05;

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		      "SA-1 fixture must load");
		CHECK(snesRom.m_eMapping == SNROM_MAPPING_SA1,
		      "23h/34h-35h header must select SA-1 mapping");
		CHECK((snesRom.m_Flags & SNROM_FLAG_SA1) != 0,
		      "SA-1 cartridge flag must be set");
		CHECK(snesRom.GetSRAMBytes() == 32768,
		      "SA-1 SRAM code 5 must expose 32 KiB");
		CHECK(snesRom.GetMapperName() && !strcmp(snesRom.GetMapperName(), "SA-1"),
		      "mapper diagnostic must identify SA-1");
		if (battery)
			CHECK((snesRom.m_Flags & SNROM_FLAG_SAVERAM) != 0,
			      "type 35h must use battery-backed BW-RAM");
		else
			CHECK((snesRom.m_Flags & SNROM_FLAG_RAM) != 0,
			      "type 34h must use volatile BW-RAM");
	}
}

static void TestVideoRegionHeaderCodes(void)
{
	struct RegionCaseT {
		Uint8 country;
		SNRomVideoE expected;
		const char *name;
	};
	static const RegionCaseT cases[] = {
		{ 0x02, SNROM_VIDEO_PAL,  "Europe must select PAL" },
		{ 0x11, SNROM_VIDEO_PAL,  "Australia must select PAL" },
		{ 0x0D, SNROM_VIDEO_NTSC, "Korea must select NTSC" },
		{ 0x10, SNROM_VIDEO_NTSC, "Brazil PAL-M must keep 60 Hz timing" },
	};

	for (Uint32 i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		std::vector<Uint8> rom(0x100000, 0xFF);
		PutHeader(rom, 0x7FC0, "REGION TEST", 0x20, 0x2345,
			0x8000, 0x0000);
		((SNRomInfoT *)&rom[0x7FC0])->Country = cases[i].country;

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"region fixture must load");
		CHECK(snesRom.m_eVideoType == cases[i].expected, cases[i].name);
	}
}

// Synthetic metadata and reset markers only; no game bytes in this fixture.
static void TestBatmanPrototypeMap()
{
    for (int kind=0; kind<4; ++kind) {
        std::vector<Uint8> rom(0x100000, 0);
        PutHeader(rom, 0xFFC0, kind==3 ? "OTHER HIROM" : "BATMAN--REVENGE JOKER",
                  0x31, 0x1234, 0x8011, 0x8000);
        rom[0x7FFC]=0; rom[0x7FFD]=0x80;
        rom[0]=kind==1 ? 0xFF : 0x78;
        if (kind==2) PutHeader(rom,0x7FC0,"VALID LOROM",0x20,0xabcd,0x8000,0);
        CMemFileIO io; SnesRom actual;
        io.Open(rom.data(),(Uint32)rom.size());
        CHECK(actual.LoadRom(&io)==Emu::Rom::LOADERROR_NONE, "prototype fixture loads");
        CHECK(actual.m_eMapping==(kind==0 ? SNROM_MAPPING_LOROM : SNROM_MAPPING_HIROM),
              "prototype exception must not change normal HiROM or invalid reset");
        if (kind==0) {
            CHECK(!strcmp(actual.GetRomTitle(),"BATMAN--REVENGE JOKER"), "retain prototype metadata");
            CHECK(actual.GetData()[0]==0x78, "do not deinterleave prototype");
        }
    }
}

static void TestPinocchioFalseType1Regression(void)
{
	std::vector<Uint8> rom(0x300000, 0xFF);

	/* Reproduz a falha do dump limpo de Pinocchio (USA): um padrao no ponto
	   LoROM parece um header com checksum complementar e diz HiROM. O loader
	   antigo aceitava esse falso sinal antes de avaliar o header HiROM real e
	   embaralhava os 3 MiB como uma imagem copier Type-1. */
	PutFalseOppositeHeader(rom, 0x7FC0, 0x31);
	PutHeader(rom, 0xFFC0, "Pinocchio", 0x31, 0x5258, 0x8000, 0x8000);

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"Pinocchio deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_HIROM,
		"Pinocchio deve continuar HiROM, sem falso deinterleave");
	CHECK(snesRom.GetRomTitle() && !strcmp(snesRom.GetRomTitle(), "Pinocchio"),
		"Pinocchio deve manter o header verdadeiro");
	CHECK(snesRom.GetMapperName() && !strcmp(snesRom.GetMapperName(), "HiROM"),
		"diagnostico deve identificar HiROM");
}

static void TestStaleChecksumHeaders(void)
{
	static const Uint32 offsets[] = { 0x7FC0, 0xFFC0, 0x407FC0, 0x40FFC0 };
	static const Uint8 modes[] = { 0x20, 0x31, 0x20, 0x35 };
	static const SNRomMappingE maps[] = {
		SNROM_MAPPING_LOROM, SNROM_MAPPING_HIROM,
		SNROM_MAPPING_EXLOROM, SNROM_MAPPING_EXHIROM
	};
	for (Uint32 i = 0; i < 4; i++)
	{
		std::vector<Uint8> rom(i < 2 ? 0x100000 : 0x600000, 0xFF);
		PutHeader(rom, offsets[i], "PATCHED HEADER", modes[i], 0x1234,
			0x8000, offsets[i] - 0x7FC0);
		SNRomInfoT *info = (SNRomInfoT *)&rom[offsets[i]];
		info->Checksum = 0xFFFF; // stale pair, independent of ROM identity
		info->RomType = 2;
		info->SRAMSize = 3;
		if (i == 3)
			memcpy(&rom[0xFFC0], info, 0x40); // duplicated legacy header

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"stale-checksum image must load");
		CHECK(snesRom.m_eMapping == maps[i],
			"structural fallback must select the physical mapper");
		CHECK(snesRom.GetRomTitle() &&
			!strcmp(snesRom.GetRomTitle(), "PATCHED HEADER"),
			"structural fallback must preserve header metadata");
		CHECK(snesRom.GetSRAMBytes() == 8192,
			"stale checksum must not discard SRAM metadata");
		CHECK(!memcmp(snesRom.GetData(), &rom[0], rom.size()),
			"structural fallback must leave linear payload unchanged");
	}

	/* A valid header retains precedence even over a plausible opposite
	   candidate. Bad reset vectors must never qualify without a checksum. */
	for (Uint32 valid = 0; valid < 2; valid++)
	{
		std::vector<Uint8> rom(0x100000, 0xFF);
		PutHeader(rom, 0xFFC0, "UNTRUSTED HEADER", 0x31, 0x1234,
			valid ? 0x8000 : 0x0000, 0x8000);
		((SNRomInfoT *)&rom[0xFFC0])->Checksum = 0xFFFF;
		if (valid)
			PutHeader(rom, 0x7FC0, "VALID HEADER", 0x20, 0x5678,
				0x8000, 0);
		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"header precedence fixture must load");
		CHECK(valid ? (snesRom.GetRomTitle() &&
			!strcmp(snesRom.GetRomTitle(), "VALID HEADER"))
			: snesRom.GetRomTitle() == NULL,
			"fallback must preserve valid precedence and reject bad reset");
		CHECK(!memcmp(snesRom.GetData(), &rom[0], rom.size()),
			"untrusted opposite candidate must not shuffle ROM blocks");
	}
}

static void TestRealType1StillWorks(void)
{
	std::vector<Uint8> linear(0x100000, 0xFF);
	PutHeader(linear, 0xFFC0, "TYPE1 HIROM", 0x31, 0x3456,
		0x8000, 0x8000);
	std::vector<Uint8> interleaved = MakeType1Image(linear);

	/* Numa HiROM Type-1, o bloco que continha $FFC0 aparece fisicamente em
	   $7FC0 e ainda declara HiROM: este e' o sinal verdadeiro que precisa
	   continuar acionando a conversao. */
	CHECK(interleaved[0x7FD5] == 0x31,
		"fixture Type-1 deve expor header HiROM no ponto LoROM");

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&interleaved[0], (Uint32)interleaved.size());
	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"HiROM Type-1 deve carregar");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_HIROM,
		"HiROM Type-1 deve voltar ao mapper HiROM");
	CHECK(snesRom.GetRomTitle() && !strcmp(snesRom.GetRomTitle(), "TYPE1 HIROM"),
		"HiROM Type-1 deve preservar o header depois da conversao");
	CHECK(!memcmp(snesRom.GetData(), &linear[0], linear.size()),
		"conversao Type-1 deve restaurar todos os blocos da ROM");
}

static void Test24MbitBoardDetection(void)
{
	static const char *titles[] = {
		"SOUND NOVEL-TCOOL",
		"DERBY STALLION 96"
	};

	for (Uint32 i = 0; i < sizeof(titles) / sizeof(titles[0]); i++)
	{
		std::vector<Uint8> rom(0x300000, 0xFF);
		PutHeader(rom, 0x7FC0, titles[i], 0x20, (Uint16)(0x4100 + i),
			0x8000, 0x0000);

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"24-Mbit board fixture must load");
		CHECK((snesRom.m_Flags & SNROM_FLAG_ROM24MBS) != 0,
			"known BSC 24-Mbit title must select special board map");
	}

	/* Size is part of the board identity. A hack retaining the same title but
	   expanded to 4 MiB must fall back to ordinary mapping rather than expose
	   the 3 MiB PCB geometry. */
	{
		std::vector<Uint8> rom(0x400000, 0xFF);
		PutHeader(rom, 0x7FC0, "SOUND NOVEL-TCOOL", 0x20, 0x5111,
			0x8000, 0x0000);
		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"expanded-title fixture must load");
		CHECK((snesRom.m_Flags & SNROM_FLAG_ROM24MBS) == 0,
			"expanded ROM must not force 24-Mbit PCB map");
	}
}

static void Test128KSramBoardDetection(void)
{
	static const char *titles[] = {
		"THOROUGHBRED BREEDER3",
		"RPG-TCOOL 2"
	};

	for (Uint32 i = 0; i < sizeof(titles) / sizeof(titles[0]); i++)
	{
		std::vector<Uint8> rom(0x400000, 0xFF);
		PutHeader(rom, 0x7FC0, titles[i], 0x20, (Uint16)(0x6200 + i),
			0x8000, 0x0000);
		((SNRomInfoT *)&rom[0x7FC0])->RomSize = 0x0C;
		((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 7; /* 128 KiB */

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"128-KiB SRAM board fixture must load");
		CHECK((snesRom.m_Flags & SNROM_FLAG_SRAM128K_SPECIAL) != 0,
			"known 128-KiB SRAM title must select special board map");
		CHECK(snesRom.GetSRAMBytes() == 128u * 1024u,
			"special SRAM board must keep 128 KiB physical save size");
	}

	{
		std::vector<Uint8> rom(0x400000, 0xFF);
		PutHeader(rom, 0x7FC0, "ORDINARY 128K SRAM", 0x20, 0x6333,
			0x8000, 0x0000);
		((SNRomInfoT *)&rom[0x7FC0])->RomSize = 0x0C;
		((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 7;

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"ordinary 128-KiB SRAM fixture must load");
		CHECK((snesRom.m_Flags & SNROM_FLAG_SRAM128K_SPECIAL) == 0,
			"SRAM size alone must not select the rare board map");
	}
}

static void TestDezaemonUsesStandardLoRom(void)
{
	std::vector<Uint8> rom(0x200000, 0xFF);
	PutHeader(rom, 0x7FC0, "DEZAEMON  ", 0x20, 0x6D00,
		0x8000, 0x0000);
	((SNRomInfoT *)&rom[0x7FC0])->RomSize = 0x0B;
	((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 7; /* 128 KiB */

	CMemFileIO io;
	SnesRom snesRom;
	io.Open(&rom[0], (Uint32)rom.size());

	CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
		"Dezaemon fixture must load");
	CHECK(snesRom.m_eMapping == SNROM_MAPPING_LOROM,
		"Dezaemon must use standard LoROM");
	CHECK((snesRom.m_Flags & SNROM_FLAG_SRAM128K_SPECIAL) == 0,
		"Dezaemon must not revive the obsolete special SRAM mapper");
	CHECK(snesRom.GetSRAMBytes() == 128u * 1024u,
		"Dezaemon must keep 128 KiB physical SRAM");
}

static void TestNoMAD1BoardDetection(void)
{
	{
		std::vector<Uint8> rom(0x200000, 0xFF);
		PutHeader(rom, 0x7FC0, "WANDERERS FROM YS", 0x20, 0x7953,
			0x8000, 0x0000);
		((SNRomInfoT *)&rom[0x7FC0])->RomSize = 0x0B;
		((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 3;

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"Wanderers from Ys fixture must load");
		CHECK(snesRom.m_eMapping == SNROM_MAPPING_LOROM,
			"NoMAD1 remains a LoROM board");
		CHECK((snesRom.m_Flags & SNROM_FLAG_NOMAD1) != 0,
			"Wanderers from Ys must select NoMAD1 full-bank SRAM decode");
	}

	{
		std::vector<Uint8> rom(0x200000, 0xFF);
		PutHeader(rom, 0x7FC0, "ORDINARY LOROM SRAM", 0x20, 0x7954,
			0x8000, 0x0000);
		((SNRomInfoT *)&rom[0x7FC0])->RomSize = 0x0B;
		((SNRomInfoT *)&rom[0x7FC0])->SRAMSize = 3;

		CMemFileIO io;
		SnesRom snesRom;
		io.Open(&rom[0], (Uint32)rom.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"ordinary LoROM SRAM fixture must load");
		CHECK((snesRom.m_Flags & SNROM_FLAG_NOMAD1) == 0,
			"ordinary LoROM must not select NoMAD1 by SRAM size");
	}
}

static void TestType2ExplicitRecovery(void)
{
	std::vector<Uint8> linear(0x100000, 0xFF);

	/* Fill every 64 KiB block with a distinct marker so the test validates
	   the whole permutation rather than only the header block (block zero is
	   intentionally unchanged by Type-2 and therefore cannot auto-identify
	   this format). */
	for (Uint32 block = 0; block < 16; block++)
		memset(&linear[block * 0x10000], (int)block, 0x10000);

	PutHeader(linear, 0x7FC0, "TYPE2 LEGACY", 0x20, 0x6A5A,
		0x8000, 0x0000);
	std::vector<Uint8> interleaved = MakeType2Image(linear);

	CHECK(!memcmp(&interleaved[0], &linear[0], 0x10000),
		"Type-2 deve manter o primeiro bloco/header no lugar");
	CHECK(memcmp(&interleaved[0], &linear[0], linear.size()) != 0,
		"fixture Type-2 deve embaralhar os demais blocos");

	/* Auto deliberately leaves Type-2 untouched: there is no safe header-only
	   discriminator for this historical format. */
	SnesRom::SetForceType2(FALSE);
	{
		CMemFileIO io;
		SnesRom snesRom;
		std::vector<Uint8> automatic = interleaved;
		io.Open(&automatic[0], (Uint32)automatic.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"Type-2 em Auto ainda deve ter header carregavel");
		CHECK(memcmp(snesRom.GetData(), &linear[0], linear.size()) != 0,
			"Auto nao deve adivinhar e rearranjar Type-2");
	}

	SnesRom::SetForceType2(TRUE);
	{
		CMemFileIO io;
		SnesRom snesRom;
		std::vector<Uint8> forced = interleaved;
		io.Open(&forced[0], (Uint32)forced.size());
		CHECK(snesRom.LoadRom(&io) == Emu::Rom::LOADERROR_NONE,
			"Type-2 forcado deve carregar");
		CHECK(snesRom.m_eMapping == SNROM_MAPPING_LOROM,
			"Type-2 recuperado deve manter mapper LoROM");
		CHECK(snesRom.GetRomTitle() &&
		       !strcmp(snesRom.GetRomTitle(), "TYPE2 LEGACY"),
			"Type-2 recuperado deve preservar header");
		CHECK(!memcmp(snesRom.GetData(), &linear[0], linear.size()),
			"Type-2 forcado deve restaurar todos os blocos lineares");
	}
	SnesRom::SetForceType2(FALSE);
}

int main(void)
{
	TestCleanLoRom();
	TestCleanHiRom();
	TestCleanExLoRom();
	TestCleanExHiRom();
	TestSramExponent();
	TestSmallRomSizeExponent();
	TestSA1HeaderDetection();
	TestVideoRegionHeaderCodes();
	TestPinocchioFalseType1Regression();
	TestBatmanPrototypeMap();
	TestStaleChecksumHeaders();
	TestRealType1StillWorks();
	Test24MbitBoardDetection();
	Test128KSramBoardDetection();
	TestDezaemonUsesStandardLoRom();
	TestNoMAD1BoardDetection();
	TestType2ExplicitRecovery();

	if (g_Failures)
	{
		fprintf(stderr, "%d teste(s) falharam\n", g_Failures);
		return 1;
	}

	printf("rom_test: OK\n");
	return 0;
}
