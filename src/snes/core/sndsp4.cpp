/* GPL-3.0-or-later. SNESticle Revive DSP-4 bus adapter.
 * HLE implementation: StackBlender LLC, see dsp4/Dsp4.cpp and NOTICE.
 * No original ROM or firmware is included or loaded.
 */
#include "sndsp4.h"

void SNDSP4::Reset() { chip.reset(); }
void SNDSP4::WriteData(Uint32, Uint8 data) { chip.writeData(data); }
Uint8 SNDSP4::ReadData(Uint32) { return chip.readData(); }
Uint8 SNDSP4::ReadStatus(Uint32) { return chip.readStatus(); }

#if defined(SNDBG_LOG) && SNDBG_LOG
#include "sndbglog.h"
void SNDSP4::ReportDebug()
{
    const auto d = chip.takeDebugCounters();
    DLog("[snes-dsp4-protocol] cmd00/01/03/06/07/08/09/0A/0B/11/14=%u/%u/%u/%u/%u/%u/%u/%u/%u/%u/%u unknown=%u read-while-input=%u write-while-output=%u",
        (unsigned)d.commands[0], (unsigned)d.commands[1], (unsigned)d.commands[3],
        (unsigned)d.commands[6], (unsigned)d.commands[7], (unsigned)d.commands[8],
        (unsigned)d.commands[9], (unsigned)d.commands[10], (unsigned)d.commands[11],
        (unsigned)d.commands[17], (unsigned)d.commands[20], (unsigned)d.unknown,
        (unsigned)d.readWhileInput, (unsigned)d.writeWhileOutput);
    DLog("[snes-dsp4-sprites] vehicle-clip-raised=%u mask-candidates=%u budget-rejected=%u hidden-by-clip=%u extra-hidden=%u extra-mask=%u oam-overflow=%u vehicle-lift=%u vehicle-entries/budget-hidden/clip-hidden=%u/%u/%u",
        (unsigned)d.vehicleClipRaised, (unsigned)d.spriteMaskCandidates,
        (unsigned)d.spriteBudgetRejected, (unsigned)d.spriteHiddenByClip,
        (unsigned)d.vehicleExtraHidden, (unsigned)d.vehicleExtraMask, (unsigned)d.oamOverflow, (unsigned)d.vehicleLift,
        (unsigned)d.vehicleEntries, (unsigned)d.vehicleBudgetRejected, (unsigned)d.vehicleHidden);
}
#endif
