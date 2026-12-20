/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the uiLog interface for the PlayStation 2 user interface.
 */

#ifndef _UILOG_H
#define _UILOG_H

#include "uiScreen.h"

#define UILOG_NUMMESSAGES (64)
#define UILOG_MESSAGECHARS (64)

class CLogScreen : public CScreen
{
	char	m_Messages[UILOG_NUMMESSAGES][UILOG_MESSAGECHARS];
	Int32	m_nMessages;

	Int32	m_iScroll;
	Bool m_bCredits;
    Int32 m_iCreditScroll;
    void DrawCredits();
	Int32	m_nDisplayLines; // number of visible lines

public:
	CLogScreen();

	void AddMessage(const char *pStr);
    Bool IsCredits() const { return m_bCredits; }
    void SetCredits(Bool credits) { m_bCredits = credits; }
	void Draw();
	void Process();
	void Input(Uint32 Buttons, Uint32 Trigger);
};

#endif
