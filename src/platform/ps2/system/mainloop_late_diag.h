#ifndef MAINLOOP_LATE_DIAG_H
#define MAINLOOP_LATE_DIAG_H
#include "types.h"
// Each sample pairs start-to-start interval with the preceding iteration.
// Unsigned subtraction permits one counter wrap. IRQs are observational only.
struct MainLoopLateDiagT {
    Uint32 Late, WorkOver, WorkUnder, ReportCross, IRQMultiple, IRQInvalid;
    Uint32 CoreOver, FrontOver, CoreInvalid;
    Uint32 ReportMax;
    Uint64 ReportTotal;
    void Add(Uint32 interval, Uint32 budget, Uint32 work, Uint32 report,
             Uint32 irqDelta, Uint32 core = 0) {
        ReportTotal += report;
        if (report > ReportMax) ReportMax = report;
        if (interval <= budget + budget / 2) return;
        ++Late;
        // Core excludes report work. Attribute a missed deadline only when
        // these nested measurements are consistent.
        if (core > work || report > work - core) ++CoreInvalid;
        else if (core > budget) ++CoreOver;
        else if (work - report > budget) ++FrontOver;
        if (work > budget) {
            ++WorkOver;
            if (report <= work && work - report <= budget) ++ReportCross;
        } else ++WorkUnder;
        if (irqDelta > 16) ++IRQInvalid;
        else if (irqDelta > 1) ++IRQMultiple;
    }
};
#endif
