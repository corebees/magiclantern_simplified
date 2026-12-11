#ifndef RAWPHOTO_ADAPTIVE_STORAGE_H
#define RAWPHOTO_ADAPTIVE_STORAGE_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define RP_ADAPTIVE_INITIAL_CAPACITY 16u

struct rp_adaptive_frame
{
    int file;
    uint32_t bytes;
    char cr2[40];
};

struct rp_adaptive_storage
{
    void *block;
    struct rp_adaptive_frame *frames;
    unsigned *p50;
    float *ev;
    float *corr;
    unsigned char *cuts;

    unsigned capacity;
    unsigned count;
    int oom;
};

static size_t rp_adaptive_bytes_per_frame(void)
{
    return sizeof(struct rp_adaptive_frame)
        + sizeof(unsigned)
        + 2 * sizeof(float)
        + sizeof(unsigned char);
}

static void rp_adaptive_storage_release(
    struct rp_adaptive_storage *s,
    void (*release)(void *))
{
    if (s->block)
        release(s->block);

    memset(s, 0, sizeof(*s));
}

static int rp_adaptive_storage_reserve(
    struct rp_adaptive_storage *s,
    unsigned need,
    void *(*allocate)(size_t),
    void (*release)(void *))
{
    if (need <= s->capacity)
        return 1;

    const size_t unit = rp_adaptive_bytes_per_frame();

    unsigned cap = s->capacity
        ? s->capacity
        : RP_ADAPTIVE_INITIAL_CAPACITY;

    while (cap < need)
    {
        if (cap > ((unsigned)-1) / 2u)
            return 0;
        cap *= 2u;
    }

    /* Leave room for allocator bookkeeping. */
    if (cap > (((size_t)-1) - 1024u) / unit)
        return 0;

    unsigned char *block =
        allocate((size_t)cap * unit);

    if (!block)
        return 0;

    struct rp_adaptive_frame *frames =
        (struct rp_adaptive_frame *)block;

    unsigned *p50 = (unsigned *)(frames + cap);
    float *ev = (float *)(p50 + cap);
    float *corr = ev + cap;
    unsigned char *cuts =
        (unsigned char *)(corr + cap);

    /* Capture data must survive growth.
       Fit output is computed only after capture. */
    if (s->count)
    {
        memcpy(frames, s->frames,
               s->count * sizeof(*frames));

        memcpy(p50, s->p50,
               s->count * sizeof(*p50));
    }

    if (s->block)
        release(s->block);

    s->block = block;
    s->frames = frames;
    s->p50 = p50;
    s->ev = ev;
    s->corr = corr;
    s->cuts = cuts;
    s->capacity = cap;

    return 1;
}

#endif
