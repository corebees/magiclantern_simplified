#ifndef RAWPHOTO_CAPTURE_PLAN_H
#define RAWPHOTO_CAPTURE_PLAN_H

#include <stdint.h>
#include <stddef.h>

enum {
    RP_WIDTH = 6880,
    RP_HEIGHT = 4544,
    RP_PITCH = 12068,
    RP_GROUP = 14
};

#define RP_AVAILABLE UINT64_C(54836978)

static inline int rp_span(uint32_t x, uint32_t y,
            uint32_t groups, uint64_t available,
            uint64_t *offset, uint64_t *length)
{
    if (!offset || !length || !groups ||
        (x & 7u) ||
        x >= RP_WIDTH ||
        y >= RP_HEIGHT ||
        groups > (RP_WIDTH-x)/8u)
        return 0;

    uint64_t off =
        (uint64_t)y * RP_PITCH +
        (uint64_t)(x/8u) * RP_GROUP;

    uint64_t len =
        (uint64_t)groups * RP_GROUP;

    if (available > RP_AVAILABLE ||
        off > available ||
        len > available-off)
        return 0;

    *offset = off;
    *length = len;
    return 1;
}

static inline int rp_plan_offset(
    uint32_t x, uint32_t y, uint32_t *offset)
{
    uint64_t off, len;

    if (!offset ||
        !rp_span(x, y, 1, RP_AVAILABLE, &off, &len) ||
        len != RP_GROUP || off > UINT32_MAX)
        return 0;

    *offset = (uint32_t)off;
    return 1;
}

#endif
