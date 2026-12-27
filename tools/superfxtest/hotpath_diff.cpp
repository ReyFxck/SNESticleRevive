// Deterministic differential fixture. Build with either GSU implementation.
// No commercial ROM is required. Intended for host-side validation only.
#include "types.h"
#include "sndbglog.h"
#define private public
#include "sngsu.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include <new>
#include <chrono>
#include <initializer_list>

extern "C" void DLog(const char *, ...) {}
#if SNDBG_DEEP
Uint32 g_DbgCapturePendingReasons = 0;
#endif

static Uint32 rng = 0x3175a29b;
static Uint32 next()
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}

static Uint64 hash = 14695981039346656037ULL;
static bool guestStateOnly = false;
static void digest(const void *p, size_t size)
{
    const Uint8 *bytes = static_cast<const Uint8 *>(p);
    for (size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
}

static void state(const SNGSU &g, const Uint8 *ram, size_t n)
{
    // Canonical fields, independent of compiler padding and host-only layout.
#define FIELD(f) digest(&g.f, sizeof(g.f))
    FIELD(m_R);
#if SNGSU_LAZY_ZS
    const Bool z = g.FlagZ(), sign = g.FlagS();
#else
    const Bool z = g.m_bZ, sign = g.m_bS;
#endif
    digest(&z, sizeof(z)); FIELD(m_bCY); digest(&sign, sizeof(sign));
    FIELD(m_bOV); FIELD(m_bGo);
    FIELD(m_bRomRead); FIELD(m_bAlt1); FIELD(m_bAlt2);
    FIELD(m_bIL); FIELD(m_bIH); FIELD(m_bB);
    FIELD(m_bIrq); FIELD(m_Sreg); FIELD(m_Dreg);
    FIELD(m_PBR); FIELD(m_ROMBR); FIELD(m_RAMBR);
    FIELD(m_CFGR); FIELD(m_SCBR); FIELD(m_CLSR);
    FIELD(m_SCMR); FIELD(m_VCR); FIELD(m_ConfigVCR);
    FIELD(m_CBR); FIELD(m_RomBuffer); FIELD(m_RomBufValid);
    FIELD(m_RomPendingBank); FIELD(m_RomPendingAddr); {const Int32 normalized=(Int32)g.m_RomDelay; digest(&normalized,sizeof(normalized));}
    FIELD(m_RamBufValid); FIELD(m_RamPendingAddr); FIELD(m_RamPendingData);
    {const Int32 normalized=(Int32)g.m_RamDelay; digest(&normalized,sizeof(normalized));} FIELD(m_PipelineFetchClocks); FIELD(m_LastStepClocks);
    FIELD(m_nCycleBudget); FIELD(m_LastClockSelect); FIELD(m_MasterClockRemainder);
    // Retirement/watchdog counters exist for diagnostics only. Retain them
    // for same-mode A/B tests; omit them when comparing build modes.
    if (!guestStateOnly) { FIELD(m_Runaway); FIELD(m_WatchdogReported); }
    FIELD(m_Pipeline);
    FIELD(m_PCModified); FIELD(m_LastRamAddr); FIELD(m_Color);
    FIELD(m_POR); FIELD(m_PixColor); FIELD(m_PixFlags);
    FIELD(m_PixOffset); FIELD(m_Cache); FIELD(m_CacheValid);
#if SNDBG_LOG
    if (!guestStateOnly) { FIELD(m_Diag); }
#endif
#undef FIELD
    digest(ram, n);
}

static void compareFixture()
{
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (unsigned revision : {1u, 4u})
    for (unsigned speed = 0; speed < 2; ++speed)
    for (unsigned prefix = 0; prefix < 8; ++prefix)
    for (unsigned op = 0; op < 256; ++op)
    for (unsigned trial = 0; trial < 4; ++trial)
    {
        for (auto &v : rom) v = (Uint8)next();
        for (auto &v : ram) v = (Uint8)next();
        alignas(SNGSU) unsigned char storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        const Uint32 romSize = trial & 1 ? 1009 : sizeof(rom);
        const Uint32 ramSize = trial & 1 ? 509 : sizeof(ram);
        g.SetMemory(rom, romSize, ram, ramSize);
        g.SetVersion((Uint8)revision);
        g.Reset();
        for (auto &v : g.m_R) v = (Uint16)next();
        g.m_R[15] = (Uint16)(0x8000 + (next() & 0x1ff));
        g.m_CBR = trial == 3 ? 0 : 0x8000;
        g.m_PBR = (Uint8)(trial == 2 ? 0x70 : (next() & 0x7f));
#if SNGSU_BOUND_CODE
        g.BindProgramBank();
#endif
        g.m_CacheValid = next();
        for (auto &v : g.m_Cache) v = (Uint8)next();
        g.m_bGo = TRUE;
        g.m_CLSR = (Uint8)speed;
        g.m_CFGR = (Uint8)next();
        g.m_SCMR = (Uint8)next();
        g.m_SCBR = (Uint8)next();
        g.m_POR = (Uint8)(next() & 31);
        g.m_Color = (Uint8)next();
        g.m_bAlt1 = prefix & 1;
        g.m_bAlt2 = (prefix >> 1) & 1;
        g.m_bB = (prefix >> 2) & 1;
        g.m_Sreg = (Uint8)(next() & 15);
        g.m_Dreg = (Uint8)(next() & 15);
        const Bool z = next() & 1, sign = next() & 1;
#if SNGSU_LAZY_ZS
        g.WriteZS(z, sign);
#else
        g.m_bZ = z; g.m_bS = sign;
#endif
        g.m_bCY = next() & 1; g.m_bOV = next() & 1;
        g.m_ROMBR = (Uint8)(next() & 127);
        g.m_RAMBR = next() & 1;
        g.m_PixOffset[0] = next() & 8191;
        g.m_PixOffset[1] = next() & 8191;
        g.m_PixFlags[0] = (Uint8)next();
        g.m_PixFlags[1] = (Uint8)next();
        for (auto &row : g.m_PixColor) for (auto &v : row) v = (Uint8)next();
        g.UpdateRomBuffer();
        g.m_RomDelay = next() % 7;
        g.m_RamBufValid = TRUE;
        g.m_RamDelay = 1 + next() % 6;
        g.m_RamPendingAddr = next() & 0x1ffff;
        g.m_RamPendingData = (Uint8)next();
        g.m_Pipeline = (Uint8)op;
        g.m_PipelineFetchClocks = 1 + next() % 6;
        // One instruction with exact timing/overshoot, then more slices
        // to cover delay slots, cache misses, STOP and pending writes.
        g.RunCycles(1);
        state(g, ram, ramSize);
        for (unsigned i = 0; i < 8; ++i)
        {
            g.RunMasterCycles(1 + next() % 50);
            state(g, ram, ramSize);
        }
        ++cases;
    }
    printf("differential: %u opcode/prefix/clock/revision cases, %u snapshots, %016llx\n",
           cases, cases * 9, (unsigned long long)hash);
}

// Force the register-only span entry; the normal random fixture starts
// with pending bus events, which can hide errors in a no-event backend.
static void compareRegisterSpans()
{
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (unsigned speed = 0; speed < 2; ++speed)
    for (unsigned prefix = 0; prefix < 8; ++prefix)
    for (unsigned op = 0; op < 256; ++op)
    for (unsigned trial = 0; trial < 8; ++trial)
    {
        for (auto &v : rom) v = (Uint8)next();
        memset(ram, 0, sizeof(ram));
        SNGSU g;
        g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
        g.Reset();
        for (auto &v : g.m_R) v = (Uint16)next();
        g.m_R[15] = (Uint16)(0x8000 + (next() & 0x1ff));
        g.m_CBR = (trial & 1) ? 0 : 0x8000;
        g.m_PBR = 0;
        g.BindProgramBank();
        g.m_CacheValid = (trial & 2) ? 0xffffffffu : next();
        for (auto &v : g.m_Cache) v = (Uint8)next();
        g.m_CLSR = speed;
        g.m_bGo = TRUE;
        g.m_bAlt1 = prefix & 1; g.m_bAlt2 = (prefix >> 1) & 1; g.m_bB = (prefix >> 2) & 1;
        g.m_Sreg = next() & 15; g.m_Dreg = next() & 15;
        g.m_bCY = next() & 1; g.m_bOV = next() & 1;
        g.WriteZS(next() & 1, next() & 1);
        g.m_Pipeline = (Uint8)op;
        g.m_PipelineFetchClocks = (trial & 1) ? 6 - speed : 2 - speed;
        g.m_RomDelay = g.m_RamDelay = 0;
        g.RunCycles(4 + next() % 48);
        state(g, ram, sizeof(ram));
        for (unsigned slice = 0; slice < 3; ++slice)
        {
            g.RunMasterCycles(1 + next() % 51);
            state(g, ram, sizeof(ram));
        }
        ++cases;
    }
    printf("register spans: %u cases, %u snapshots, %016llx\n",
           cases, cases * 4, (unsigned long long)hash);
}

static void comparePixelAddr()
{
    // Independent arithmetic formula, including the OBJ override.
    SNGSU g; g.Reset();
    for (unsigned mode = 0; mode < 4; ++mode)
    for (unsigned height = 0; height < 4; ++height)
    for (unsigned obj = 0; obj < 2; ++obj)
    for (unsigned x = 0; x < 256; ++x)
    for (unsigned y = 0; y < 256; ++y)
    {
        // Address is already exercised by the memory fixture; compute
        // all tile cases via an equivalent single PLOT flush below.
        // Avoid accessing private inline methods across translation units.
        if ((x & 7) || (y & 7)) continue;
        g.m_SCMR = mode | ((height & 1) << 2) | ((height & 2) << 4);
        g.m_POR = obj ? 16 : 0;
        g.m_SCBR = (x ^ y) & 255;
        g.m_PixOffset[0] = (y << 5) | (x >> 3);
        g.m_PixFlags[0] = 255;
        memset(g.m_PixColor[0], 0xff, 8);
        g.m_RomDelay = g.m_RamDelay = 0;
        g.PixFlush(0);
        const unsigned bpp = mode == 0 ? 2 : mode == 3 ? 8 : 4;
        const unsigned ht = obj ? 3 : height;
        const unsigned tile = ht != 3 ? (x / 8) * (16 + ht * 4) + y / 8
          : (y / 128) * 512 + (x / 128) * 256 + ((y / 8) % 16) * 16 + (x / 8) % 16;
        const unsigned last = bpp - 1;
        const unsigned expected = tile * 8 * bpp + (g.m_SCBR * 1024u) + (last / 2) * 16 + last % 2;
        if (g.m_RamPendingAddr != expected) { fprintf(stderr,"pixel address mismatch\n"); abort(); }
    }
    puts("pixel address: 32768 tile origins, all layouts, PASS");
}

// Compare buffer writes and pixel caches across all coverage masks,
// both clock selects, all SCMR modes, and null/tiny/irregular RAM.
static void compareMemory()
{
    Uint8 rom[1024], ram[1024];
    const Uint32 sizes[] = {0, 1, 2, 3, 509, 512, 1009, 1024};
    unsigned count = 0;
    for (unsigned mode = 0; mode < 4; ++mode)
    for (unsigned speed = 0; speed < 2; ++speed)
    for (Uint32 size : sizes)
    for (unsigned flags = 0; flags < 256; ++flags)
    {
        for (auto &v : rom) v = (Uint8)next();
        for (auto &v : ram) v = (Uint8)next();
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), size ? ram : nullptr, size);
        g.Reset();
        g.m_CLSR = (Uint8)speed;
        g.m_SCMR = (Uint8)((next() & ~3u) | mode);
        g.m_POR = (Uint8)(next() & 31);
        g.m_SCBR = (Uint8)next();
        g.m_RAMBR = next() & 1;
        g.m_RomPendingAddr = (Uint16)next();
        g.m_RomDelay = next() % 7;
        g.m_bRomRead = g.m_RomDelay != 0;
        g.m_RamDelay = next() % 7;
        g.m_RamBufValid = g.m_RamDelay != 0;
        g.m_RamPendingAddr = next();
        g.m_RamPendingData = (Uint8)next();
        g.m_PixFlags[0] = flags;
        g.m_PixFlags[1] = 255 - flags;
        g.m_PixOffset[0] = next() & 8191;
        g.m_PixOffset[1] = next() & 8191;
        for (auto &row : g.m_PixColor) for (auto &v : row) v = (Uint8)next();
        g.PixFlushAll();
        state(g, ram, sizeof(ram));
        Uint16 address = (Uint16)next();
        g.RamWriteWord(address, (Uint16)next());
        state(g, ram, sizeof(ram));
        const Uint16 value = g.RamReadWord(address);
        digest(&value, sizeof(value));
        state(g, ram, sizeof(ram));
        ++count;
    }
    printf("memory: %u pixel/word cases, %u state snapshots, %016llx\n",
           count, count * 3, (unsigned long long)hash);
}

static void compareOperandEdges()
{
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (unsigned speed : {0u, 1u})
    for (unsigned mode : {0u, 1u, 2u, 3u})
    for (unsigned reg = 0; reg < 16; ++reg)
    for (unsigned off : {0u, 13u, 14u, 15u, 16u, 30u, 31u, 510u, 511u, 512u, 65535u})
    for (unsigned valid : {0u, 1u, 3u, 0x80000000u, 0xffffffffu})
    for (unsigned bank : {0u, 0x70u})
    for (unsigned opcode : {0xa0u, 0xf0u})
    for (unsigned events : {0u, 1u})
    {
        for (auto &v : rom) v = (Uint8)next();
        for (auto &v : ram) v = (Uint8)next();
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
        g.Reset();
        g.m_CBR = 0xfff0;
        g.m_R[15] = (Uint16)(g.m_CBR + off);
        g.m_PBR = (Uint8)bank;
#if SNGSU_BOUND_CODE
        g.BindProgramBank();
#endif
        g.m_CacheValid = valid;
        for (auto &v : g.m_Cache) v = (Uint8)next();
        for (unsigned i = 0; i < 15; ++i) g.m_R[i] = (Uint16)next();
        g.m_bGo = TRUE;
        g.m_CLSR = speed;
        g.m_bAlt1 = mode & 1; g.m_bAlt2 = mode >> 1;
        g.m_Pipeline = (Uint8)(opcode | reg);
        g.m_PipelineFetchClocks = 1 + next() % 96;
        g.m_RomPendingBank = 0;
        g.m_RomPendingAddr = (Uint16)next();
        g.m_RomDelay = events ? 1 + next() % 6 : 0;
        g.m_bRomRead = events != 0;
        g.m_RamDelay = events ? 1 + next() % 6 : 0;
        g.m_RamBufValid = events != 0;
        g.m_RamPendingAddr = next() & 511;
        g.m_RamPendingData = (Uint8)next();
        g.RunCycles(events ? 1 : 4);
        state(g, ram, sizeof(ram));
        g.RunCycles(256);
        state(g, ram, sizeof(ram));
        ++cases;
    }
    printf("operand edges: %u cases, %u snapshots, %016llx\n", cases, cases*2,
           (unsigned long long)hash);
}

// Exhaust all word values and the exceptional flags set by HIB, LOB,
// MERGE, and MMIO. In particular Z=S=1 is a legal status in this core.
static void compareFlagEdges()
{
    Uint8 rom[512] = {}, ram[512] = {};
    for (Uint32 input = 0; input < 65536; ++input)
    {
        for (Uint8 op : {Uint8(0xD1), Uint8(0xE1), Uint8(0xC0),
                         Uint8(0x9E), Uint8(0x70)})
        {
            SNGSU g;
            g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
            g.Reset();
            g.m_Pipeline = op;
            g.m_bGo = TRUE;
            g.m_R[0] = g.m_R[1] = (Uint16)input;
            g.m_R[7] = (Uint16)input;
            g.m_R[8] = (Uint16)(input << 8);
            g.Run(1);
            const Uint16 result = op == 0xD1 ? (Uint16)(input + 1) :
                op == 0xE1 ? (Uint16)(input - 1) :
                op == 0xC0 ? (Uint16)(input >> 8) :
                op == 0x9E ? (Uint16)(input & 255) : (Uint16)input;
            const Bool z = op == 0x70 ? (result & 0xF0F0) != 0 : result == 0;
            const Bool sign = (result & (op == 0x70 ? 0x8080 :
                                          (op == 0xC0 || op == 0x9E) ? 0x80 : 0x8000)) != 0;
            const Uint8 status = g.ReadReg(0x3030);
            if ((status & 0x0a) != ((z ? 2 : 0) | (sign ? 8 : 0)))
            {
                fprintf(stderr, "flag mismatch op=%02x input=%04x status=%02x\n",
                        op, input, status);
                abort();
            }
            digest(&status, sizeof(status));
        }
    }
    for (Uint32 value = 0; value < 256; ++value)
    {
        SNGSU g;
        g.WriteReg(0x3030, (Uint8)value);
        if ((g.ReadReg(0x3030) & 0x3e) != (value & 0x3e)) abort();
    }
    printf("flags: 327680 instruction cases + 256 MMIO writes, %016llx\n",
           (unsigned long long)hash);
}

// Test fused successors against the unfused core, including the two
// sides of cache lines, PC wrapping, LOOP fallthrough/taken, pending
// memory operations, dirty prefixes and exact/overshooting slices.
static void comparePairEdges()
{
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (unsigned speed : {0u, 1u})
    for (Uint8 first : {Uint8(0xd1), Uint8(0x3c), Uint8(0x20), Uint8(0x2f),
                         Uint8(0x10), Uint8(0xbf), Uint8(0x3d), Uint8(0x3e), Uint8(0x3f)})
    for (Uint8 second : {Uint8(0xd1), Uint8(0x3c), Uint8(0x31), Uint8(0x01),
                          Uint8(0x1f), Uint8(0xbf), Uint8(0x12), Uint8(0xb3)})
    for (unsigned offset : {0u, 14u, 15u, 16u, 510u, 511u})
    for (unsigned count : {0u, 1u, 2u, 65535u})
    for (unsigned budget : {1u, 2u, 3u, 4u, 7u, 96u})
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        memset(rom, 1, sizeof(rom));
        memset(ram, 0x5a, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
        g.Reset();
        g.m_CLSR = speed;
        g.m_CBR = variant & 1 ? 0xfff0 : 0x8000;
        g.m_R[15] = (Uint16)(g.m_CBR + offset);
        g.m_R[13] = (Uint16)(g.m_CBR + ((offset + 33) & 511));
        g.m_R[12] = count;
        g.m_R[1] = variant & 2 ? 0xffff : 0x7fff;
        g.m_R[0] = 0xa55a;
        g.m_Sreg = 3; g.m_Dreg = 8;
        g.m_bB = (variant & 1) != 0;
        g.m_bAlt1 = (variant & 2) != 0;
        g.m_bAlt2 = (variant & 4) != 0;
        g.m_SCMR = 0x18;
        g.m_Pipeline = first;
        g.m_PipelineFetchClocks = 1 + (variant & 1);
        memset(g.m_Cache, 0xd1, sizeof(g.m_Cache));
        g.m_Cache[offset] = second;
        g.m_CacheValid = ~0u;
        if (variant == 7) g.m_CacheValid &= ~(1u << (((offset + 1) & 511) >> 4));
        g.m_bGo = TRUE;
        if (variant & 2)
        {
            g.m_RomDelay = 1 + (variant & 3);
            g.m_RomPendingAddr = next();
            g.m_bRomRead = TRUE;
        }
        if (variant & 4)
        {
            g.m_RamDelay = 1 + (variant & 3);
            g.m_RamPendingAddr = 0;
            g.m_RamPendingData = 0xef;
            g.m_RamBufValid = TRUE;
        }
#if SNDBG_LOG
        if (variant == 6) g.m_Runaway = 1999999;
#endif
        g.RunCycles(budget);
        state(g, ram, sizeof(ram));
        g.RunCycles(7);
        state(g, ram, sizeof(ram));
        g.Run(1);
        state(g, ram, sizeof(ram));
        ++cases;
    }
    printf("pair edges: %u cases, %u snapshots, %016llx\n", cases, cases * 3,
           (unsigned long long)hash);
}

// Exercise RAM-only completion at the exact fetch boundary, overlapping
// ROM and RAM events, odd mirrors and invalidated buffers. Aliased host
// memory is deliberately included to verify commit/read ordering.
static void compareEventEdges()
{
    Uint8 rom[1024], ram[1024];
    unsigned cases = 0;
    for (unsigned speed : {0u, 1u})
    for (unsigned size : {0u, 1u, 2u, 3u, 509u, 512u, 1024u})
    for (unsigned alias : {0u, 1u})
    for (unsigned valid : {0u, 1u})
    for (unsigned rd = 0; rd <= 7; ++rd)
    for (unsigned wd = 0; wd <= 7; ++wd)
    for (unsigned fetch : {1u, 2u, 6u, 96u})
    for (Uint8 op : {Uint8(0x01), Uint8(0xd1)})
    {
        for (auto &v : rom) v = (Uint8)next();
        for (auto &v : ram) v = (Uint8)next();
        Uint8 *rp = alias ? rom : ram;
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), size ? rp : nullptr, size);
        g.Reset();
        g.m_CLSR = speed;
        g.m_SCMR = 0x18;
        g.m_CBR = g.m_R[15] = 0x8000;
        g.m_R[12] = 2; g.m_R[13] = 0x8002;
        g.m_CacheValid = ~0u;
        memset(g.m_Cache, 0x01, sizeof(g.m_Cache));
        g.m_Cache[0] = 0x3c;
        g.m_Cache[1] = 0xd1;
        g.m_Pipeline = op;
        g.m_PipelineFetchClocks = fetch;
        g.m_RomPendingBank = 0;
        g.m_RomPendingAddr = (Uint16)(size ? size - 1 : 0);
        g.m_RomDelay = rd; g.m_bRomRead = rd != 0;
        g.m_RamPendingAddr = g.m_RomPendingAddr;
        g.m_RamPendingData = 0xa5;
        g.m_RamDelay = wd; g.m_RamBufValid = valid != 0;
        g.m_bGo = TRUE;
        g.RunCycles(1);
        state(g, rp, size);
        digest(rom, sizeof(rom));
        g.RunCycles(128);
        state(g, rp, size);
        digest(rom, sizeof(rom));
        ++cases;
    }
    printf("event edges: %u cases, %u snapshots, %016llx\n", cases, cases * 2,
           (unsigned long long)hash);
}

// Complete taken loop chunks and exact tails at every budget. Compare
// state with an older decoder; diagnostics are deliberately host-only.
static void compareBlockEdges()
{
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (unsigned speed : {0u, 1u})
    for (Uint8 first : {Uint8(0x3c), Uint8(0xd1)})
    for (Uint8 slot : {Uint8(0x01), Uint8(0xd1), Uint8(0xd0), Uint8(0xdc), Uint8(0xde)})
    for (unsigned offset : {0u, 13u, 14u, 15u, 509u, 510u, 511u})
    for (unsigned count : {0u, 1u, 2u, 3u, 7u, 65535u})
    for (unsigned budget : {1u, 3u, 4u, 5u, 6u, 7u, 12u, 31u, 96u, 500u})
    for (unsigned variant = 0; variant < 5; ++variant)
    {
        memset(rom, 1, sizeof(rom));
        memset(ram, 0x5a, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
        g.Reset();
        g.m_CLSR = speed;
        g.m_CBR = variant & 1 ? 0xfff0 : 0x8000;
        g.m_R[13] = (Uint16)(g.m_CBR + offset);
        g.m_R[15] = (Uint16)(g.m_R[13] + 1);
        g.m_R[12] = count;
        g.m_R[1] = 0xfffc; g.m_R[0] = 0x7ffc;
        g.m_bAlt1 = g.m_bAlt2 = g.m_bB = TRUE;
        g.m_Sreg = 2; g.m_Dreg = 3;
        g.m_SCMR = 0x18;
        g.m_Pipeline = first;
        g.m_PipelineFetchClocks = 2 - speed;
        memset(g.m_Cache, 1, sizeof(g.m_Cache));
        g.m_Cache[offset] = first;
        if (first == 0xd1 && offset < 511) g.m_Cache[offset + 1] = 0x3c;
        const unsigned tail = offset + (first == 0xd1 ? 2 : 1);
        if (tail < 512) g.m_Cache[tail] = slot;
        g.m_CacheValid = ~0u;
        g.m_bGo = TRUE;
        if (variant == 2) { g.m_RamDelay = 3; g.m_RamBufValid = TRUE; g.m_RamPendingData = 0x11; }
        if (variant == 3) g.m_CacheValid = 0;
#if SNDBG_LOG
        if (variant == 4) g.m_Runaway = 1999997;
#endif
        g.RunCycles(budget);
        state(g, ram, sizeof(ram));
        g.RunCycles(17);
        state(g, ram, sizeof(ram));
        g.Run(1);
        state(g, ram, sizeof(ram));
        ++cases;
    }
    printf("block edges: %u cases, %u snapshots, %016llx\n", cases, cases * 3,
           (unsigned long long)hash);
}


static void compareWideBlockEdges()
{
    const Uint8 programs[][9] = {
        {2, 0x3c, 0x31},
        {3, 0xd1, 0x3c, 0x31},
        {4, 0xd2, 0xd1, 0x3c, 0x01},
        {5, 0xe0, 0xd2, 0xd1, 0x3c, 0xd1},
        {6, 0x01, 0xd2, 0xe3, 0xd1, 0x3c, 0xd0},
        {8, 0x01, 0xd4, 0xe4, 0xd5, 0x01, 0xd1, 0x3c, 0xe5},
        {4, 0x31, 0xd1, 0x3c, 0xd1},
        {5, 0x3d, 0x31, 0xd1, 0x3c, 0x01},
        {6, 0x27, 0x3d, 0x31, 0xd1, 0x3c, 0xd0},
        {5, 0x27, 0x31, 0xd1, 0x3c, 0x01},
        {4, 0xd1, 0x01, 0x3c, 0x31},
        {5, 0x01, 0x31, 0xe1, 0x3c, 0xd1},
        {4, 0x2f, 0xd1, 0x3c, 0x31}, // rejected PC source
        {4, 0xd1, 0x3c, 0x3c, 0x01}, // rejected second branch
    };
    Uint8 rom[1024], ram[512];
    unsigned cases = 0;
    for (const auto &program : programs)
    for (unsigned speed : {0u, 1u})
    for (unsigned entry = 0; entry < 8; ++entry) // every pipeline rotation
    for (unsigned off : {0u, 13u, 15u, 503u, 508u})
    for (unsigned count : {0u, 1u, 2u, 3u, 8u, 65535u})
    for (unsigned budget : {1u, 5u, 19u, 31u, 50u, 96u, 500u})
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        memset(rom, 0x01, sizeof(rom));
        memset(ram, 0x5a, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), variant >= 6 ? rom : ram, variant == 3 ? 1 : variant == 4 ? 509 : sizeof(ram));
        g.Reset();
        g.m_CLSR = speed;
        g.m_CBR = variant & 1 ? 0xfff0 : 0x8000;
        const Uint32 width = program[0];
        if (entry >= width) continue;
        const Uint32 anchor = entry;
        if (off + anchor >= 512) continue;
        g.m_R[13] = (Uint16)(g.m_CBR + off);
        g.m_R[15] = (Uint16)(g.m_R[13] + (anchor + 1) % width);
        g.m_R[12] = count;
        for (unsigned j = 0; j < 12; ++j) g.m_R[j] = (Uint16)(0xfff0 + j + variant);
        g.m_bAlt1 = g.m_bAlt2 = g.m_bB = TRUE;
        g.m_Sreg = 2; g.m_Dreg = 3;
        g.m_SCMR = 0x18;
        g.m_RAMBR = variant & 1;
        g.m_Pipeline = program[anchor + 1];
        g.m_PipelineFetchClocks = 2 - speed;
        memset(g.m_Cache, 1, sizeof(g.m_Cache));
        for (unsigned j = 0; j < width && off + j < 512; ++j) g.m_Cache[off+j] = program[j+1];
        g.m_CacheValid = variant == 5 ? 1u << (off >> 4) : ~0u;
        g.m_bGo = TRUE;
        if (variant == 1 || variant == 2) {
            g.m_RamDelay = 6; g.m_RamBufValid = TRUE;
            g.m_RamPendingAddr = 0x1fff1; g.m_RamPendingData = 0x17;
        }
        if (variant == 2) { g.m_RomDelay = 5; g.m_RomPendingAddr = 0x8018; g.m_bRomRead = TRUE; }
        if (variant >= 6) {
            g.m_RamDelay = variant == 6 ? 2 : 5; g.m_RamBufValid = TRUE;
            g.m_RamPendingAddr = 0x18; g.m_RamPendingData = 0x17;
            g.m_RomDelay = variant == 6 ? 5 : 2; g.m_RomPendingAddr = 0x8018; g.m_bRomRead = TRUE;
        }
        g.RunCycles(budget); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        // The host trace metadata is not architectural state and must
        // never survive changed instruction bytes as a stale program.
        if (variant == 5) {
            // Exercise the real CPU-facing cache write, which notifies
            // derived host proofs. Restore the original line-valid bits
            // to preserve the old fixture's synthetic byte-only mutation.
            const Uint32 valid = g.m_CacheValid;
            const Uint16 reg = (Uint16)(0x3100+((off-(g.m_CBR&511))&511));
            g.WriteReg(reg,g.m_Cache[off]^0x20);
            g.m_CacheValid = valid;
        }
        if (variant == 6) {
            // A synthetic one-line invalidation: go through the real
            // invalidation hook, then restore the unaffected valid lines.
            const Uint32 valid = g.m_CacheValid & ~(1u << (off >> 4));
            g.FlushCodeCache();
            g.m_CacheValid = valid;
        }
        g.RunCycles(23); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        g.Run(1); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        ++cases;
    }
    printf("wide block edges: %u cases, %u snapshots, %016llx\n", cases, cases * 3,
           (unsigned long long)hash);
}

// Every rotation of the real measured store loop, plus opaque and
// transparent PLOT, with cache boundaries and live write-buffer state.
static void compareExactKernelEdges()
{
    Uint8 rom[1024], ram[512];
    const Uint8 store[] = {0x31, 0xd1, 0x3c, 0xd1};
    const Uint8 plot[] = {0x3c, 0x4c};
    unsigned cases = 0;
    for (unsigned kind : {0u, 1u})
    for (unsigned anchor = 0; anchor < (kind ? 2u : 4u); ++anchor)
    for (unsigned speed : {0u, 1u})
    for (unsigned off : {0u, 13u, 15u, 508u, 510u})
    for (unsigned count : {0u, 1u, 2u, 3u, 8u, 65535u})
    for (unsigned budget : {1u, 3u, 4u, 5u, 11u, 15u, 31u, 96u, 257u})
    for (unsigned v = 0; v < 16; ++v)
    {
        memset(rom, 1, sizeof(rom));
        memset(ram, 0x77, sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g = *new(storage) SNGSU();
        g.SetMemory(rom, sizeof(rom), v == 15 ? rom : ram, v == 13 ? 1 : v == 14 ? 509 : sizeof(ram));
        g.Reset();
        const unsigned width = kind ? 2 : 4;
        if (off + width > 512) continue;
        const Uint8 *program = kind ? plot : store;
        g.m_CBR = v & 1 ? 0xfff0 : 0x8000;
        g.m_R[13] = (Uint16)(g.m_CBR + off);
        g.m_R[15] = (Uint16)(g.m_R[13] + (anchor + 1) % width);
        g.m_R[12] = count;
        g.m_R[0] = 0x12a5;
        g.m_R[1] = (Uint16)(0xfff8 + v);
        g.m_R[2] = (Uint16)(v * 17);
        g.m_CLSR = speed;
        g.m_RAMBR = v & 1;
        g.m_SCMR = 0x18 | (v & 3);
        g.m_POR = v;
        g.m_Color = v < 4 ? 0 : (v & 1 ? 0x30 : 0xa5);
        g.m_Sreg = v == 11 ? 2 : 0;
        g.m_Dreg = v == 11 ? 5 : 0;
        g.m_bAlt1 = v == 12; g.m_bAlt2 = v & 1; g.m_bB = v & 2;
        g.m_Pipeline = program[anchor];
        g.m_PipelineFetchClocks = 2 - speed;
        memset(g.m_Cache, 1, sizeof(g.m_Cache));
        memcpy(g.m_Cache + off, program, width);
        g.m_CacheValid = v == 12 ? 1u << (off >> 4) : ~0u;
        g.m_bGo = TRUE;
        g.m_PixFlags[0] = v * 13; g.m_PixFlags[1] = 255 - v * 11;
        g.m_PixOffset[0] = 0x1f; g.m_PixOffset[1] = 0x20;
        g.m_RamDelay = v % 7;
        g.m_RamBufValid = g.m_RamDelay != 0;
        g.m_RamPendingAddr = 0x1fff9;
        g.m_RamPendingData = 0x17;
        if (v == 15) { g.m_RomDelay = 5; g.m_RomPendingAddr = 0x8018; g.m_bRomRead = TRUE; }
#if SNDBG_LOG
        if (v == 10) g.m_Runaway = 1999997;
#endif
        g.RunCycles(budget); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        g.RunCycles(23); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        g.Run(1); state(g, ram, sizeof(ram)); digest(rom, sizeof(rom));
        ++cases;
    }
    printf("exact kernel edges: %u cases, %u snapshots, %016llx\n", cases, cases * 3,
           (unsigned long long)hash);
}

// Sequential rows with arbitrary earlier holes, secondary ownership,
// pending RAM/ROM events, and precise last-pair budgets.
static void comparePlotSpans()
{
    Uint8 rom[1024],ram[512];
    unsigned cases=0;
    for(unsigned speed:{0u,1u})
    for(unsigned slotFirst:{0u,1u})
    for(unsigned x=0;x<8;++x)
    for(unsigned mode=0;mode<4;++mode)
    for(unsigned v=0;v<16;++v)
    for(unsigned budget:{3u,7u,15u,32u,97u,181u}) {
        memset(rom,0x75,sizeof(rom));memset(ram,0x34,sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={};SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,sizeof(rom),v==15?rom:ram,v==14?1:sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_CBR=0x8000;g.m_CacheValid=~0u;
        memset(g.m_Cache,1,512);g.m_Cache[0]=0x3c;g.m_Cache[1]=0x4c;
        g.m_R[13]=0x8000;g.m_R[15]=(Uint16)(0x8000+!slotFirst);
        g.m_Pipeline=slotFirst?0x4c:0x3c;g.m_PipelineFetchClocks=2-speed;g.m_bGo=TRUE;
        g.m_R[12]=64;g.m_R[1]=(Uint16)(0xfff8+x);g.m_R[2]=0x23;
        g.m_SCMR=0x18|mode;g.m_POR=v&7;g.m_Color=v==0||v==8?0:0xa5;
        g.m_PixOffset[0]=(Uint16)((0x23<<5)+31+(v&1));
        g.m_PixOffset[1]=0x27;g.m_PixFlags[0]=(Uint8)(((1u<<x)-1)&(v&2?0x55:0xff));
        if(v&4)g.m_PixFlags[0]|=0x80;
        g.m_PixFlags[1]=v&8?0xb5:0;
        memset(g.m_PixColor,0x7a,sizeof(g.m_PixColor));
        g.m_RamDelay=v%7;g.m_RamBufValid=g.m_RamDelay!=0;
        g.m_RamPendingAddr=7;g.m_RamPendingData=0x9a;
        if(v&8){g.m_RomDelay=5;g.m_RomPendingAddr=7;g.m_bRomRead=TRUE;}
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(69);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));++cases;
    }
    printf("PLOT row spans: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// Reach an exact kernel part way through a slice, not at its entry.
static void compareKernelReentry()
{
    Uint8 rom[1024], ram[512];
    const Uint8 store[] = {0x31,0xd1,0x3c,0xd1};
    const Uint8 plot[] = {0x3c,0x4c};
    unsigned cases=0;
    for (unsigned kind : {0u,1u})
    for (unsigned speed : {0u,1u})
    for (unsigned off : {16u,29u,31u,480u,508u})
    for (unsigned count : {0u,1u,2u,3u,8u,65535u})
    for (unsigned budget : {5u,17u,35u,73u,132u,257u})
    for (unsigned v=0; v<8; ++v)
    {
        memset(rom,1,sizeof(rom)); memset(ram,0x5a,sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)] = {};
        SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,sizeof(rom),ram,v==6?1:sizeof(ram));
        g.Reset();
        g.m_CBR=0x8000;g.m_R[13]=(Uint16)(0x8000+off);
        g.m_R[15]=(Uint16)(g.m_R[13]-10); // start outside slice-entry span
        g.m_R[12]=count;g.m_R[0]=0x1234;g.m_R[1]=(Uint16)(0xfff8+v);
        g.m_R[2]=v*17;g.m_CLSR=speed;g.m_RAMBR=v&1;
        g.m_SCMR=0x18|(v&3);g.m_POR=v;g.m_Color=v<2?0:0x37;
        g.m_Pipeline=1;g.m_PipelineFetchClocks=2-speed;g.m_bGo=TRUE;
        memset(g.m_Cache,1,512); memcpy(g.m_Cache+off,kind?plot:store,kind?2:4);
        g.m_CacheValid=~0u;
        if(v==5)g.m_CacheValid&=~(1u<<(off>>4));
        if(v==7){g.m_RomDelay=6;g.m_RomPendingAddr=0x8010;g.m_bRomRead=TRUE;}
        g.m_RamDelay=v;g.m_RamBufValid=v!=0;g.m_RamPendingAddr=3;
        g.m_RamPendingData=0x9a;
#if SNDBG_LOG
        if(v==4)g.m_Runaway=1999989;
#endif
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(51);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        ++cases;
    }
    printf("mid-slice kernels: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// CACHE and LJMP can change the mapping even when the next fetch has
// the same guest line address. A prefetched byte still belongs to its
// original mapping; subsequent ones must come from the new one.
static void compareFetchLineProof()
{
    Uint8 rom[65536], ram[512];
    unsigned cases=0;
    for(unsigned mode=0;mode<3;++mode)
    for(unsigned speed=0;speed<2;++speed)
    for(unsigned budget : {1u,4u,8u,17u,35u,128u,257u})
    {
        memset(rom,1,sizeof(rom));memset(ram,1,sizeof(ram));
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={};
        SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CLSR=speed;g.m_Pipeline=1;g.m_PipelineFetchClocks=2-speed;g.m_bGo=TRUE;
        g.m_CBR=0x8000;g.m_R[15]=0x8010;
        memset(g.m_Cache,0xd1,512);g.m_CacheValid=~0u;
        if(mode==0) {
            g.m_Cache[16]=2; // CACHE relocates to 8010, invalidating old line
            rom[0x12]=0xd3;rom[0x13]=0;
        } else if(mode==1) {
            g.m_Cache[16]=0x3d;g.m_Cache[17]=0x98;
            g.m_R[0]=0x8010;g.m_R[8]=1;
            rom[0x8010]=0xd3;rom[0x8011]=0;
        } else {
            g.m_PBR=0x70;g.m_CBR=0x4000;g.m_R[15]=0x0010;
#if SNGSU_BOUND_CODE
            g.BindProgramBank();
#endif
            g.m_RamBufValid=TRUE;g.m_RamDelay=5;
            g.m_RamPendingAddr=0x12;g.m_RamPendingData=0;
        }
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(129);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        ++cases;
    }
    printf("local fetch proof: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// Multi-line cached and full mirror range proofs must preserve the exact
// first refill cost, live program-RAM bytes, and circular 16-bit PCs.
static void compareFetchRanges()
{
    static Uint8 rom[65536], ram[65536];
    const Uint8 code[]={0xd1,0xd2,1,0x3d,4,0xde,0x05,6,0xd1,0x01,0x95};
    unsigned cases=0;
    for(unsigned bank:{0u,0x40u,0x70u})
    for(unsigned size:{16u,64u,511u,512u,0x8000u,0x10000u})
    for(unsigned base:{0u,0x10u,0x1f0u,0x7ff0u,0xfff0u})
    for(unsigned off:{0u,15u,16u,63u,64u,511u,512u,513u,65533u})
    for(unsigned pattern=0;pattern<3;++pattern)
    {
        for(unsigned i=0;i<size;++i){rom[i]=code[i%sizeof(code)];ram[i]=code[(i+3)%sizeof(code)];}
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={};
        SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,size,ram,size);g.Reset();
        g.m_PBR=bank;
#if SNGSU_BOUND_CODE
        g.BindProgramBank();
#endif
        g.m_CBR=base;g.m_CLSR=(pattern&1);g.m_bGo=TRUE;
        g.m_R[15]=(Uint16)(base+off);g.m_Pipeline=1;g.m_PipelineFetchClocks=2-g.m_CLSR;
        for(unsigned j=0;j<512;++j)g.m_Cache[j]=code[(j+5)%sizeof(code)];
        g.m_CacheValid=pattern==0?~0u:pattern==1?0x0f0f0f0fu:0u;
        if(bank==0x70 && pattern==1) {
            g.m_RamDelay=5;g.m_RamBufValid=TRUE;
            g.m_RamPendingAddr=(Uint16)(g.m_R[15]+3);g.m_RamPendingData=0xd8;
        }
        g.RunCycles(157);state(g,ram,size);digest(rom,size);
        g.RunCycles(89);state(g,ram,size);digest(rom,size);++cases;
    }
    printf("fetch range boundaries: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// Raster loop proof: independently vary register aliases, cache boundaries,
// pixel modes, ROM/RAM aliasing, incoming prefix and slice boundaries.
static void compareTextureLoops()
{
    Uint8 rom[1024], ram[1024];
    unsigned cases=0, hits=0;
    for(unsigned speed:{0u,1u})
    for(unsigned entry:{0u,1u,2u})
    for(unsigned off:{0u,13u,29u,490u,501u})
    for(unsigned count:{0u,1u,2u,4u,20u,65535u})
    for(unsigned budget:{1u,11u,22u,41u,81u,207u})
    for(unsigned trial=0;trial<16;++trial)
    {
        for(auto &v:rom)v=(Uint8)next();
        for(auto &v:ram)v=(Uint8)next();
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={}; SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,trial==7?1021:sizeof(rom),(trial==6||trial==14)?rom:ram,trial==7?509:sizeof(ram));g.Reset();
        for(auto &v:g.m_R)v=(Uint16)next();
        g.m_CBR=trial&1?0xfff0:0x8000;g.m_R[13]=(Uint16)(g.m_CBR+off);
        g.m_CLSR=speed;g.m_bGo=TRUE;g.m_SCMR=0x18|(trial&3);g.m_POR=next()&31;
        g.m_Color=(Uint8)next();g.m_RAMBR=trial&1;g.m_ROMBR=trial&1?0x70:0;
        g.m_R[12]=count;g.m_PipelineFetchClocks=2-speed;
        g.m_Pipeline=entry==0?0x4c:entry==1?0x70:0x3c;
        g.m_R[15]=(Uint16)(g.m_R[13]+(entry==0?0:entry==1?1:10));
        const Uint8 c[]={0x70,(Uint8)(0x71+next()%14),0x1e,(Uint8)(0x50+next()%15),
            (Uint8)(0x20+next()%12),(Uint8)(0x50+next()%15),
            (Uint8)(0x20+next()%12),(Uint8)(0x50+next()%15),0xdf,0x3c,0x4c};
        memset(g.m_Cache,0,512);memcpy(g.m_Cache+off,c,sizeof(c));
        g.m_CacheValid=~0u;
        if(trial==3)g.m_CacheValid&=~(1u<<((off+10)>>4));
        if(trial==4){g.m_bAlt1=TRUE;g.m_Sreg=1;g.m_Dreg=2;}
        if(trial==5)g.m_Cache[off+7]=0x5f;
        g.m_PixOffset[0]=next()&8191;g.m_PixOffset[1]=next()&8191;
        g.m_PixFlags[0]=next()&255;g.m_PixFlags[1]=next()&255;
        for(auto &row:g.m_PixColor)for(auto &v:row)v=(Uint8)next();
        g.UpdateRomBuffer();g.m_RomDelay=trial%7;
        g.m_RamDelay=(trial+3)%7;g.m_RamBufValid=g.m_RamDelay!=0;
        g.m_RamPendingAddr=next()&1023;g.m_RamPendingData=(Uint8)next();
        if(trial>=8) {
            // Force immediate texture reads and the same-row/transparent
            // PLOT paths, as well as a row completion with a pending
            // write. Include invalid ROMBR and aliased backing memory.
            g.m_ROMBR=trial==15?0x70:0;
            g.m_POR=trial&7;
            g.m_R[1]=0x1200|((trial==13)?7:2);
            g.m_R[2]=0x2306;
            g.m_PixOffset[0]=6*32;
            g.m_PixFlags[0]=trial==13?0x7f:0x03;
            g.m_Color=trial==8?0:0x52;
            g.m_RamDelay=trial==14?6:0;
            g.m_RamBufValid=g.m_RamDelay!=0;
            g.UpdateRomBuffer();
        }
#if SNDBG_LOG
        if(trial==2)g.m_Runaway=1999992;
#endif
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(63);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
#if SNGSU_TEXTURE_KERNEL && SNDBG_LOG && !SNDBG_DEEP
        hits+=g.TextureRuns();
#endif
        ++cases;
    }
#if SNGSU_TEXTURE_KERNEL && SNDBG_LOG && !SNDBG_DEEP
    if(!hits)abort();
#endif
    (void)hits;
    printf("texture raster edges: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// ROM-buffer copy trace: address directions, aliases and irregular mirrors,
// both clocks, pending bus events, delay/slice boundaries and terminal LOOP.
static void compareRomCopyLoops()
{
    Uint8 rom[1024],ram[512];
    unsigned cases=0,hits=0;
    for(unsigned speed:{0u,1u})
    for(unsigned off:{0u,13u,29u,490u,503u})
    for(unsigned entry:{0u,1u,2u})
    for(unsigned count:{0u,1u,2u,4u,19u,65535u})
    for(unsigned budget:{1u,24u,42u,57u,105u,211u})
    for(unsigned trial=0;trial<8;++trial)
    {
        for(auto &v:rom)v=(Uint8)next();
        for(auto &v:ram)v=(Uint8)next();
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={};SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,trial==7?1021:sizeof(rom),trial==6?rom:ram,
                    trial==7?509:sizeof(ram));g.Reset();
        for(auto &v:g.m_R)v=(Uint16)next();
        g.m_CBR=trial&1?0xfff0:0x8000;g.m_R[13]=(Uint16)(g.m_CBR+off);
        g.m_CLSR=speed;g.m_bGo=TRUE;g.m_RAMBR=trial&1;g.m_ROMBR=trial&1?0x70:0;
        g.m_R[12]=count;g.m_PipelineFetchClocks=2-speed;
        g.m_Pipeline=entry==0?0xd1:entry==1?0xef:0x3c;
        g.m_R[15]=(Uint16)(g.m_R[13]+(entry==0?0:entry==1?1:8));
        const Uint8 c[]={0xef,(Uint8)(trial&1?0xde:0xee),0x3d,0xef,
            (Uint8)(trial&2?0xde:0xee),(Uint8)(0x30+next()%12),0xd1,0x3c,0xd1};
        memset(g.m_Cache,0,512);memcpy(g.m_Cache+off,c,sizeof(c));
        g.m_CacheValid=~0u;
        if(trial==3)g.m_CacheValid&=~(1u<<((off+8)>>4));
        if(trial==4){g.m_bAlt1=TRUE;g.m_Sreg=1;g.m_Dreg=2;}
        if(trial==5)g.m_Cache[off+6]=0xd2;
        g.UpdateRomBuffer();g.m_RomDelay=trial%7;
        g.m_RamDelay=(trial+3)%7;g.m_RamBufValid=g.m_RamDelay!=0;
        g.m_RamPendingAddr=next()&511;g.m_RamPendingData=(Uint8)next();
#if SNDBG_LOG
        if(trial==2)g.m_Runaway=1999989;
#endif
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(97);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
#if SNGSU_ROM_COPY_KERNEL && SNDBG_LOG && !SNDBG_DEEP
        hits+=g.RomCopyRuns();
#endif
        ++cases;
    }
#if SNGSU_ROM_COPY_KERNEL && SNDBG_LOG && !SNDBG_DEEP
    if(!hits)abort();
#endif
    (void)hits;
    printf("ROM copy loop edges: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// Three-accumulator cached edge loops: verify every conditional side exit,
// arbitrary positive/negative displacements, PC wrap and delay-slot state.
static void compareEdgeLoops()
{
    Uint8 rom[1024],ram[512];
    unsigned cases=0,hits=0;
    for(unsigned speed:{0u,1u})
    for(unsigned off:{0u,13u,29u,502u})
    for(unsigned entry:{0u,1u,2u})
    for(unsigned cond=6;cond<16;++cond)
    for(unsigned budget:{1u,10u,20u,50u,113u})
    for(unsigned trial=0;trial<8;++trial)
    {
        memset(rom,0,sizeof(rom));memset(ram,0x53,sizeof(ram));SNGSU g;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        for(auto &v:g.m_R)v=(Uint16)next();
        g.m_CBR=trial&1?0xfff0:0x8000;g.m_R[13]=(Uint16)(g.m_CBR+off);
        g.m_R[12]=(trial==0?0:trial==1?1:trial==2?2:trial==3?65535:5);
        g.m_CLSR=speed;g.m_bGo=TRUE;
        const Uint8 slot=(Uint8)(0xd0+next()%12);
        const Uint8 c[]={(Uint8)(0x20+next()%12),(Uint8)(0x50+next()%15),
            (Uint8)cond,(Uint8)next(),(Uint8)(0x20+next()%12),(Uint8)(0x50+next()%15),
            (Uint8)(0x20+next()%12),(Uint8)(0x50+next()%15),0x3c,slot};
        memset(g.m_Cache,0,512);memcpy(g.m_Cache+off,c,sizeof(c));
        g.m_CacheValid=~0u;
        if(trial==3)g.m_CacheValid&=~(1u<<((off+9)>>4));
        if(trial==4)g.m_Cache[off+1]=0x5f;
        if(trial==5)g.m_RamDelay=5;
        g.m_Pipeline=entry==0?slot:entry==1?c[0]:0x3c;
        g.m_R[15]=(Uint16)(g.m_R[13]+(entry==0?0:entry==1?1:9));
        g.m_PipelineFetchClocks=2-speed;
#if SNDBG_LOG
        if(trial==6)g.m_Runaway=1999989;
#endif
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        g.RunCycles(47);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
#if SNGSU_EDGE_KERNEL && SNDBG_LOG && !SNDBG_DEEP
        hits+=g.EdgeRuns();
#endif
        ++cases;
    }
#if SNGSU_EDGE_KERNEL && SNDBG_LOG && !SNDBG_DEEP
    if(!hits)abort();
#endif
    (void)hits;
    printf("edge loop side-exits: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}

// Snapshot while a real instruction stream leaves cached instructions,
// pending bus operations and partial pixels. Restore into a different
// chip instance, then continue both using the same master-clock slices.
static void compareSnapshotRestore()
{
    Uint8 rom[1024], ram[512], other[512], blob[SNGSU::StateBytes], restored[SNGSU::StateBytes];
    unsigned cases=0;
    for(unsigned revision:{1u,4u})
    for(unsigned speed:{0u,1u})
    for(unsigned off:{0u,13u,29u,490u})
    for(unsigned cut:{1u,2u,7u,13u,21u,53u,127u,299u})
    for(unsigned mode=0;mode<4;++mode)
    {
        for(auto &v:rom)v=(Uint8)next();
        for(auto &v:ram)v=(Uint8)next();
        SNGSU g,h;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));
        h.SetMemory(rom,sizeof(rom),other,sizeof(other));
        g.SetVersion(revision);h.SetVersion(revision);
        g.Reset();h.Reset();
        g.m_CBR=0xfff0;g.m_CacheValid=~0u;
        memset(g.m_Cache,0,512);
        const Uint8 code[]={0x70,0x79,0x1e,0x54,0x27,0x55,0x28,0x56,0xdf,0x3c,0x4c};
        memcpy(g.m_Cache+off,code,sizeof(code));
        g.m_R[13]=(Uint16)(g.m_CBR+off);g.m_R[15]=g.m_R[13];
        g.m_R[12]=24;g.m_R[1]=next()&255;g.m_R[2]=next()&255;
        for(unsigned i=3;i<12;++i)g.m_R[i]=(Uint16)next();
        g.m_CLSR=speed;g.m_Pipeline=0x4c;g.m_PipelineFetchClocks=2-speed;
        g.m_bGo=TRUE;g.m_SCMR=0x18|mode;g.m_POR=next()&31;g.m_Color=next()&255;
        g.m_RamDelay=6;g.m_RamBufValid=TRUE;g.m_RamPendingAddr=17;g.m_RamPendingData=0xcd;
        g.UpdateRomBuffer();
        g.RunCycles(cut);
        g.SaveState(blob);memcpy(other,ram,sizeof(ram));
        if(!h.RestoreState(blob))abort();
        h.SaveState(restored);if(memcmp(blob,restored,sizeof(blob)))abort();
        // Invalid magic or revision must fail without touching live state.
        restored[0]^=1;
        if(h.RestoreState(restored))abort();
        h.SaveState(restored);if(memcmp(blob,restored,sizeof(blob)))abort();
        for(unsigned j=0;j<9;++j) {
            const unsigned clocks=1+next()%91;
            g.RunCycles(clocks);h.RunCycles(clocks);
            g.SaveState(blob);h.SaveState(restored);
            if(memcmp(blob,restored,sizeof(blob)) || memcmp(ram,other,sizeof(ram)))abort();
        }
        digest(blob,sizeof(blob));digest(ram,sizeof(ram));
        ++cases;
    }
    printf("SuperFX snapshot continuation: %u cases, %u matched slices, %016llx\n",
           cases,cases*9,(unsigned long long)hash);
}

// Fast ROM bank metadata is derived from actual SetMemory bindings,
// never from a cached PBR. Exercise all banks, revisions, rebinds and
// LoROM half-bank/16-bit wrap boundaries.
static void compareRomBankEdges()
{
    static Uint8 rom[0x200000], ram[0x20000];
    for (auto &x : rom) x = (Uint8)next();
    for (auto &x : ram) x = (Uint8)next();
    unsigned count = 0;
    SNGSU g;
    for (Uint32 size : {0u,1u,2u,15u,16u,511u,512u,0x7fffu,0x8000u,
                         0xffffu,0x10000u,0x20000u,0x100000u,0x200000u})
    for (unsigned revision : {1u,4u})
    {
        g.SetMemory(size ? rom : nullptr, size, ram, sizeof(ram));
        g.SetVersion(revision);
        g.Reset();
        for (unsigned bank = 0; bank < 128; ++bank)
        for (unsigned addr : {0u,1u,0x7ffeu,0x7fffu,0x8000u,0x8001u,0xfffeu,0xffffu})
        {
            g.m_PBR = bank;
#if SNGSU_BOUND_CODE
            g.BindProgramBank();
#endif
            Uint8 code = g.RawCodeRead(addr);
            Uint8 data = g.RomReadByte(bank, addr);
            digest(&code, 1); digest(&data, 1);
            ++count;
        }
    }
    printf("ROM bank edges: %u cases, %016llx\n", count, (unsigned long long)hash);
}

// Exercise the actual byte fetch after public PBR and revision writes,
// not merely the raw reference mapping. Bank switches must invalidate the
// host binding but must not invent a guest cache fill or change fetch timing.
static void compareProgramBinding()
{
    static Uint8 rom[0x20000], ram[0x20000];
    for (auto &v : rom) v = (Uint8)next();
    for (auto &v : ram) v = (Uint8)next();
    SNGSU g;
    unsigned cases = 0;
    for (unsigned romSize : {0u, 1u, 17u, 0x8000u, 0x20000u})
    for (unsigned ramSize : {0u, 1u, 17u, 0x8000u, 0x10000u, 0x20000u})
    {
        g.SetMemory(romSize ? rom : NULL, romSize, ramSize ? ram : NULL, ramSize);
        g.Reset();
        for (unsigned revision : {1u, 4u})
        {
            g.SetVersion(revision); // also changes RAM decoding
            for (unsigned bank = 0; bank < 128; ++bank)
            for (unsigned addr : {0u, 0x7fffu, 0x8000u, 0xffffu})
            for (unsigned speed : {0u, 1u})
            {
                g.WriteReg(0x3034, bank);
                g.WriteReg(0x3039, speed);
                g.m_CBR = (Uint16)((addr + 0x1000u) & 0xfff0u);
                g.m_R[15] = addr;
                g.m_Pipeline = 1; // NOP, retire exactly one instruction
                g.m_PipelineFetchClocks = 2 - speed;
                g.m_bGo = TRUE;
                const Uint8 expected = g.RawCodeRead(addr);
                g.Run(1);
                if (g.m_Pipeline != expected || g.m_PipelineFetchClocks != (Int32)(6-speed) ||
                    g.m_R[15] != (Uint16)(addr+1) || g.m_CacheValid)
                {
                    fprintf(stderr, "PBR binding mismatch bank=%02x addr=%04x rev=%u rom=%u ram=%u\n",
                            bank, addr, revision, romSize, ramSize);
                    exit(1);
                }
                digest(&g.m_Pipeline, sizeof(g.m_Pipeline));
                ++cases;
            }
        }
    }
    printf("Program bank binding: %u cases, %016llx\n", cases, (unsigned long long)hash);
}

static void benchmark()
{
    Uint8 rom[32768] = {}, ram[32768] = {};
    // CACHE; a mixed loop of prefixes, ALU, writes, PLOT, a jump delay slot.
    // No writes to R15 except BRA, and no STOP in the loop.
    const Uint8 mixed[] = {0x02, 0xb3, 0x14, 0x55, 0x24, 0xd4, 0xb4,
        0x4e, 0x4c, 0xb4, 0x36, 0x46, 0x52, 0x86, 0x05, 0xf1, 0x01};
    const Uint8 operands[] = {0x02, 0xf3, 0x34, 0x12, 0xf6, 0x78, 0x56,
        0x3e, 0xf3, 0x00, 0x04, 0x3d, 0xf5, 0x00, 0x04,
        0xb3, 0x14, 0x55, 0x05, 0xed, 0x01};
    const Uint8 pixels[] = {0x02, 0xb3, 0x4e, 0x4c, 0x4c, 0x4c,
        0x4c, 0x3d, 0x4c, 0x4c, 0x4c, 0x4c, 0x4c, 0xd2, 0x05, 0xf1, 0x01};
    // LOOP targets the WITH opcode; the delay slot increments R1.
    // ALT1 STB, ROL, INC, NOP and LOOP approximate the sampled entry mix.
    const Uint8 stores[] = {0x02, 0x24, 0x04, 0x3d, 0x31, 0x3c, 0xd1,
                            0x05, 0xf8, 0x01};
    const Uint8 control[] = {0x02, 0x24, 0x04, 0xd8, 0x3d, 0x3c, 0x01,
                             0x05, 0xf8, 0x01};
    // Frequent sampled pairs: INC/LOOP (NOP delay slot), INC/STW,
    // and LOOP/INC (INC in delay slot).
    const Uint8 incloop[] = {0x02, 0xd1, 0x3c, 0x01, 0x05, 0xfb, 0x01};
    const Uint8 incstore[] = {0x02, 0xd1, 0x31, 0x3c, 0xd1, 0x05, 0xfa, 0x01};
    const Uint8 *programs[] = {mixed, operands, pixels, stores, control, incloop, incstore};
    const size_t sizes[] = {sizeof(mixed), sizeof(operands), sizeof(pixels), sizeof(stores), sizeof(control), sizeof(incloop), sizeof(incstore)};
    const char *names[] = {"mixed", "operands", "pixels", "stores", "control", "incloop", "incstore"};
    for (unsigned workload = 0; workload < 7; ++workload)
    {
    memset(rom, 0, sizeof(rom));
    memcpy(rom, programs[workload], sizes[workload]);
    for (unsigned speed = 0; speed < 2; ++speed)
    {
        memset(ram, 0, sizeof(ram));
        SNGSU g;
        g.SetMemory(rom, sizeof(rom), ram, sizeof(ram));
        g.Reset();
        g.WriteReg(0x3039, (Uint8)speed);
        g.WriteReg(0x303a, 1);
        g.SetReg(3, 0x4567);
        g.SetReg(6, 0x100);
        g.SetReg(12, 0xffff);
        g.SetReg(13, 0x8001);
        g.WriteReg(0x301e, 0);
        g.WriteReg(0x301f, 0x80);
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000000; ++i)
            g.RunMasterCycles(128);
        const double elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start).count();
        Uint64 saved = hash;
        hash = 14695981039346656037ULL;
        // Public state avoids stack padding differences in benchmark mode.
        for (int i=0;i<16;++i) { const Uint16 v=g.GetReg(i); digest(&v,sizeof(v)); }
        digest(ram,sizeof(ram));
        printf("benchmark %s CLSR=%u: %.4f s, GO=%u, digest=%016llx\n",
               names[workload], speed, elapsed, (unsigned)g.IsRunning(), (unsigned long long)hash);
        hash = saved;
    }
    }
}
int main(int argc, char **argv)
{
    guestStateOnly = argc == 2 && strcmp(argv[1], "--guest-state") == 0;
    if (argc == 1 || guestStateOnly) { compareFixture(); compareRegisterSpans(); comparePixelAddr(); compareMemory(); compareOperandEdges(); compareFlagEdges(); comparePairEdges(); compareEventEdges(); compareBlockEdges(); compareWideBlockEdges(); compareExactKernelEdges(); comparePlotSpans(); compareKernelReentry(); compareFetchLineProof(); compareFetchRanges(); compareTextureLoops(); compareRomCopyLoops(); compareEdgeLoops(); compareSnapshotRestore(); compareRomBankEdges(); compareProgramBinding(); }
    benchmark();
    return 0;
}
