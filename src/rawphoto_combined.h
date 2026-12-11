#ifndef RAWPHOTO_COMBINED_H
#define RAWPHOTO_COMBINED_H
#include "rawphoto_stats.h"

struct rp44_result {
    uint16_t black, raw[4], corrected[4];
};

/* One-based rank in an array of 14-bit values. */
static inline unsigned rp44_select(const uint16_t *values, unsigned count,
                                   unsigned rank, uint16_t hist[256])
{
    uint16_t *coarse = hist, *fine = hist + 128;
    for (unsigned i = 0; i < 256; ++i) hist[i] = 0;
    for (unsigned i = 0; i < count; ++i)
        ++coarse[values[i] >> 7];
    unsigned bucket = 0;
    while (rank > coarse[bucket])
        rank -= coarse[bucket++];
    for (unsigned i = 0; i < count; ++i)
        if ((values[i] >> 7) == bucket)
            ++fine[values[i] & 127];
    unsigned low = 0;
    while (rank > fine[low])
        rank -= fine[low++];
    return bucket * 128 + low;
}

static inline int rp44_measure(const uint8_t *grid, size_t bytes,
                               unsigned rows, int valid,
                               struct rp42_stats *work, struct rp44_result *out)
{
    if (!out) return 0;
    *out = (struct rp44_result){0};
    if (!grid || !work || bytes != RP42_BYTES || rows != RP42_ROWS || valid != 1)
        return 0;
    unsigned scene = 0, end = RP42_GREEN_COUNT;
    for (unsigned row = 0; row < RP42_ROWS; ++row) {
        for (unsigned col = 0; col < RP42_COLS; ++col) {
            uint16_t pixels[8];
            rp42_unpack(grid + (row * RP42_COLS + col) * RP42_GROUP_BYTES, pixels);
            int margin = ((0x00c0c0c3u >> row) & 1u) && col < 4;
            for (unsigned j = 1 - (row & 1); j < 8; j += 2) {
                if (margin) work->green[--end] = pixels[j];
                else work->green[scene++] = pixels[j];
            }
        }
    }
    if (scene != 2944 || end != scene) return 0;
    out->black = rp44_select(work->green + end, 128, 64, work->hist);
    static const unsigned percent[] = {10, 50, 90, 99};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned rank = (scene * percent[i] + 99) / 100;
        unsigned value = rp44_select(work->green, scene, rank, work->hist);
        out->raw[i] = value;
        out->corrected[i] = value > out->black ? value - out->black : 0;
    }
    return 1;
}
#endif
