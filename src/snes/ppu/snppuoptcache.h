#ifndef SNPPUOPTCACHE_H
#define SNPPUOPTCACHE_H
#include "snppuvramstamp.h"

/* Mode 2, 8x8 4bpp, no mosaic. Keys contain all source coordinates and
   tilemap layouts, not an approximate hash. Page stamps are conservative:
   a write to any relevant 1K-word page invalidates the decoded line.
   CHR writes within a relevant page fall back to exact chunk stamps.
   Writes to unrelated VRAM pages do not invalidate the entry. */
struct SnesPPUOptLineKey
{
    Uint32 scroll, offsetScroll, layout;
};

static inline SnesPPUOptLineKey SnesPPUOptMakeKey(
    const SnesBGInfoT &bg, const SnesBGInfoT &offset)
{
    SnesPPUOptLineKey key;
    key.scroll = bg.uScrollX | (bg.uScrollY << 10);
    key.offsetScroll = offset.uScrollX | (offset.uScrollY << 10);
    key.layout = ((bg.uScrAddr >> 10) & 31u) | (bg.uScrSize << 5) |
        (((offset.uScrAddr >> 10) & 31u) << 7) | (offset.uScrSize << 12) |
        (offset.uChrSize << 14) | ((bg.uChrAddr >> 12) << 15);
    return key;
}

static inline Uint32 SnesPPUOptMapPages(const SnesBGInfoT &bg)
{
    const Uint32 base = (bg.uScrAddr >> 10) & 31u;
    const Uint32 count = bg.uScrSize == 3 ? 4u : (bg.uScrSize ? 2u : 1u);
    Uint32 pages = 0;
    for (Uint32 i = 0; i < count; ++i)
        pages |= 1u << ((base + i) & 31u);
    return pages;
}

static inline Bool SnesPPUOptPagesUnchanged(const SnesPPUVramStampT &vram,
    Uint32 pages, Uint32 epoch)
{
    if (epoch == vram.uEpoch) return TRUE;
    while (pages)
    {
        const Uint32 page = __builtin_ctz(pages);
        if (vram.uPages[page] > epoch) return FALSE;
        pages &= pages - 1u;
    }
    return TRUE;
}

struct SnesPPUOptLineEntry
{
    SnesPPUOptLineKey key;
    Uint32 epoch, mapPages, chrPages;
    Uint16 chunks[33];
    Uint8 count, misses, cooldown, observed;
    Uint8 pixels[264] _ALIGN(16);
    SNMaskT opaque, priority;

    Bool SameKey(const SnesPPUOptLineKey &k) const
    {
        return key.scroll == k.scroll && key.offsetScroll == k.offsetScroll &&
               key.layout == k.layout;
    }

    Bool Matches(const SnesPPUOptLineKey &k, const SnesPPUVramStampT &vram)
    {
        if (!epoch || !SameKey(k)) return FALSE;
        if (epoch != vram.uEpoch)
        {
            if (!SnesPPUOptPagesUnchanged(vram, mapPages, epoch)) return FALSE;
            // If a CHR page was written, check the actual 32-word chunks
            // before throwing the entry away. Other tiles in that page
            // may have changed while all fetched characters remain intact.
            if (!SnesPPUOptPagesUnchanged(vram, chrPages, epoch))
                for (Uint32 i = 0; i < count; ++i)
                    if (vram.uChunks32[chunks[i]] > epoch) return FALSE;
        }
        epoch = vram.uEpoch;
        misses = cooldown = 0;
        return TRUE;
    }

    Bool ShouldStore(const SnesPPUOptLineKey &k)
    {
        // A changing key or repeatedly rewritten tile set can make cache
        // validation/store pure overhead. After two misses back off for
        // three probes, then sample again. Invalidate even on bypass.
        epoch = 0;
        if (!observed || !SameKey(k))
        {
            observed = 1;
            key = k;
            misses = cooldown = 0;
            return FALSE;
        }
        if (cooldown) { --cooldown; return FALSE; }
        if (++misses >= 3)
        {
            misses = 0;
            cooldown = 3;
            key = k;
            return FALSE;
        }
        key = k;
        return TRUE;
    }

    void SetDependencies(const SnesBGInfoT &bg, const SnesBGInfoT &offset,
                         const SnesRenderTileT *tiles)
    {
        mapPages = SnesPPUOptMapPages(bg) | SnesPPUOptMapPages(offset);
        chrPages = 0;
        count = 0;
        Uint32 previous = 0xffffffffu;
        for (Uint32 i = 0; i < 33; ++i)
        {
            // One 4bpp tile is 16 aligned words: both plane pairs always
            // belong to the same aligned 32-word chunk.
            const Uint32 chunk = ((bg.uChrAddr + (Uint32)tiles[i].uTile * 16u) >> 5) & 1023u;
            if (chunk == previous) continue;
            chunks[count++] = (Uint16)chunk;
            chrPages |= 1u << (chunk >> 5);
            previous = chunk;
        }
    }
};
#endif
