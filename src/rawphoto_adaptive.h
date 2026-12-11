#ifndef RAWPHOTO_ADAPTIVE_H
#define RAWPHOTO_ADAPTIVE_H

#include <math.h>

#define RP_ADAPTIVE_WINDOW 7
#define RP_ADAPTIVE_GUARD_EV 0.6f

static float rp_adaptive_median3(float a, float b, float c)
{
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    return a > b ? a : b;
}

static int rp_adaptive_fit(
    const unsigned *p50, unsigned n,
    float *ev, float *correction,
    unsigned char *cut,
    unsigned window, float guard_ev)
{
    if (window < 3 || window > 31 || !(window & 1u) ||
        guard_ev < 0.0f || guard_ev > 1.2f)
        return -1;

    if (!p50 || !ev || !correction || !cut || !n)
        return -1;

    for (unsigned i = 0; i < n; ++i)
        if (!p50[i] || p50[i] > 16383u)
            return -1;

    for (unsigned i = 0; i < n; ++i)
    {
        ev[i] = log2f((float)p50[i]);
        cut[i] = 0;
    }

    int cuts = 0;

    for (unsigned i = 3; guard_ev > 0.0f && i + 2 < n; ++i)
    {
        float prev = rp_adaptive_median3(
            ev[i-3], ev[i-2], ev[i-1]);

        float next = rp_adaptive_median3(
            ev[i], ev[i+1], ev[i+2]);

        if (fabsf(ev[i] - ev[i-1]) >= guard_ev &&
            fabsf(next - prev) >= guard_ev)
        {
            cut[i] = 1;
            ++cuts;
        }
    }

    for (unsigned a = 0; a < n; )
    {
        unsigned b = a + 1;
        while (b < n && !cut[b])
            ++b;

        unsigned k = b - a;
        if (k > window)
            k = window;

        for (unsigned i = a; i < b; ++i)
        {
            unsigned l = i-a >= k/2 ? i-k/2 : a;
            if (l > b-k)
                l = b-k;

            const float mx = (float)(k-1) * 0.5f;
            float sy = 0.0f;
            float sxy = 0.0f;
            float sxx = 0.0f;

            for (unsigned j = 0; j < k; ++j)
            {
                float x = (float)j - mx;
                float y = ev[l+j] - ev[i];

                sy += y;
                sxy += x*y;
                sxx += x*x;
            }

            correction[i] = sy / (float)k;

            if (sxx > 0.0f)
                correction[i] +=
                    (sxy / sxx) * ((float)(i-l) - mx);
        }
        a = b;
    }

    return cuts;
}
#endif
