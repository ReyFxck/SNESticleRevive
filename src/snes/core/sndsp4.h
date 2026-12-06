/* NEC uPD7725 adapter for DSP-4 cartridges. See sndsp4.cpp for attribution. */
#ifndef _SNDSP4_H
#define _SNDSP4_H
#include "types.h"
#include "sndsp.h"

class SNDSP4 : public ISNDSP
{
public:
    enum { ProgramBytes = 6144, DataBytes = 2048, FirmwareBytes = 8192 };
    SNDSP4();
    static bool IsKnownFirmware(const Uint8 *bytes, Uint32 size);
    bool LoadFirmware(const Uint8 *bytes, Uint32 size);
    void UnloadFirmware();
    bool HasFirmware() const { return loaded; }
    void SetPAL(bool pal);
    void Reset();
    void RunMasterCycles(Uint32 clocks);
    void WriteData(Uint32 addr, Uint8 data);
    Uint8 ReadData(Uint32 addr);
    Uint8 ReadStatus(Uint32 addr);

    // Diagnostic counters are cumulative from reset, not state.
    Uint32 Instructions() const { return instructions; }
    Uint32 IdleInstructions() const { return idle; }
    Uint32 FirmwareCRC() const { return crc; }

private:
    struct Flag {
        bool ov0, ov1, z, c, s0, s1;
    };
    struct Status {
        bool p0, p1, ei, sic, soc, drc, dma, drs, usf0, usf1, rqm;
        bool siack, soack;
        operator Uint32() const {
            return p0 | p1 << 1 | ei << 7 | sic << 8 | soc << 9 | drc << 10 |
                dma << 11 | (drs && !drc) << 12 | usf0 << 13 | usf1 << 14 | rqm << 15;
        }
        Status& operator=(Uint16 v) {
            p0=v&1; p1=v&2; ei=v&0x80; sic=v&0x100; soc=v&0x200;
            drc=v&0x400; dma=v&0x800; drs=v&0x1000; usf0=v&0x2000;
            usf1=v&0x4000; rqm=v&0x8000; return *this;
        }
    };
    struct Registers {
        Uint16 stack[16], pc, rp, dp, sp, si, so, k, l, m, n, a, b, tr, trb, dr;
        Status sr;
    } regs;
    struct { Flag a, b; } flags;
    Uint32 programROM[2048];
    Uint16 dataROM[1024], dataRAM[256];
    Uint32 phase, numerator, denominator, instructions, idle, crc;
    bool loaded;
    void exec();
    void execOP(Uint32 opcode);
    void execRT(Uint32 opcode);
    void execJP(Uint32 opcode);
    void execLD(Uint32 opcode);
};
#endif
