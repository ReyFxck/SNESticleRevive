// Differential test of contiguous low/high VRAM DMA lane writes.
#include "snppuvramlane.h"
#include <cstdio>
#include <cstring>
#include <cassert>

static Uint32 seed = 0x37888291u;
static Uint32 random32() {
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return seed;
}

int main() {
    static Uint16 ref[32768], actual[32768];
    static Uint8 data[32768];
    for (unsigned trial = 0; trial < 4096; ++trial) {
        const Uint32 start = random32() & 65535u;
        const unsigned shift = (trial & 1) * 8;
        const Uint32 count = trial % 16 == 0 ? 32768 :
            trial % 16 == 1 ? 0 : trial % 16 == 2 ? 1 : random32() % 1025;
        for (unsigned i = 0; i < 32768; ++i) ref[i] = (Uint16)random32();
        memcpy(actual, ref, sizeof(ref));
        Uint32 first = count, end = 0, identical = 0;
        const Uint16 mask = (Uint16)(0xffu << shift);
        for (Uint32 i = 0; i < count; ++i) {
            Uint16 &word = ref[(start + i) & 0x7fff];
            if (trial % 5 == 0 || (random32() & 3) == 0)
                data[i] = (Uint8)(word >> shift);
            else
                data[i] = (Uint8)random32();
            const Uint16 next = (Uint16)((word & ~mask) | ((Uint16)data[i] << shift));
            if (next == word) ++identical;
            else { if (first == count) first = i; end = i + 1; }
            word = next;
        }
        const SnesPPUVramLaneResult got = shift
            ? SnesPPUCopyVRAMLane<8>(actual, start, data, count)
            : SnesPPUCopyVRAMLane<0>(actual, start, data, count);
        assert(!memcmp(ref, actual, sizeof(ref)));
        assert(got.first == first && got.end == end && got.identical == identical);
    }
    std::puts("4096 VRAM lane DMA differential cases passed");
}
