/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements uiLog behavior for the PlayStation 2 user interface.
 */

#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include <libpad.h>
#include "types.h"
#include "font.h"
#include "poly.h"
#include "uiLog.h"
#include "uiChrome.h"
#include "../i18n/i18n.h"

CLogScreen::CLogScreen()
{
	m_nMessages = 0;
	m_iScroll = 0;
    m_bCredits = FALSE;
    m_iCreditScroll = 0;
	m_nDisplayLines = 15;
	/*
	AddMessage("Test");
	AddMessage("Test2");
	AddMessage("Boo");
	AddMessage("Crap");
	*/
}

void CLogScreen::AddMessage(const char *pStr)
{
	if (m_nMessages < UILOG_NUMMESSAGES)
	{
		strncpy(m_Messages[m_nMessages], pStr, UILOG_MESSAGECHARS-1);
        m_Messages[m_nMessages][UILOG_MESSAGECHARS-1]=0;
		m_nMessages++;
		m_iScroll = m_nMessages - m_nDisplayLines;
	}
}

static void _MenuPrintAlignCenter(int x, int y, const char *str, Bool bHighlight = FALSE)
{
    x-= FontGetStrWidth(str) / 2;
    FontPuts(x, y, str);

    if (bHighlight)
    {
		PolyColor4f(0.0f, 1.0f, 0.0f, 0.5f);
		PolyRect(x-1, y-1, FontGetStrWidth(str) + 2, FontGetHeight() + 2);
    }
}

static void _MenuHeader(int vy, const char *str)
{
    PolyColor4f(0.0f, 0.2f, 0.2f, 0.5f);
	PolyRect(32, vy, 256-64, 9);
	FontColor4f(0.0, 0.8f, 0.8f, 1.0f);
    _MenuPrintAlignCenter(128, vy, str);
}

/* Credit roles reflect README and NOTICE; no network or image decoding at
   runtime. The original project logo occupies the lower half of the IIF. */
static const char *const s_CreditLines[] = {
    "ReyFxck - revival, PS2 & RF-AUDS2",
    "Icer Addis (iaddis) - SNESticle",
    "Sardu - recovered MIT source (2022)",
    "tmaul / Wolf3s - earlier improvements",
    "nesdev-org - MesenCE NES core",
    "Mesen2 - NES palette reference",
    "Vinicius Nunes (itsveenee) - Aurora",
    "yan00png - Super FX reference",
    "Hugo Garcia - PS2SNESticle / netplay",
    "Adriano Oliveira - hardware tests",
    "anyi - CJK localization reference",
    "SingleStepTests/65816 - CPU vectors",
    "ares / snes_spc (Shay Green) - APU",
    "Snes9x family - cartridge references",
    "PS2SDK / ps2dev / gsKit",
    "OPL / PicoDrive PS2 / uLaunchELF",
    "libxmp - Claudio Matsuoka",
    "Hipolito Carraro Jr / tatokis",
    "upng - Sean Middleditch",
    "Lode Vandevenne - PNG reference",
    "Daniel Linssen - m5x7 font",
    "Claude AI / ChatGPT - development",
    "Thanks to testers and contributors",
    "GPL v3+ / original MIT / NOTICE"
};
enum { CREDIT_ROWS=11, CREDIT_COUNT=sizeof(s_CreditLines)/sizeof(s_CreditLines[0]) };

void CLogScreen::DrawCredits()
{
    UiChromeHeader(I18nTranslate("CREDITS"), TRUE);
    UiIconsDrawLogo(36,24,184,46);
    FontSelect(0);
    FontColor4f(1,1,1,1);
    if (m_iCreditScroll < 0) m_iCreditScroll=0;
    if (m_iCreditScroll > CREDIT_COUNT-CREDIT_ROWS) m_iCreditScroll=CREDIT_COUNT-CREDIT_ROWS;
    for (Int32 i=0;i<CREDIT_ROWS;++i) {
        const char *line=s_CreditLines[m_iCreditScroll+i];
        _MenuPrintAlignCenter(128,72+i*11,line);
    }
    UiChromeScroll(m_iCreditScroll>0,m_iCreditScroll+CREDIT_ROWS<CREDIT_COUNT,238,73,183);
    UiChromeHint(UI_ICON_SQUARE,UI_ICON_COUNT,58,198,I18nTranslate("Back to log"));
}

void CLogScreen::Draw()
{
    if (m_bCredits) { DrawCredits(); return; }
	Int32 iMsg;
	Int32 nLines;
	Int32 vx=10, vy = 31;

	FontSelect(0);
	UiChromeHeader(I18nTranslate("MESSAGE LOG"), TRUE);

	FontColor4f(1.0f, 1.0f, 1.0f, 1.0f);   // -> amber via FontColor4f remap

	if (m_iScroll >= (m_nMessages - m_nDisplayLines))
		m_iScroll = (m_nMessages - m_nDisplayLines);
	if (m_iScroll < 0) m_iScroll = 0;

	nLines = m_nDisplayLines;
	iMsg = m_iScroll;
	while (nLines > 0)
	{
		if (iMsg >= 0 && iMsg < m_nMessages)
		{
			Char *pStr = m_Messages[iMsg];
			if (pStr)
			{
				FontPuts(vx, vy, pStr);
			}
		}

		vy += FontGetHeight() + 2;
		iMsg++;
		nLines--;
	}

	UiChromeScroll(m_iScroll > 0,
	               (m_iScroll + m_nDisplayLines) < m_nMessages,
	               232, 36, 184);
	UiChromeHint(UI_ICON_UP, UI_ICON_DOWN, 92, 198, I18nTranslate("Scroll"));
}

void CLogScreen::Process()
{
}

void CLogScreen::Input(Uint32 buttons, Uint32 trigger)
{
    if (m_bCredits) {
        if (trigger & PAD_SQUARE) m_bCredits=FALSE;
        if (trigger & PAD_UP) --m_iCreditScroll;
        if (trigger & PAD_DOWN) ++m_iCreditScroll;
        return;
    }
    if (trigger & PAD_UP)
	{
		m_iScroll--;
	}

    if (trigger & PAD_DOWN)
	{
		m_iScroll++;
	}
}
