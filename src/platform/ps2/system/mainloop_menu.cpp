/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements mainloop menu behavior for the PlayStation 2 application runtime.
 */

#include <stdio.h>
#include <string.h>
#include <libpad.h>

#include "types.h"
#include "mainloop_install.h"
#include "mainloop.h"
#include "mainloop_input.h"
#include "mainloop_menu.h"
#include "mainloop_iop.h"
#include "mainloop_shared.h"
#include "mainloop_state.h"
#include "mainloop_ui.h"
#include "embedded_irx.h"
#include "memcard.h"
#include "snrom.h"

extern "C" {
#include "audio.h"
}

extern "C" int list_title_db(char *pPath);

static char _MainLoopSnesInputEntry[64] = "SNES Input: Standard Pad";

void _MainLoopSnesInputEntryRefresh()
{
	snprintf(
		_MainLoopSnesInputEntry,
		sizeof(_MainLoopSnesInputEntry),
		"SNES Input: %s",
		_MainLoopSnesInputModeName()
	);
}

static char _MainLoopSnesRomFormatEntry[64] = "SNES ROM Format: Auto";

static void _MainLoopSnesRomFormatEntryRefresh()
{
	snprintf(
		_MainLoopSnesRomFormatEntry,
		sizeof(_MainLoopSnesRomFormatEntry),
		"SNES ROM Format: %s",
		SnesRom::GetForceType2() ? "Type-2" : "Auto"
	);
}

static CMenuScreen *s_barcodeScreen = NULL;
static unsigned s_barcodeCursor = 0;
static unsigned s_barcodeLength = 13;
static char s_barcodeDigits[14] = "0000000000000";

static void ShowBarcodeEditor()
{
        char line[64];
        snprintf(line, sizeof(line), "%.*s[%c]%.*s", (int)s_barcodeCursor, s_barcodeDigits,
                 s_barcodeDigits[s_barcodeCursor], (int)(s_barcodeLength - s_barcodeCursor - 1),
                 s_barcodeDigits + s_barcodeCursor + 1);
        s_barcodeScreen->SetTitle("Scan Barcode");
        s_barcodeScreen->SetText(0, line);
        s_barcodeScreen->SetText(1, "D-pad: choose digit / change value");
        s_barcodeScreen->SetText(2, "Sq: length | Start: scan | O: cancel");
}

Bool _MainLoopBarcodeEditorInput(Uint32 trigger)
{
        if (!s_barcodeScreen || _MainLoop_pScreen != s_barcodeScreen)
                return FALSE;

        if (trigger & (PAD_CIRCLE | PAD_TRIANGLE | PAD_START))
        {
                _MainLoopSetScreen((CScreen *)_MainLoop_pMenuScreen);
                if (trigger & PAD_START)
                {
                        char digits[14];
                        memcpy(digits, s_barcodeDigits, s_barcodeLength);
                        digits[s_barcodeLength] = 0;
                        _MainLoopSnesQueueBarcode(digits);
                        _MainLoopInputSuppressUntilRelease();
                        _MenuEnable(FALSE);
                        MainLoopStatusPrintf(90, "Barcode queued: %s", digits);
                }
                return TRUE;
        }

        if (trigger & PAD_SQUARE)
        {
                s_barcodeLength = s_barcodeLength == 13 ? 8 : s_barcodeLength == 8 ? 12 : 13;
                if (s_barcodeCursor >= s_barcodeLength) s_barcodeCursor = s_barcodeLength - 1;
        }
        if ((trigger & PAD_LEFT) && s_barcodeCursor)
                --s_barcodeCursor;
        if ((trigger & PAD_RIGHT) && s_barcodeCursor + 1 < s_barcodeLength)
                ++s_barcodeCursor;
        if (trigger & PAD_UP)
                s_barcodeDigits[s_barcodeCursor] = s_barcodeDigits[s_barcodeCursor] == '9'
                        ? '0' : s_barcodeDigits[s_barcodeCursor] + 1;
        if (trigger & PAD_DOWN)
                s_barcodeDigits[s_barcodeCursor] = s_barcodeDigits[s_barcodeCursor] == '0'
                        ? '9' : s_barcodeDigits[s_barcodeCursor] - 1;
        if (trigger)
                ShowBarcodeEditor();
        return TRUE;
}

static void ShowSnesInputHelp()
{
        const char *line1 = "Aim: stick/D-pad | Mouse: stick + X/O";
        const char *line2 = "Scope: X/Sq/R1/Tri/L1 | Gun: X+Start";
        switch (_MainLoopSnesInputMode())
        {
        case MAINLOOP_SNES_INPUT_PACHINKO:
                line1 = "Right stick up/down: dial";
                line2 = "R3: stop";
                break;
        case MAINLOOP_SNES_INPUT_MIRACLE:
                line1 = "D-pad/Sq/X/Tri: keys | L3: sharps";
                line2 = "L1/R1: octave | O: sustain | R3: pad";
                break;
        case MAINLOOP_SNES_INPUT_MACS:
                line1 = "Stick/D-pad: aim | X: trigger";
                line2 = "L1: offscreen | R3: pad";
                break;
        case MAINLOOP_SNES_INPUT_BARCODE:
                line1 = "Open Scan Barcode to enter a code";
                line2 = "Port 1 stays connected as a pad";
                break;
        default:
                break;
        }
        _MainLoop_pMenuScreen->SetText(0, _MainLoopSnesInputModeName());
        _MainLoop_pMenuScreen->SetText(1, line1);
        _MainLoop_pMenuScreen->SetText(2, line2);
}

int _MainLoopMenuEvent(Uint32 Type, Uint32 Parm1, void *Parm2)
{
        switch (Type)
        {
                case 1:
                        {
                                char mc0[1024];
                                char mc1[1024];
                                char exploit_dir[256];
                                char **ppInstallFiles = _MainLoop_pInstallFiles;

                                _GetExploitDir(exploit_dir);

                                snprintf(mc0, sizeof(mc0), "mc0:/%s", exploit_dir);
                                snprintf(mc1, sizeof(mc1), "mc1:/%s", exploit_dir);

                                // hack in default destination name for elf
                                ppInstallFiles[0] = (char *)"BOOT.ELF"; // dest
                                switch (Parm1)
                                {
                                        case 0:
                                                MainLoopRequestSystemAction(
                                                        MAINLOOP_SYSTEM_BROWSER
                                                );
                                                break;
                                        case 1:
                                                MainLoopRequestSystemAction(
                                                        MAINLOOP_SYSTEM_BOOT_ELF
                                                );
                                                break;
                                        case 2:
                                                ppInstallFiles[1] = (char *)"SNESTICLE.ELF"; // src
                                                InstallFiles(mc0, (char *)"host:", ppInstallFiles, _MainLoopInstallCallback);
                                                break;
                                        case 3:
                                                ppInstallFiles[1] = (char *)"BOOT.ELF"; // src
                                                InstallFiles(mc1, mc0, ppInstallFiles, _MainLoopInstallCallback);
                                                break;
                                        case 4:
                                                ppInstallFiles[1] = (char *)"BOOT.ELF"; // src
                                                InstallFiles(mc0, mc1, ppInstallFiles, _MainLoopInstallCallback);
                                                break;
                                        case 5:
                                                ppInstallFiles[0] = (char *)"SNESTICLE.ELF"; // dest
                                                ppInstallFiles[1] = (char *)"BOOT.ELF"; // src
                                                InstallFiles((char *)"host:", mc0, ppInstallFiles, _MainLoopInstallCallback);
                                                break;
                                        case 6:
                                                _DumpMemory();
                                                break;
                                        case 7:
                                                snprintf(mc0, sizeof(mc0), "mc0:/%s/TITLE.DB", exploit_dir);
                                                _AddTitleDB(mc0);
                                                break;
                                        case 8:
                                                snprintf(mc0, sizeof(mc0), "mc0:/%s/TITLE.DB", exploit_dir);
                                                list_title_db(mc0);
                                                break;
                                        case 9: // copy rom0:libsd -> host
                                                CopyFile((char *)"host:LIBSD.IRX", (char *)"rom0:LIBSD", NULL);
                                                break;
                                        case 10:
                                                MainLoopRequestSystemAction(
                                                        MAINLOOP_SYSTEM_POWEROFF
                                                );
                                                break;
                                        case 11:
                                                _MainLoopSnesInputCycleMode();
                                                _MainLoopSnesInputEntryRefresh();
                                                ShowSnesInputHelp();
                                                return 1;
                                        case 12:
                                                SnesRom::SetForceType2(
                                                        !SnesRom::GetForceType2()
                                                );
                                                _MainLoopSnesRomFormatEntryRefresh();
                                                _MainLoop_pMenuScreen->SetText(
                                                        0,
                                                        SnesRom::GetForceType2()
                                                                ? "SNES ROM: Type-2 forced"
                                                                : "SNES ROM: automatic"
                                                );
                                                _MainLoop_pMenuScreen->SetText(
                                                        1,
                                                        "Applies to the next SNES ROM load"
                                                );
                                                _MainLoop_pMenuScreen->SetText(
                                                        2,
                                                        "Use Type-2 only for odd legacy dumps"
                                                );
                                                return 1;
                                        case 13:
                                                if (_pSystem != _pSnes || !_pSnes ||
                                                    _MainLoopSnesInputMode() != MAINLOOP_SNES_INPUT_BARCODE)
                                                {
                                                        _MainLoop_pMenuScreen->SetText(0, "Select Barcode Battler II in SNES Input");
                                                        _MainLoop_pMenuScreen->SetText(1, "");
                                                        _MainLoop_pMenuScreen->SetText(2, "");
                                                        return 1;
                                                }
                                                if (!s_barcodeScreen)
                                                        s_barcodeScreen = new CMenuScreen();
                                                ShowBarcodeEditor();
                                                _MainLoopSetScreen(s_barcodeScreen);
                                                return 1;
                                        default:
                                                return 0;
                                }
                                _MainLoop_pMenuScreen->SetText(0, "");
                                _MainLoop_pMenuScreen->SetText(1, "");
                                _MainLoop_pMenuScreen->SetText(2, "");
                        }
                        break;
        }

        return 0;
}

int _MainLoopLogEvent(Uint32 Type, Uint32 Parm1, void *Parm2)
{
        return 0;
}

int _MainLoopStateBrowserEvent(Uint32 Type, Uint32 Parm1, void *Parm2)
{
        (void)Parm1;
        (void)Parm2;

        /* State files are maintenance data, never executable content.
           CBrowserScreen's built-in Select menu still handles deletion. */
        return Type == 2 ? BROWSER_ENTRYTYPE_OTHER : 0;
}

enum MainLoopStateManagerStorageE
{
        MAINLOOP_STATEMANAGER_MASS0,
        MAINLOOP_STATEMANAGER_MASS1,
        MAINLOOP_STATEMANAGER_MASS,
        MAINLOOP_STATEMANAGER_MC0,
        MAINLOOP_STATEMANAGER_MC1,
        MAINLOOP_STATEMANAGER_MMCE0,
        MAINLOOP_STATEMANAGER_MMCE1,
        MAINLOOP_STATEMANAGER_HDD,
        MAINLOOP_STATEMANAGER_MASS2,
        MAINLOOP_STATEMANAGER_MASS3,
        MAINLOOP_STATEMANAGER_MASS4,
        MAINLOOP_STATEMANAGER_MASS5,
        MAINLOOP_STATEMANAGER_MASS6,
        MAINLOOP_STATEMANAGER_MASS7,
        MAINLOOP_STATEMANAGER_MASS8,
        MAINLOOP_STATEMANAGER_MASS9,
        MAINLOOP_STATEMANAGER_MC2,
        MAINLOOP_STATEMANAGER_MC3,
        MAINLOOP_STATEMANAGER_MC4,
        MAINLOOP_STATEMANAGER_MC5,
        MAINLOOP_STATEMANAGER_MC6,
        MAINLOOP_STATEMANAGER_MC7,
        MAINLOOP_STATEMANAGER_HOSTFS,

        MAINLOOP_STATEMANAGER_STORAGE_NUM
};

struct MainLoopStateManagerStorageT
{
        const char *pName;
        const char *pPath;
};

static const MainLoopStateManagerStorageT _MainLoop_StateManagerStorage[] =
{
        { "mass0:", "mass0:/SNESticle/" },
        { "mass1:", "mass1:/SNESticle/" },
        { "mass:",  "mass:/SNESticle/" },
        { "mc0:",   "mc0:/SNESticle/" },
        { "mc1:",   "mc1:/SNESticle/" },
        { "mmce0:", "mmce0:/SNESticle/" },
        { "mmce1:", "mmce1:/SNESticle/" },
        { "Internal HDD", "hdd0:" },
        { "mass2:", "mass2:/SNESticle/" },
        { "mass3:", "mass3:/SNESticle/" },
        { "mass4:", "mass4:/SNESticle/" },
        { "mass5:", "mass5:/SNESticle/" },
        { "mass6:", "mass6:/SNESticle/" },
        { "mass7:", "mass7:/SNESticle/" },
        { "mass8:", "mass8:/SNESticle/" },
        { "mass9:", "mass9:/SNESticle/" },
        { "mc2:", "mc2:/SNESticle/" },
        { "mc3:", "mc3:/SNESticle/" },
        { "mc4:", "mc4:/SNESticle/" },
        { "mc5:", "mc5:/SNESticle/" },
        { "mc6:", "mc6:/SNESticle/" },
        { "mc7:", "mc7:/SNESticle/" },
        { "HostFS", "host:SNESticle/" }
};

static Int32 _MainLoop_StateManagerStorageIndex =
        MAINLOOP_STATEMANAGER_MASS0;
static char _MainLoop_StateManagerBrowseEntry[] = "Browse State Files";
static char _MainLoop_StateManagerStorageEntry[48];
static char _MainLoop_StateManagerSlotEntry[32];
static char _MainLoop_StateManagerResetEntry[] = "Ask Save Location Again";
static char _MainLoop_StateManagerStatus[64];

char *_MainLoopStateMenuEntries[] =
{
        _MainLoop_StateManagerBrowseEntry,
        _MainLoop_StateManagerStorageEntry,
        _MainLoop_StateManagerSlotEntry,
        _MainLoop_StateManagerResetEntry,
        NULL
};

static Bool _MainLoopStateManagerStorageAvailable(Int32 iStorage)
{
        /* Keep old numeric IDs for persisted preferences, but skip the
           former unprobed mc2..7 and mass2..9 entries when cycling the
           visible menu. Only mass0: and mass1: are shown. */
        if (iStorage >= MAINLOOP_STATEMANAGER_MC2 && iStorage <= MAINLOOP_STATEMANAGER_MC7)
                return FALSE;
        if (iStorage >= MAINLOOP_STATEMANAGER_MASS2 && iStorage <= MAINLOOP_STATEMANAGER_MASS9)
                return FALSE;
        switch (iStorage)
        {
                case MAINLOOP_STATEMANAGER_MASS0:
                case MAINLOOP_STATEMANAGER_MASS1:
                        return (MassStorageIsEnabled() || Mx4sioIsEnabled()) ? TRUE : FALSE;
                case MAINLOOP_STATEMANAGER_MASS:
                        /* Legacy 'mass:' alias kept for boot-device compat, but hidden
                           from the state-manager device menu (user sees mass0/1 only). */
                        return FALSE;

                case MAINLOOP_STATEMANAGER_MMCE0:
                        return (MmceProbeAvailableSlots() & 1) ? TRUE : FALSE;

                case MAINLOOP_STATEMANAGER_MMCE1:
                        return (MmceProbeAvailableSlots() & 2) ? TRUE : FALSE;

                case MAINLOOP_STATEMANAGER_HOSTFS:
                        return HostFsSupportIsEnabled() ? TRUE : FALSE;

                case MAINLOOP_STATEMANAGER_HDD:
                        return HddSupportIsEnabled() ? TRUE : FALSE;

                default:
                        return TRUE;
        }
}

static void _MainLoopStateManagerNormalizeStorage()
{
        Int32 i;

        if (_MainLoopStateManagerStorageAvailable(
                _MainLoop_StateManagerStorageIndex))
        {
                return;
        }

        for (i = 0; i < MAINLOOP_STATEMANAGER_STORAGE_NUM; i++)
        {
                if (_MainLoopStateManagerStorageAvailable(i))
                {
                        _MainLoop_StateManagerStorageIndex = i;
                        return;
                }
        }
}

static void _MainLoopStateManagerCycleStorage(Int32 iDirection)
{
        Int32 i;

        if (iDirection == 0)
                iDirection = 1;

        for (i = 0; i < MAINLOOP_STATEMANAGER_STORAGE_NUM; i++)
        {
                _MainLoop_StateManagerStorageIndex += iDirection > 0 ? 1 : -1;
                if (_MainLoop_StateManagerStorageIndex >=
                    MAINLOOP_STATEMANAGER_STORAGE_NUM)
                {
                        _MainLoop_StateManagerStorageIndex = 0;
                }
                else if (_MainLoop_StateManagerStorageIndex < 0)
                {
                        _MainLoop_StateManagerStorageIndex =
                                MAINLOOP_STATEMANAGER_STORAGE_NUM - 1;
                }

                if (_MainLoopStateManagerStorageAvailable(
                        _MainLoop_StateManagerStorageIndex))
                {
                        return;
                }
        }
}

static MainLoopStateDeviceE _MainLoopStateManagerStorageDevice(Int32 iStorage)
{
        if (iStorage >= MAINLOOP_STATEMANAGER_MC2 && iStorage <= MAINLOOP_STATEMANAGER_MC7)
                return MAINLOOP_STATEDEVICE_MEMCARD;
        if (iStorage >= MAINLOOP_STATEMANAGER_MASS2 && iStorage <= MAINLOOP_STATEMANAGER_MASS9)
                return MAINLOOP_STATEDEVICE_USB;
        switch (iStorage)
        {
                case MAINLOOP_STATEMANAGER_MASS0:
                case MAINLOOP_STATEMANAGER_MASS1:
                case MAINLOOP_STATEMANAGER_MASS:
                        return MAINLOOP_STATEDEVICE_USB;

                case MAINLOOP_STATEMANAGER_MC0:
                case MAINLOOP_STATEMANAGER_MC1:
                        return MAINLOOP_STATEDEVICE_MEMCARD;

                case MAINLOOP_STATEMANAGER_MMCE0:
                case MAINLOOP_STATEMANAGER_MMCE1:
                        return MAINLOOP_STATEDEVICE_MMCE;

                case MAINLOOP_STATEMANAGER_HDD:
                        return MAINLOOP_STATEDEVICE_HDD;

                case MAINLOOP_STATEMANAGER_HOSTFS:
                        return MAINLOOP_STATEDEVICE_HOSTFS;

                default:
                        return MAINLOOP_STATEDEVICE_AUTO;
        }
}

static void _MainLoopStateManagerCommitStorageTarget()
{
        const MainLoopStateManagerStorageT *pStorage =
                &_MainLoop_StateManagerStorage[
                        _MainLoop_StateManagerStorageIndex
                ];

        /* L/R only previews the candidate. Nothing persistent is written
           until Cross explicitly confirms the selected storage. */
        MainLoopStateSetDevice(
                _MainLoopStateManagerStorageDevice(
                        _MainLoop_StateManagerStorageIndex));
        MainLoopStateSetPreferredRoot(pStorage->pPath);
        MainLoopStateSettingsSave();
        MainLoopStateMigrateLegacyStates();
}

void _MainLoopStateMenuSyncStorage()
{
        Char Root[32];
        Int32 iStorage = -1;

        if (!MainLoopStateHasDeviceChoice() ||
            !MainLoopStateGetPreferredRoot(Root, sizeof(Root)))
        {
                return;
        }

        /* Copy pre-folder-layout banks into SNES/NES once a concrete
           quick-save target is known. Legacy copies remain untouched so an
           older build still has a rollback path. */
        MainLoopStateMigrateLegacyStates();

        if (!strncmp(Root, "mass0:", 6))
                iStorage = MAINLOOP_STATEMANAGER_MASS0;
        else if (!strncmp(Root, "mass1:", 6))
                iStorage = MAINLOOP_STATEMANAGER_MASS1;
        else if (!strncmp(Root, "mass", 4) && Root[4] >= '2' && Root[4] <= '9' && Root[5] == ':')
                iStorage = MAINLOOP_STATEMANAGER_MASS2 + Root[4] - '2';
        else if (!strncmp(Root, "mass:", 5))
                iStorage = MAINLOOP_STATEMANAGER_MASS;
        else if (!strncmp(Root, "mc0:", 4))
                iStorage = MAINLOOP_STATEMANAGER_MC0;
        else if (!strncmp(Root, "mc1:", 4))
                iStorage = MAINLOOP_STATEMANAGER_MC1;
        else if (!strncmp(Root, "mc", 2) && Root[2] >= '2' && Root[2] <= '7' && Root[3] == ':')
                iStorage = MAINLOOP_STATEMANAGER_MC2 + Root[2] - '2';
        else if (!strncmp(Root, "mmce0:", 6))
                iStorage = MAINLOOP_STATEMANAGER_MMCE0;
        else if (!strncmp(Root, "mmce1:", 6))
                iStorage = MAINLOOP_STATEMANAGER_MMCE1;
        else if (!strncmp(Root, "host:", 5))
                iStorage = MAINLOOP_STATEMANAGER_HOSTFS;
        else if (!strncmp(Root, "hdd0:", 5) ||
                 !strncmp(Root, "pfs0:", 5))
                iStorage = MAINLOOP_STATEMANAGER_HDD;

        if (iStorage >= 0 &&
            _MainLoopStateManagerStorageAvailable(iStorage))
        {
                _MainLoop_StateManagerStorageIndex = iStorage;
        }

        _MainLoopStateManagerNormalizeStorage();
}

void _MainLoopStateMenuRefresh()
{
        const char *pQuickTarget;

        if (!_MainLoop_pStateScreen)
        {
                return;
        }

        _MainLoopStateManagerNormalizeStorage();
        {
                static Char QuickRoot[32];
                if (MainLoopStateHasDeviceChoice() &&
                    MainLoopStateGetPreferredRoot(
                        QuickRoot, sizeof(QuickRoot)))
                {
                        pQuickTarget = QuickRoot;
                }
                else
                {
                        pQuickTarget = "Not chosen";
                }
        }

        snprintf(
                _MainLoop_StateManagerStorageEntry,
                sizeof(_MainLoop_StateManagerStorageEntry),
                "Storage: %s",
                _MainLoop_StateManagerStorage[
                        _MainLoop_StateManagerStorageIndex
                ].pName
        );
        if (MainLoopStateGetDevice() == MAINLOOP_STATEDEVICE_AUTO)
        {
                snprintf(
                        _MainLoop_StateManagerSlotEntry,
                        sizeof(_MainLoop_StateManagerSlotEntry),
                        "Quick Slot: 1 (Auto)"
                );
        }
        else
        {
                snprintf(
                        _MainLoop_StateManagerSlotEntry,
                        sizeof(_MainLoop_StateManagerSlotEntry),
                        "Quick Slot: %d",
                        (int)MainLoopStateGetSlot() + 1
                );
        }

        snprintf(
                _MainLoop_StateManagerStatus,
                sizeof(_MainLoop_StateManagerStatus),
                "Quick target: %s",
                pQuickTarget
        );
        _MainLoop_pStateScreen->SetText(0, _MainLoop_StateManagerStatus);
        _MainLoop_pStateScreen->SetText(1, "X: open  SELECT: file menu");
        _MainLoop_pStateScreen->SetText(2, "Delete removes both state banks");
        _MainLoop_pStateScreen->SetText(3,
                _MainLoop_StateManagerStorageIndex == MAINLOOP_STATEMANAGER_HOSTFS
                    ? "HostFS SRAM: reload game after choice"
                    : "HDD: choose partition first");
}

int _MainLoopStateMenuEvent(Uint32 Type, Uint32 Parm1, void *Parm2)
{
        Int32 iDirection = 0;

        (void)Parm2;

        /* Type 2/3 are left/right adjustments from the refreshed Save States
           screen. Type 1 remains Cross/Start activation. */
        if (Type == 2 || Type == 3)
        {
                iDirection = Type == 2 ? -1 : 1;

                if (Parm1 == 1)
                {
                        _MainLoopStateManagerCycleStorage(iDirection);
                        _MainLoopStateMenuRefresh();
                }
                else if (Parm1 == 2)
                {
                        if (iDirection < 0 &&
                            MainLoopStateGetDevice() != MAINLOOP_STATEDEVICE_AUTO)
                        {
                                Int32 i;
                                for (i = 0; i < 4; i++)
                                        MainLoopStateCycleSlot();
                        }
                        else
                        {
                                MainLoopStateCycleSlot();
                        }

                        _MainLoopStateMenuRefresh();
                }
                return 1;
        }

        if (Type != 1)
                return 0;

        switch (Parm1)
        {
                case 0:
                        {
                                const MainLoopStateManagerStorageT *pStorage =
                                        &_MainLoop_StateManagerStorage[
                                                _MainLoop_StateManagerStorageIndex
                                        ];

                                if ((_MainLoop_StateManagerStorageIndex ==
                                     MAINLOOP_STATEMANAGER_MC0 ||
                                     _MainLoop_StateManagerStorageIndex ==
                                     MAINLOOP_STATEMANAGER_MC1))
                                {
                                        Int32 iPort =
                                                _MainLoop_StateManagerStorageIndex ==
                                                MAINLOOP_STATEMANAGER_MC0 ? 0 : 1;

                                        if (MemCardGetStatus(iPort) ==
                                            MEMCARD_STATUS_UNFORMATTED)
                                        {
                                                _MainLoopMemCardFormatPromptOpen(
                                                        iPort,
                                                        MAINLOOP_MEMCARDFORMAT_BROWSE
                                                );
                                                break;
                                        }
                                }

                                /* Prepare/migrate exactly the storage being browsed,
                                   even before a quick-save target has been chosen. */
                                if (!MainLoopStatePrepareBrowsePath(pStorage->pPath) &&
                                    _MainLoop_StateManagerStorageIndex == MAINLOOP_STATEMANAGER_HOSTFS)
                                {
                                        MainLoopInfoPrintf(120, "HostFS save folder unavailable.");
                                        break;
                                }
                                _MainLoopSetScreen(
                                        (CScreen *)_MainLoop_pStateBrowserScreen
                                );
                                _MainLoop_pStateBrowserScreen->SetDir(
                                        pStorage->pPath
                                );
                        }
                        break;

                case 1:
                        _MainLoopStateManagerCommitStorageTarget();
                        _MainLoopStateMenuRefresh();
                        MainLoopInfoPrintf(
                                45,
                                "Save storage selected."
                        );
                        break;

                case 2:
                        /* Slot changes are also staged with L/R. Persist only
                           on an explicit Cross confirmation. */
                        if (MainLoopStateHasDeviceChoice())
                        {
                                MainLoopStateSettingsSave();
                                MainLoopInfoPrintf(45, "Quick slot selected.");
                        }
                        else
                        {
                                MainLoopInfoPrintf(
                                        45,
                                        "Choose Storage and press X first."
                                );
                        }
                        _MainLoopStateMenuRefresh();
                        break;

                case 3:
                        /* This row is an action, not an info-only status:
                           clear the saved target and return Storage to a
                           pending choice without writing another target. */
                        MainLoopStateForgetDeviceChoice();
                        _MainLoopStateMenuRefresh();
                        MainLoopInfoPrintf(
                                45,
                                "Save location cleared. Select Storage, then X."
                        );
                        break;
        }

        return 0;
}

static char _MainLoop_StateDeviceAutoEntry[] = "Auto";
static char _MainLoop_StateDeviceUSBEntry[] = "USB / mass";
static char _MainLoop_StateDeviceMCEntry[] = "Memory Card";
static char _MainLoop_StateDeviceMMCEEntry[] = "MMCE";
static char _MainLoop_StateDeviceHDDEntry[] = "Internal HDD";
static char _MainLoop_StateDeviceHostEntry[] = "HostFS";
static char *_MainLoop_StateDeviceEntries[MAINLOOP_STATEDEVICE_NUM + 1];
static MainLoopStateDeviceE
        _MainLoop_StateDeviceMap[MAINLOOP_STATEDEVICE_NUM];
static Int32 _MainLoop_StateDeviceEntryCount = 0;
static CScreen *_MainLoop_StateDevicePreviousScreen = NULL;

static void _MainLoopStateDeviceAddEntry(
        MainLoopStateDeviceE eDevice,
        char *pEntry)
{
        /* A default is a user preference, not a probe result. Show every
           writable storage class even when no device is attached right now;
           an unavailable target will report a normal save error later. */
        if (_MainLoop_StateDeviceEntryCount >= MAINLOOP_STATEDEVICE_NUM)
        {
                return;
        }

        _MainLoop_StateDeviceEntries[
                _MainLoop_StateDeviceEntryCount
        ] = pEntry;
        _MainLoop_StateDeviceMap[
                _MainLoop_StateDeviceEntryCount
        ] = eDevice;
        _MainLoop_StateDeviceEntryCount++;
}

static void _MainLoopStateDevicePromptClose()
{
        CScreen *pReturnScreen = _MainLoop_StateDevicePreviousScreen;

        if (!pReturnScreen ||
            pReturnScreen == (CScreen *)_MainLoop_pStateDeviceScreen)
        {
                pReturnScreen = (CScreen *)_MainLoop_pBrowserScreen;
        }

        /* Cross/Start confirms and Circle cancels. Keep that face-button
           press out of the first resumed emulation frame. */
        _MainLoopInputSuppressUntilRelease();
        _MainLoopSetScreen(pReturnScreen);
        _MainLoop_StateDevicePreviousScreen = NULL;
        _MenuEnable(FALSE);
}

void _MainLoopStateDevicePromptOpen()
{
        if (!_MainLoop_pStateDeviceScreen || _bMenu)
        {
                return;
        }

        _MainLoop_StateDeviceEntryCount = 0;
        _MainLoopStateDeviceAddEntry(
                MAINLOOP_STATEDEVICE_AUTO,
                _MainLoop_StateDeviceAutoEntry
        );
        _MainLoopStateDeviceAddEntry(
                MAINLOOP_STATEDEVICE_USB,
                _MainLoop_StateDeviceUSBEntry
        );
        _MainLoopStateDeviceAddEntry(
                MAINLOOP_STATEDEVICE_MEMCARD,
                _MainLoop_StateDeviceMCEntry
        );
        _MainLoopStateDeviceAddEntry(
                MAINLOOP_STATEDEVICE_MMCE,
                _MainLoop_StateDeviceMMCEEntry
        );
        _MainLoopStateDeviceAddEntry(
                MAINLOOP_STATEDEVICE_HDD,
                _MainLoop_StateDeviceHDDEntry
        );
        if (HostFsSupportIsEnabled())
                _MainLoopStateDeviceAddEntry(
                        MAINLOOP_STATEDEVICE_HOSTFS,
                        _MainLoop_StateDeviceHostEntry
                );
        _MainLoop_StateDeviceEntries[
                _MainLoop_StateDeviceEntryCount
        ] = NULL;

        _MainLoop_pStateDeviceScreen->SetEntries(
                _MainLoop_StateDeviceEntries
        );
        _MainLoop_pStateDeviceScreen->SetSelection(0);
        _MainLoop_pStateDeviceScreen->SetText(
                0,
                "Choose quick-save location"
        );
        _MainLoop_pStateDeviceScreen->SetText(
                1,
                "X: choose, save, return"
        );
        _MainLoop_pStateDeviceScreen->SetText(2, "Circle: cancel");
        _MainLoop_pStateDeviceScreen->SetText(
                3,
                "Change later in State Manager"
        );

        _MainLoop_StateDevicePreviousScreen = _MainLoop_pScreen;
        if (_MainLoop_bAudioReady)
        {
                Aud_Setvol(0);
        }

        /* Pause without _MenuEnable(TRUE): entering this one-time chooser
           must not flush SRAM. L2+R2 remains the dedicated menu/SRAM path. */
        _bMenu = TRUE;
        _MainLoopSetScreen((CScreen *)_MainLoop_pStateDeviceScreen);
}

void _MainLoopStateDevicePromptCancel()
{
        if (_MainLoop_pScreen == (CScreen *)_MainLoop_pStateDeviceScreen)
        {
                _MainLoopStateDevicePromptClose();
        }
}

int _MainLoopStateDeviceMenuEvent(
        Uint32 Type,
        Uint32 Parm1,
        void *Parm2)
{
        Bool bOK;

        (void)Parm2;
        if (Type != 1 ||
            Parm1 >= (Uint32)_MainLoop_StateDeviceEntryCount)
        {
                return 0;
        }

        MainLoopStateSetDevice(_MainLoop_StateDeviceMap[Parm1]);
        MainLoopStateSettingsSave();

        MainLoopInfoPrintf(
                1,
                "Saving state slot %d...",
                (int)MainLoopStateGetSlot() + 1
        );
        bOK = _MainLoopSaveState();
        _MainLoopStateMenuRefresh();

        if (!bOK && MainLoopStateGetUnformattedCard() >= 0)
        {
                Int32 iPort = MainLoopStateGetUnformattedCard();

                _MainLoopStateDevicePromptClose();
                _MainLoopMemCardFormatPromptOpen(
                        iPort,
                        MAINLOOP_MEMCARDFORMAT_STATE_SAVE
                );
                return 1;
        }

        _MainLoopStateDevicePromptClose();
        MainLoopStatusPrintf(
                bOK ? 90 : 180,
                "%s",
                MainLoopStateGetLastMessage()
        );
        return 1;
}

static char _MainLoop_MemCardFormatEntry[48];
static char _MainLoop_MemCardFormatCancelEntry[] = "No - Cancel";
static char *_MainLoop_MemCardFormatEntries[] =
{
        _MainLoop_MemCardFormatEntry,
        _MainLoop_MemCardFormatCancelEntry,
        NULL
};
static Int32 _MainLoop_MemCardFormatPort = -1;
static MainLoopMemCardFormatActionE _MainLoop_MemCardFormatAction =
        MAINLOOP_MEMCARDFORMAT_STATE_SAVE;
static CScreen *_MainLoop_MemCardFormatPreviousScreen = NULL;
static Bool _MainLoop_MemCardFormatResumeGame = FALSE;

static void _MainLoopMemCardFormatPromptFinish(CScreen *pNextScreen)
{
        Bool bResumeGame = _MainLoop_MemCardFormatResumeGame;

        if (!pNextScreen ||
            pNextScreen == (CScreen *)_MainLoop_pMemCardFormatScreen)
        {
                pNextScreen = _MainLoop_MemCardFormatPreviousScreen;
        }
        if (!pNextScreen)
        {
                pNextScreen = (CScreen *)_MainLoop_pBrowserScreen;
        }

        _MainLoopInputSuppressUntilRelease();
        _MainLoopSetScreen(pNextScreen);
        _MainLoop_MemCardFormatPreviousScreen = NULL;
        _MainLoop_MemCardFormatPort = -1;
        _MainLoop_MemCardFormatResumeGame = FALSE;

        if (bResumeGame)
        {
                _MenuEnable(FALSE);
        }
}

void _MainLoopMemCardFormatPromptOpen(
        Int32 iPort,
        MainLoopMemCardFormatActionE eAction)
{
        if (!_MainLoop_pMemCardFormatScreen || iPort < 0 || iPort > 1)
        {
                return;
        }

        _MainLoop_MemCardFormatPort = iPort;
        _MainLoop_MemCardFormatAction = eAction;
        _MainLoop_MemCardFormatPreviousScreen = _MainLoop_pScreen;
        _MainLoop_MemCardFormatResumeGame = _bMenu ? FALSE : TRUE;

        snprintf(
                _MainLoop_MemCardFormatEntry,
                sizeof(_MainLoop_MemCardFormatEntry),
                "YES - Format mc%d:",
                (int)iPort
        );
        _MainLoop_pMemCardFormatScreen->SetEntries(
                _MainLoop_MemCardFormatEntries
        );
        /* Destructive action is never the default selection. */
        _MainLoop_pMemCardFormatScreen->SetSelection(1);
        _MainLoop_pMemCardFormatScreen->SetText(
                0,
                iPort == 0
                        ? "mc0: is not formatted"
                        : "mc1: is not formatted"
        );
        _MainLoop_pMemCardFormatScreen->SetText(
                1,
                "FORMATTING ERASES THE ENTIRE CARD"
        );
        _MainLoop_pMemCardFormatScreen->SetText(
                2,
                "Select YES, then press X"
        );
        _MainLoop_pMemCardFormatScreen->SetText(
                3,
                "Circle: cancel safely"
        );

        if (_MainLoop_MemCardFormatResumeGame)
        {
                if (_MainLoop_bAudioReady)
                {
                        Aud_Setvol(0);
                }
                /* Pause without triggering the menu's SRAM-save path. */
                _bMenu = TRUE;
        }
        _MainLoopSetScreen((CScreen *)_MainLoop_pMemCardFormatScreen);
}

void _MainLoopMemCardFormatPromptCancel()
{
        if (_MainLoop_pScreen ==
            (CScreen *)_MainLoop_pMemCardFormatScreen)
        {
                _MainLoopMemCardFormatPromptFinish(NULL);
        }
}

int _MainLoopMemCardFormatMenuEvent(
        Uint32 Type,
        Uint32 Parm1,
        void *Parm2)
{
        Char SaveDirectory[32];
        Bool bOK = FALSE;
        CScreen *pNextScreen = NULL;
        Int32 iPort = _MainLoop_MemCardFormatPort;

        (void)Parm2;
        if (Type != 1 || iPort < 0 || iPort > 1)
        {
                return 0;
        }

        if (Parm1 != 0)
        {
                _MainLoopMemCardFormatPromptCancel();
                return 1;
        }

        MainLoopInfoPrintf(1, "Formatting mc%d:...", (int)iPort);
        if (!MemCardFormat(iPort))
        {
                MainLoopStatusPrintf(
                        180,
                        "Could not format mc%d:.",
                        (int)iPort
                );
                _MainLoop_pMemCardFormatScreen->SetText(
                        3,
                        "Format failed - Circle: cancel"
                );
                return 1;
        }

        snprintf(
                SaveDirectory,
                sizeof(SaveDirectory),
                "mc%d:/SNESticle",
                (int)iPort
        );
        MemCardCreateSave(
                SaveDirectory,
                _MainLoop_SaveTitle,
                TRUE
        );

        switch (_MainLoop_MemCardFormatAction)
        {
                case MAINLOOP_MEMCARDFORMAT_STATE_SAVE:
                        MainLoopStateSettingsSave();
                        bOK = _MainLoopSaveState();
                        _MainLoopStateMenuRefresh();
                        break;

                case MAINLOOP_MEMCARDFORMAT_SRAM_SAVE:
                        bOK = _MainLoopSaveSRAM(TRUE);
                        if (bOK)
                        {
                                _MainLoop_SRAMUpdated = FALSE;
                        }
                        break;

                case MAINLOOP_MEMCARDFORMAT_BROWSE:
                        _MainLoop_pStateBrowserScreen->SetDir(
                                iPort == 0
                                        ? "mc0:/SNESticle/"
                                        : "mc1:/SNESticle/"
                        );
                        pNextScreen =
                                (CScreen *)_MainLoop_pStateBrowserScreen;
                        bOK = TRUE;
                        break;
        }

        _MainLoopMemCardFormatPromptFinish(pNextScreen);
        MainLoopStatusPrintf(
                bOK ? 120 : 180,
                "%s",
                _MainLoop_MemCardFormatAction ==
                        MAINLOOP_MEMCARDFORMAT_STATE_SAVE
                        ? MainLoopStateGetLastMessage()
                        : (bOK
                           ? "Memory card formatted."
                           : "Memory card formatted, but save failed.")
        );
        return 1;
}

const char *_MainLoopMenuEntries[]=
{
        (char *)"Return to PS2 Browser",
        (char *)"Launch mc?:/BOOT/BOOT.ELF",
        (char *)"Copy host: -> mc0:",
        (char *)"Copy mc0: -> mc1:",
        (char *)"Copy mc1: -> mc0:",
        (char *)"Copy mc0: -> host:",
        (char *)"Dump memory -> host:",
        (char *)"Add PSX CD to mc0:title.db",
        (char *)"Dump mc0:title.db -> tty0:",
        (char *)"Copy rom0:libsd -> host:",
        (char *)"Power Off PS2",
        _MainLoopSnesInputEntry,
        _MainLoopSnesRomFormatEntry,
        "Scan Barcode",
        NULL
};

char *_MainLoop_pInstallFiles[] =
{
        (char *)"BOOT.ELF", (char *)"BOOT.ELF",
        (char *)"TITLE.DB", (char *)"TITLE.DB",
        (char *)"ICON.SYS", (char *)"ICON.SYS",
        (char *)"PS2IP.IRX", (char *)"PS2IP.IRX",
        (char *)"PS2IPS.IRX", (char *)"PS2IPS.IRX",
        (char *)"PS2LINK.IRX", (char *)"PS2LINK.IRX",
        (char *)"PS2SMAP.IRX", (char *)"PS2SMAP.IRX",
        (char *)"CDVD.IRX", (char *)"CDVD.IRX",
        (char *)"SJPCM2.IRX", (char *)"SJPCM2.IRX",
        (char *)"MCSAVE.IRX", (char *)"MCSAVE.IRX",
        (char *)"NETPLAY.IRX", (char *)"NETPLAY.IRX",
        NULL
};
