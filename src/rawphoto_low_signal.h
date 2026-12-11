#ifndef RAWPHOTO_LOW_SIGNAL_H
#define RAWPHOTO_LOW_SIGNAL_H

#include "rawphoto_adaptive.h"

/* Provisional near-black threshold, in net Bayer ADU. */
#define RP_LOW_SIGNAL_MAX 8u

static int rp_low_signal(unsigned p50)
{
    return p50 <= RP_LOW_SIGNAL_MAX;
}

/*
 * Zero is a deliberately excluded frame.
 * Never fit across an excluded frame.
 * Every valid run uses the original Adaptive algorithm.
 */
static int rp_low_signal_fit(
    const unsigned *p50, unsigned n,
    float *ev, float *correction,
    unsigned char *cut,
    unsigned window, float guard_ev)
{
    if (!p50 || !n || !ev || !correction || !cut ||
        window < 3 || window > 31 || !(window & 1u) ||
        guard_ev < 0.0f || guard_ev > 1.2f)
        return -1;

    int total_cuts = 0;

    for (unsigned a = 0; a < n; )
    {
        if (!p50[a])
        {
            ev[a] = 0.0f;
            correction[a] = 0.0f;
            cut[a] = 0;
            ++a;
            continue;
        }

        unsigned b = a + 1;

        while (b < n && p50[b])
            ++b;

        int rc = rp_adaptive_fit(
            p50 + a, b-a,
            ev + a, correction + a, cut + a,
            window, guard_ev);

        if (rc < 0)
            return -1;

        total_cuts += rc;
        a = b;
    }

    return total_cuts;
}

#endif
