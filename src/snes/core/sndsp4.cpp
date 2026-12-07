/* GPL-3.0-or-later. SNESticle Revive DSP-4 bus adapter.
 * HLE implementation: StackBlender LLC, see dsp4/Dsp4.cpp and NOTICE.
 * No original ROM or firmware is included or loaded.
 */
#include "sndsp4.h"

void SNDSP4::Reset() { chip.reset(); }
void SNDSP4::WriteData(Uint32, Uint8 data) { chip.writeData(data); }
Uint8 SNDSP4::ReadData(Uint32) { return chip.readData(); }
Uint8 SNDSP4::ReadStatus(Uint32) { return chip.readStatus(); }
