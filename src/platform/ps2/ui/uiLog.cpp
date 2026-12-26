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

/* Credit roles reflect README and NOTICE; no network or image decoding at
   runtime. The original project logo occupies the lower half of the IIF. */
static const struct { const char *text; Bool heading; } s_CreditLines[] = {
    { "SNESticle Revive Emulator for PS2", TRUE },
    { "Modder - ReyFxck - Thomas Reis.", FALSE },
    { "", FALSE },
    { "SPECIAL THANKS:", TRUE },
    { "Icer Addis (iaddis) - SNESticle (Creator)", FALSE },
    { "Sardu - recovered MIT source (2022)", FALSE },
    { "tmaul / Wolf3s - fork VARIOUS fixed", FALSE },
    { "", FALSE },
    { "CORE AND FIXES:", TRUE },
    { "nesdev-org - MesenCE NES core", FALSE },
    { "Icer Addis (iaddis) - SNESticle", FALSE },
    { "ares / snes_spc (Shay Green) - APU", FALSE },
    { "", FALSE },
    { "FIXES AND HELP:", TRUE },
    { "Mesen2 - NES palette reference", FALSE },
    { "Vinicius Nunes (itsveenee) - Aurora", FALSE },
    { "yan00png - Super FX reference", FALSE },
    { "Hugo Garcia - PS2SNESticle / netplay", FALSE },
    { "", FALSE },
    { "SPREAD THE WORD AND HELP", TRUE },
    { "Adriano Oliveira - hardware various tests", FALSE },
    { "Iran Games - YouTube vídeos and hw tests", FALSE },
    { "Hard Level - YouTube vídeos and hw tests", FALSE },
    { "yan00png - hardware Various tests", FALSE },
    { "Vito - hardware Various tests", FALSE },
    { "", FALSE },
    { "EXTRAS", TRUE },
    { "anyi - CJK localization reference", FALSE },
    { "SingleStepTests/65816 - CPU vectors", FALSE },
    { "Snes9x family - cartridge references", FALSE },
    { "", FALSE },
    { "TOOLS:", TRUE },
    { "PS2SDK / ps2dev / gsKit", FALSE },
    { "RFAuds2 áudio by me", FALSE },
    { "libxmp - Claudio Matsuoka", FALSE },
    { "Lode Vandevenne - PNG reference", FALSE },
    { "Daniel Linssen - m5x7 font", FALSE },
    { "Hipolito Carraro Jr / tatokis", FALSE },
    { "upng - Sean Middleditch", FALSE },
    { "", FALSE },
    { "Claude AI / ChatGPT - development", FALSE },
    { "Thanks to testers and contributors", FALSE },
    { "", FALSE },
    { "OTHER REFERENCES:", TRUE },
    { "OPL / PicoDrive PS2 / uLaunchELF", FALSE },
    { "", FALSE },
    { "LICENSE:", TRUE },
    { "GPL v3+ / original MIT / NOTICE", FALSE },
};
enum { CREDIT_ROWS=10, CREDIT_COUNT=sizeof(s_CreditLines)/sizeof(s_CreditLines[0]) };

void CLogScreen::DrawCredits()
{
    UiChromeHeader(I18nTranslate("CREDITS"), TRUE);
    // Make the primary logo a little smaller, with both full wordmarks
    // centered below it. Keep the title and all credits on the same page.
    UiIconsDrawLogo(67,24,122,28);
    UiIconsDrawMesenLogo(41,55,82,27);
    UiIconsDrawEclipseLogo(145,53,66,33);
    FontSelect(0);
    if (m_iCreditScroll < 0) m_iCreditScroll=0;
    if (m_iCreditScroll > CREDIT_COUNT-CREDIT_ROWS) m_iCreditScroll=CREDIT_COUNT-CREDIT_ROWS;
    for (Int32 i=0;i<CREDIT_ROWS;++i) {
        const Int32 index=m_iCreditScroll+i;
        const char *line=s_CreditLines[index].text;
        if (s_CreditLines[index].heading)
            FontColorExact4f(0,1,1,1);
        else
            FontColor4f(1,1,1,1);
        _MenuPrintAlignCenter(128,88+i*11,line);
    }
    UiChromeScroll(m_iCreditScroll>0,m_iCreditScroll+CREDIT_ROWS<CREDIT_COUNT,242,87,184);
    UiChromeHint(UI_ICON_UP,UI_ICON_DOWN,22,198,I18nTranslate("Scroll"));
    UiChromeHint(UI_ICON_SQUARE,UI_ICON_COUNT,129,198,I18nTranslate("Back to log"));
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
    if (trigger & PAD_SQUARE) { m_bCredits=!m_bCredits; return; }
    if (m_bCredits) {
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
