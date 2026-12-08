/* GPL-3.0-or-later. Self-contained DSP-4 bus adapter. */
#ifndef _SNDSP4_H
#define _SNDSP4_H
#include "types.h"
#include "sndsp.h"
#include "dsp4/Dsp4.h"

class SNDSP4 : public ISNDSP
{
public:
    static constexpr size_t StateBytes = dsp4::Dsp4::StateBytes;
    bool SaveState(Uint8 *data, size_t bytes) const { return chip.saveState(data, bytes); }
    bool RestoreState(const Uint8 *data, size_t bytes) { return chip.loadState(data, bytes); }
    void Reset();
    void WriteData(Uint32 addr, Uint8 data);
    Uint8 ReadData(Uint32 addr);
    Uint8 ReadStatus(Uint32 addr);
#if defined(SNDBG_LOG) && SNDBG_LOG
    void ReportDebug();
#endif
private:
    dsp4::Dsp4 chip;
};
#endif
