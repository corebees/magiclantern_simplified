#ifndef RAWPHOTO_STATS_H
#define RAWPHOTO_STATS_H

#include <stdint.h>
#include <stddef.h>

enum {
    RP42_ROWS = 24,
    RP42_COLS = 32,
    RP42_GROUP_BYTES = 14,
    RP42_BYTES = 10752,
    RP42_GREEN_COUNT = 3072,
    RP42_BINS = 256
};

/*
 * Caller-owned workspace.
 * Input must be a complete, immutable R41 S768 snapshot.
 * No Canon pointers, FIO, allocator, or global raw_info.
 * The S768 plan starts each row pair on an even sensor row.
 */
struct rp42_stats
{
    uint16_t green[RP42_GREEN_COUNT];
    uint16_t hist[RP42_BINS];
    uint16_t count;
    uint16_t minimum;
    uint16_t maximum;
    uint16_t valid;
};

static inline void rp42_unpack(
    const uint8_t *src, uint16_t out[8])
{
    uint32_t acc = 0;
    unsigned bits = 0;
    unsigned n = 0;

    for (unsigned i = 0; i < 7; i++)
    {
        uint32_t w =
            (uint32_t)src[2*i] |
            ((uint32_t)src[2*i+1] << 8);

        acc = (acc << 16) | w;
        bits += 16;

        while (bits >= 14)
        {
            bits -= 14;
            out[n++] = (uint16_t)
                ((acc >> bits) & 16383u);
        }

        acc &= (1u << bits) - 1u;
    }
}

static inline int rp42_analyze(
    const uint8_t *data,
    size_t bytes,
    unsigned rows,
    int capture_valid,
    struct rp42_stats *out)
{
    if (!out)
        return 0;

    out->valid = 0;
    out->count = 0;
    out->minimum = 0;
    out->maximum = 0;

    for (unsigned i = 0; i < RP42_BINS; i++)
        out->hist[i] = 0;

    if (!data ||
        bytes != RP42_BYTES ||
        rows != RP42_ROWS ||
        capture_valid != 1)
        return 0;

    unsigned n = 0;
    unsigned lo = 16383;
    unsigned hi = 0;

    for (unsigned row = 0; row < RP42_ROWS; row++)
    {
        for (unsigned col = 0; col < RP42_COLS; col++)
        {
            uint16_t pixels[8];

            rp42_unpack(
                data + (row * RP42_COLS + col)
                       * RP42_GROUP_BYTES,
                pixels);

            unsigned first = 1u - (row & 1u);

            for (unsigned i = first; i < 8; i += 2)
            {
                unsigned v = pixels[i];

                out->green[n++] = (uint16_t)v;
                out->hist[v >> 6]++;

                if (v < lo) lo = v;
                if (v > hi) hi = v;
            }
        }
    }

    if (n != RP42_GREEN_COUNT)
        return 0;

    out->count = (uint16_t)n;
    out->minimum = (uint16_t)lo;
    out->maximum = (uint16_t)hi;
    out->valid = 1;

    return 1;
}

/*
 * Exact order statistic on sampled green pixels.
 * Rank is one-based. Refine only the selected 64-ADU bin.
 */
static inline int rp42_rank(
    const struct rp42_stats *s,
    unsigned rank)
{
    if (!s || !s->valid ||
        s->count != RP42_GREEN_COUNT ||
        !rank || rank > s->count)
        return -1;

    unsigned bucket = 0;
    unsigned before = 0;

    for (; bucket < RP42_BINS; bucket++)
    {
        unsigned next = before + s->hist[bucket];

        if (next >= rank)
            break;

        before = next;
    }

    if (bucket == RP42_BINS)
        return -1;

    uint16_t fine[64] = {0};

    for (unsigned i = 0; i < s->count; i++)
    {
        unsigned v = s->green[i];

        if ((v >> 6) == bucket)
            fine[v & 63u]++;
    }

    unsigned cumulative = before;

    for (unsigned i = 0; i < 64; i++)
    {
        cumulative += fine[i];

        if (cumulative >= rank)
            return (int)(bucket * 64u + i);
    }

    return -1;
}

static inline int rp42_percentile(
    const struct rp42_stats *s,
    unsigned percentile_x10)
{
    if (!s || !s->valid || percentile_x10 > 1000)
        return -1;

    unsigned rank =
        ((unsigned)s->count * percentile_x10 + 999u)
        / 1000u;

    if (!rank)
        rank = 1;

    return rp42_rank(s, rank);
}

/*
 * Compare upstream's rank rule on the SAME sample set.
 * This does not imply full-raster or speed-mode parity.
 */
static inline int rp42_upstream_rank_rule(
    const struct rp42_stats *s,
    unsigned percentile_x10)
{
    if (!s || !s->valid || percentile_x10 > 1000)
        return -1;

    int rank =
        (int)((unsigned)s->count * percentile_x10 / 1000u)
        - 2;

    if (rank <= 0)
        return 0;

    return rp42_rank(s, (unsigned)rank);
}

#endif
