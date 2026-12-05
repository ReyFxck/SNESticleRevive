#ifndef SNPPUOPTCACHE_H
#define SNPPUOPTCACHE_H
#include "snppuvramstamp.h"

/* Mode 2, 8x8 4bpp, no mosaic. Keys contain all source coordinates and
   tilemap layouts, not an approximate hash. Page stamps are conservative:
   a write to any relevant 1K-word page invalidates the decoded line.
   CHR writes within a relevant page fall back to exact 16-word tile stamps.
   Writes to unrelated VRAM pages do not invalidate the entry. */
struct SnesPPUOptLineKey
{
    Uint32 scroll, offsetScroll, layout;
};

static inline SnesPPUOptLineKey SnesPPUOptMakeKey(
    const SnesBGInfoT &bg, const SnesBGInfoT &offset, Bool offsetActive = TRUE, Uint32 line = 0)
{
    SnesPPUOptLineKey key;
    // Without OPT, the tile fetch sees only the wrapped world coordinates.
    // A vertical scroll can reuse an unchanged world row on another scanline.
    key.scroll = offsetActive ? (bg.uScrollX | (bg.uScrollY << 10)) :
        ((bg.uScrollX & 511u) | (((bg.uScrollY + line) & 511u) << 10));
    key.offsetScroll = offsetActive ? (offset.uScrollX | (offset.uScrollY << 10)) : 0;
    key.layout = ((bg.uScrAddr >> 10) & 31u) | (bg.uScrSize << 5) |
        ((bg.uChrAddr >> 12) << 15);
    if (offsetActive)
        key.layout |= (1u << 18) | (((offset.uScrAddr >> 10) & 31u) << 7) |
            (offset.uScrSize << 12) | (offset.uChrSize << 14);
    return key;
}

static inline Uint32 SnesPPUOptMapPages(const SnesBGInfoT &bg)
{
    const Uint32 base = (bg.uScrAddr >> 10) & 31u;
    const Uint32 count = bg.uScrSize == 3 ? 4u : (bg.uScrSize ? 2u : 1u);
    // 1/2/4 consecutive pages with 32-page circular addressing.
    const Uint32 low = (1u << count) - 1u;
    return (low << base) | (base ? low >> (32u - base) : 0u);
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

/* Scanline cache entries often come from the same prior frame and share
   the same current VRAM epoch. Memoize their changed-page mask only after
   a repeated epoch pair: streaming per-line writes keep the short walk. */
struct SnesPPUOptPageMemo
{
    struct Slot { Uint32 now, since, bits, ready; } slots[4];

    Bool TryGet(const SnesPPUVramStampT &vram, Uint32 since, Uint32 &bits)
    {
        Slot &slot = slots[(since ^ (since >> 2)) & 3u];
        if (slot.now != vram.uEpoch || slot.since != since)
        {
            slot.now = vram.uEpoch;
            slot.since = since;
            slot.ready = 0;
            return FALSE;
        }
        if (!slot.ready)
        {
            Uint32 dirty = 0;
            for (Uint32 i = 0; i < 32; ++i)
                if (vram.uPages[i] > since) dirty |= 1u << i;
            slot.bits = dirty;
            slot.ready = 1;
        }
        bits = slot.bits;
        return TRUE;
    }
};

/* Keep tile-map descriptors separate from decoded pixel rows: an upload
   changes CHR data without changing the map or the offset source. This
   cache is only used for eligible Mode 2 OPT lines, with exact keys and
   both map page sets. It is invalidated independently of CHR writes. */
// One policy per BG, rather than per scanline. Pixel cache hits can hide
// the second use of an individual map row, so a per-row admission rule
// would discard useful descriptors. Probe 1024 actual map requests, then
// temporarily bypass a persistently unproductive map cache.
struct SnesPPUOptMapPolicy
{
    Uint16 samples, skip;
    Uint8 hadHit, backoff;

    Bool Probe()
    {
        if (skip) { --skip; return FALSE; }
        return TRUE;
    }

    void Record(Bool hit)
    {
        hadHit |= hit;
        if (++samples == 1024)
        {
            if (!hadHit)
            {
                skip = (Uint16)(256u << backoff);
                if (backoff < 2) ++backoff;
            }
            else backoff = 0;
            samples = 0;
            hadHit = 0;
        }
    }
};

struct SnesPPUOptMapEntry
{
    SnesPPUOptLineKey key;
    Uint32 epoch, pages;
    SnesRenderTileT tiles[33];

    Bool Matches(const SnesPPUOptLineKey &k, const SnesPPUVramStampT &vram)
    {
        if (!epoch || key.scroll != k.scroll ||
            key.offsetScroll != k.offsetScroll || key.layout != k.layout ||
            !SnesPPUOptPagesUnchanged(vram, pages, epoch)) return FALSE;
        epoch = vram.uEpoch;
        return TRUE;
    }

    void Store(const SnesPPUOptLineKey &k, const SnesBGInfoT &bg,
        const SnesBGInfoT &offset, const SnesPPUVramStampT &vram)
    {
        key = k;
        epoch = vram.uEpoch;
        pages = SnesPPUOptMapPages(bg) | SnesPPUOptMapPages(offset);
    }
};

struct SnesPPUOptLineEntry
{
    SnesPPUOptLineKey key;
    Uint32 epoch, mapPages, chrPages;
    Uint16 blocks[33];
    Uint8 count, misses, cooldown, observed, maskClass, backoff;
    // The compositor consumes this exact plane layout. Cache hits can
    // borrow a row directly rather than copying 264 bytes and two masks.
    SNMaskT planes[SNPPU_BGPLANE_NUM] _ALIGN(16);

    Bool SameKey(const SnesPPUOptLineKey &k) const
    {
        return key.scroll == k.scroll && key.offsetScroll == k.offsetScroll &&
               key.layout == k.layout;
    }

    Bool Matches(const SnesPPUOptLineKey &k, const SnesPPUVramStampT &vram, SnesPPUOptPageMemo *memo = NULL)
    {
        if (!epoch || !SameKey(k)) return FALSE;
        if (epoch != vram.uEpoch)
        {
            Uint32 dirtyPages = 0;
            const Bool known = memo && memo->TryGet(vram, epoch, dirtyPages);
            if (known ? (dirtyPages & mapPages) != 0 :
                !SnesPPUOptPagesUnchanged(vram, mapPages, epoch)) return FALSE;
            // If a CHR page was written, check the actual 16-word 4bpp tiles
            // before throwing the entry away. Other tiles in that page
            // may have changed while all fetched characters remain intact.
            if (known ? (dirtyPages & chrPages) != 0 :
                !SnesPPUOptPagesUnchanged(vram, chrPages, epoch))
                for (Uint32 i = 0; i < count; ++i)
                    if (vram.uBlocks[blocks[i]] > epoch) return FALSE;
        }
        epoch = vram.uEpoch;
        misses = cooldown = backoff = 0;
        return TRUE;
    }

    Bool ShouldStore(const SnesPPUOptLineKey &k)
    {
        // A changing key or repeatedly rewritten tile set can make cache
        // validation/store pure overhead. Back off progressively on sustained
        // writes (3, 7, 15 probes), then sample again. A hit resets backoff.
        epoch = 0;
        if (!observed || !SameKey(k))
        {
            observed = 1;
            key = k;
            misses = cooldown = backoff = 0;
            return FALSE;
        }
        if (cooldown) { --cooldown; return FALSE; }
        if (++misses >= 3)
        {
            misses = 0;
            cooldown = (Uint8)((1u << (backoff + 2)) - 1u);
            if (backoff < 2) ++backoff;
            key = k;
            return FALSE;
        }
        key = k;
        return TRUE;
    }

    void SetDependencies(const SnesBGInfoT &bg, const SnesBGInfoT &offset,
                         const SnesRenderTileT *tiles, Bool offsetActive = TRUE)
    {
        mapPages = SnesPPUOptMapPages(bg);
        if (offsetActive) mapPages |= SnesPPUOptMapPages(offset);
        chrPages = 0;
        count = 0;
        Uint32 previous = 0xffffffffu;
        for (Uint32 i = 0; i < 33; ++i)
        {
            // One 4bpp tile is exactly one aligned 16-word stamp.
            // Changes to its neighboring tile cannot invalidate this entry.
            const Uint32 block = ((bg.uChrAddr >> 4) + (Uint32)tiles[i].uTile) & 2047u;
            if (block == previous) continue;
            blocks[count++] = (Uint16)block;
            chrPages |= 1u << (block >> 6);
            previous = block;
        }
    }
};
/* Ordinary 8x8 map rows share their 33 tile descriptors across fine Y
   and fine X. Reuse the exact dependency list for consecutive stores
   within the same epoch. Never use this for per-column offset fetches. */
struct SnesPPUOptDependencyMemo
{
    Uint32 epoch, coarse, layout, mapPages, chrPages;
    Uint16 blocks[33];
    Uint8 count;

    void Set(SnesPPUOptLineEntry &entry, const SnesBGInfoT &bg,
        const SnesBGInfoT &offset, const SnesRenderTileT *tiles,
        Bool offsetActive, Uint32 now)
    {
        if (offsetActive)
        {
            entry.SetDependencies(bg, offset, tiles, TRUE);
            return;
        }
        const Uint32 world = entry.key.scroll & ~((7u << 10) | 7u);
        if (epoch != now || coarse != world || layout != entry.key.layout)
        {
            entry.SetDependencies(bg, offset, tiles, FALSE);
            epoch = now;
            coarse = world;
            layout = entry.key.layout;
            mapPages = entry.mapPages;
            chrPages = entry.chrPages;
            count = entry.count;
            memcpy(blocks, entry.blocks, count * sizeof(blocks[0]));
            return;
        }
        entry.mapPages = mapPages;
        entry.chrPages = chrPages;
        entry.count = count;
        memcpy(entry.blocks, blocks, count * sizeof(blocks[0]));
    }
};

#endif
