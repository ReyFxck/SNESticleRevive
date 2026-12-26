// Compare batched GO polling against each original CPU boundary, including
// pending ROM/RAM operations, cache state, negative debt and clock switches.
#include "types.h"
#include "sndbglog.h"
#define private public
#include "sngsu.h"
#undef private
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <new>
#include <type_traits>
#include <cstdlib>

extern "C" void DLog(const char *, ...) {}
#if SNDBG_DEEP
Uint32 g_DbgCapturePendingReasons = 0;
#endif
static Uint32 rng = 0x861234ab;
static Uint32 rnd()
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}

int main()
{
    static_assert(std::is_trivially_copyable<SNGSU>::value, "fixture needs copyable state");
    unsigned stop[3] = {}, noStop = 0;
    unsigned goClampStop = 0, goClampRunning = 0, goDebtStop = 0;
    for (unsigned n = 0; n < 100000; ++n)
    {
        Uint8 rom[1024], ram[513], other[513];
        for (auto &v : rom) v = (Uint8)rnd();
        for (auto &v : ram) v = (Uint8)rnd();
        // Mix random programs with timed NOP stretches and IRQ STOP
        // precisely distributed across the three different boundaries.
        if ((n & 3) != 0)
        {
            memset(rom, 1, sizeof(rom));
            rom[rnd() % 300] = 0;
        }
        memcpy(other, ram, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &a = *new(storage) SNGSU();
        a.SetMemory(rom, n & 8 ? 1024 : 1009, ram, n & 16 ? 512 : 513);
        a.SetVersion(n & 32 ? 1 : 4);
        a.Reset();
        a.m_CLSR = rnd() & 1;
        a.m_LastClockSelect = rnd() & 1;
        a.m_MasterClockRemainder = rnd() & 1;
        a.m_nCycleBudget = -(Int32)(rnd() % 150);
        a.m_CFGR = (Uint8)rnd();
        a.m_R[15] = 0x8000;
        a.m_CBR = 0x8000;
        for (int i = 0; i < 15; ++i) a.m_R[i] = (Uint16)rnd();
        a.m_PBR = n % 8 == 0 ? 0x70 : 0;
#if SNGSU_BOUND_CODE
        a.BindProgramBank();
#endif
        a.m_bGo = TRUE;
        a.m_PipelineFetchClocks = 1 + rnd() % 6;
        a.m_RomPendingBank = 0;
        a.m_RomPendingAddr = (Uint16)rnd();
        a.m_RomDelay = rnd() % 7;
        a.m_bRomRead = a.m_RomDelay != 0;
        a.m_RamDelay = rnd() % 7;
        a.m_RamBufValid = a.m_RamDelay != 0;
        a.m_RamPendingAddr = rnd() % 1024;
        a.m_RamPendingData = (Uint8)rnd();
        a.m_SCMR = (Uint8)rnd();
        a.m_POR = (Uint8)(rnd() & 31);
        a.m_Color = (Uint8)rnd();
        for (auto &v : a.m_PixFlags) v = (Uint8)rnd();
        for (auto &v : a.m_PixOffset) v = (Uint16)(rnd() & 8191);
        for (auto &row : a.m_PixColor) for (auto &v : row) v = (Uint8)rnd();
        alignas(SNGSU) Uint8 storageB[sizeof(SNGSU)] = {};
        SNGSU &b = *new(storageB) SNGSU();
        memcpy(&b, &a, sizeof(a));
        b.m_pRam = other;
        b.m_pRamFast = a.m_pRamFast ? other : NULL;
#if SNGSU_BOUND_CODE
        b.BindProgramBank();
#endif
        // Include odd master-clock boundaries, with no duplicate CLSR division.
        const Int32 periods[3] = {24 + (Int32)(rnd() % 9),
                                  12 + (Int32)(rnd() % 9),
                                  18 + (Int32)(rnd() % 9)};
        const Int32 loops = 1 + rnd() % 24;
        const Int32 first = (n & 3) == 0 ? 0 : rnd() % 3;
        const Int32 count = (n & 3) == 0 ? loops * 3 : 1 + rnd() % (loops * 3);
        Int32 spanMaster = 0;
        for (Int32 i = 0; i < count; ++i)
            spanMaster += periods[(first + i) % 3];
        // Fused debt + line-end clamp: reference advances debt then
        // each opcode with the cumulative advance capped, breaking
        // after the opcode whose sync first observes STOP -- the
        // one-opcode fallback the batch must match, IRQ included.
        const Int32 debt = (n & 3) == 0 ? 0 : (Int32)(rnd() % 200);
        const Int32 cap = (n & 3) == 0 || (n & 2) ? -1 : (n & 4) ?
            debt + spanMaster - (Int32)(rnd() % 80) :
            (Int32)(rnd() % (unsigned)(debt + spanMaster + 50));
        Int32 nominal = 0;
        auto advanceCapped = [&](Int32 clocks) {
            Int32 run = clocks;
            if (cap >= 0)
            {
                run = cap - nominal;
                if (run > clocks) run = clocks;
                if (run < 0) run = 0;
            }
            nominal += clocks;
            a.RunMasterCycles(run);
        };
        advanceCapped(debt);
        Int32 expected = 0;
        while (expected < count)
        {
            advanceCapped(periods[(first + expected) % 3]);
            ++expected;
            if (!a.IsRunning()) break;
        }
        const Int32 actual = (n & 3) == 0 ?
            b.RunGoPollBatch(loops, periods[0], periods[1], periods[2]) :
            b.RunGoPollSpan(count, first, periods[0], periods[1], periods[2],
                            n & 4 ? spanMaster : -1, debt, cap);
        if (actual != expected ||
            memcmp(&a, &b, offsetof(SNGSU, m_pRom)) ||
            memcmp(ram, other, sizeof(ram)))
        {
            fprintf(stderr, "batch mismatch case %u expected=%d actual=%d\n", n, expected, actual);
            return 1;
        }
        const bool clamped = cap >= 0 && cap < debt + spanMaster;
        if (a.IsRunning()) { ++noStop; if (clamped) ++goClampRunning; }
        else {
            ++stop[(first + expected - 1) % 3];
            if (clamped) ++goClampStop;
            if (debt > 0 && expected == 1) ++goDebtStop;
        }
    }
    printf("PASS: 100000 exact GSU full/partial poll span states; STOP LDA/AND/BNE=%u/%u/%u; running=%u clamp-stop=%u clamp-running=%u debt-first-op-stop=%u\n",
           stop[0], stop[1], stop[2], noStop,
           goClampStop, goClampRunning, goDebtStop);
    if (!(stop[0] && stop[1] && stop[2] && noStop &&
          goClampStop && goClampRunning && goDebtStop)) return 1;
    // BIT $3030 poll: reference splits each BIT at its low-byte read
    // (GO observation) and high-byte read, exactly like the two traps.
    unsigned bitStop = 0, bitRunning = 0, bitObservedGoStop = 0;
    unsigned bitClampStop = 0, bitClampRunning = 0, bitClampGoStop = 0;
    for (unsigned n = 0; n < 100000; ++n)
    {
        Uint8 rom[1024], ram[513], other[513];
        for (auto &v : rom) v = (Uint8)rnd();
        for (auto &v : ram) v = (Uint8)rnd();
        if ((n & 3) != 0)
        {
            memset(rom, 1, sizeof(rom));
            rom[rnd() % 300] = 0;
        }
        memcpy(other, ram, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &a = *new(storage) SNGSU();
        a.SetMemory(rom, n & 8 ? 1024 : 1009, ram, n & 16 ? 512 : 513);
        a.SetVersion(n & 32 ? 1 : 4);
        a.Reset();
        a.m_CLSR = rnd() & 1;
        a.m_LastClockSelect = rnd() & 1;
        a.m_MasterClockRemainder = rnd() & 1;
        a.m_nCycleBudget = -(Int32)(rnd() % 150);
        a.m_CFGR = (Uint8)(rnd() | 0x80); // BIT batch requires IRQ masked
        a.m_R[15] = 0x8000;
        a.m_CBR = 0x8000;
        for (int i = 0; i < 15; ++i) a.m_R[i] = (Uint16)rnd();
        a.m_PBR = n % 8 == 0 ? 0x70 : 0;
#if SNGSU_BOUND_CODE
        a.BindProgramBank();
#endif
        a.m_bGo = TRUE;
        a.m_PipelineFetchClocks = 1 + rnd() % 6;
        a.m_RomPendingBank = 0;
        a.m_RomPendingAddr = (Uint16)rnd();
        a.m_RomDelay = rnd() % 7;
        a.m_bRomRead = a.m_RomDelay != 0;
        a.m_RamDelay = rnd() % 7;
        a.m_RamBufValid = a.m_RamDelay != 0;
        a.m_RamPendingAddr = rnd() % 1024;
        a.m_RamPendingData = (Uint8)rnd();
        a.m_SCMR = (Uint8)rnd();
        a.m_POR = (Uint8)(rnd() & 31);
        a.m_Color = (Uint8)rnd();
        for (auto &v : a.m_PixFlags) v = (Uint8)rnd();
        for (auto &v : a.m_PixOffset) v = (Uint16)(rnd() & 8191);
        for (auto &row : a.m_PixColor) for (auto &v : row) v = (Uint8)rnd();
        alignas(SNGSU) Uint8 storageB[sizeof(SNGSU)] = {};
        SNGSU &b = *new(storageB) SNGSU();
        memcpy(&b, &a, sizeof(a));
        b.m_pRam = other;
        b.m_pRamFast = a.m_pRamFast ? other : NULL;
#if SNGSU_BOUND_CODE
        b.BindProgramBank();
#endif
        const Int32 lda = 18 + (Int32)(rnd() % 9);
        const Int32 bit = 30 + (Int32)(rnd() % 13);
        const Int32 branch = 16 + (Int32)(rnd() % 9);
        const Int32 io = (n & 1) ? 8 : 6;
        const Int32 first = (Int32)(rnd() % 3);
        // Ops ending on a BIT: first=0 -> 2,4,6..; 1 -> 1,3,5..; 2 -> 2,4,6..
        const Int32 pairs = 1 + (Int32)(rnd() % 12);
        const Int32 count = first == 1 ? pairs * 2 - 1 : pairs * 2;
        auto opCost = [&](Int32 op) {
            return op == 0 ? lda : (op & 1) ? bit : branch;
        };
        Int32 spanMaster = 0;
        for (Int32 i = 0; i < count; ++i) spanMaster += opCost(first + i);
        // Fused lazy-sync debt prefix: reference pays it as its own
        // slice before the poll ops, batch folds it into the span.
        // Line-end clamp: cap bounds the GSU advance (debt included)
        // while the CPU consumes the whole span, exactly like trap
        // syncs clamped to the line limit. cap < 0 means no clamp.
        const Int32 debt = (Int32)(rnd() % 200);
        const Int32 cap = (n & 2) ? -1 : (n & 4) ?
            debt + spanMaster - (Int32)(rnd() % 80) :
            (Int32)(rnd() % (unsigned)(debt + spanMaster + 50));
        Int32 nominal = 0;
        auto advanceCapped = [&](Int32 clocks) {
            Int32 run = clocks;
            if (cap >= 0)
            {
                run = cap - nominal;
                if (run > clocks) run = clocks;
                if (run < 0) run = 0;
            }
            nominal += clocks;
            a.RunMasterCycles(run);
        };
        advanceCapped(debt);
        Int32 expectedElapsed = 0;
        Bool expectedGo = TRUE;
        for (Int32 i = 0; i < count; ++i)
        {
            const Int32 op = first + i;
            if (op & 1)
            {
                advanceCapped(bit - io);
                expectedElapsed += bit - io;
                expectedGo = a.IsRunning();
                advanceCapped(io);
                expectedElapsed += io;
                if (!expectedGo) break;
            }
            else
            {
                advanceCapped(opCost(op));
                expectedElapsed += opCost(op);
            }
        }
        Bool actualGo = FALSE;
        const Int32 actualElapsed = b.RunBitPollSpan(
            count, first, lda, bit, branch, io, spanMaster, &actualGo, debt,
            cap);
        if (actualElapsed != expectedElapsed || actualGo != expectedGo ||
            memcmp(&a, &b, offsetof(SNGSU, m_pRom)) ||
            memcmp(ram, other, sizeof(ram)))
        {
            fprintf(stderr,
                    "bit batch mismatch case %u first=%d count=%d "
                    "expected=%d/%d actual=%d/%d\n",
                    n, first, count, expectedElapsed, (int)expectedGo,
                    actualElapsed, (int)actualGo);
            return 1;
        }
        const bool clamped = cap >= 0 && cap < debt + spanMaster;
        if (!expectedGo) { ++bitStop; if (clamped) ++bitClampStop; }
        else if (a.IsRunning()) { ++bitRunning; if (clamped) ++bitClampRunning; }
        else { ++bitObservedGoStop; if (clamped) ++bitClampGoStop; }
    }
    printf("PASS: 100000 exact GSU BIT poll span states; "
           "STOP-observed=%u running=%u observed-go-then-stop=%u "
           "clamp-stop=%u clamp-running=%u clamp-go-stop=%u\n",
           bitStop, bitRunning, bitObservedGoStop,
           bitClampStop, bitClampRunning, bitClampGoStop);
    if (!(bitStop && bitRunning && bitObservedGoStop &&
          bitClampStop && bitClampRunning && bitClampGoStop)) return 1;
    return 0;
}
