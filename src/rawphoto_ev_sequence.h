#ifndef RAWPHOTO_EV_SEQUENCE_H
#define RAWPHOTO_EV_SEQUENCE_H
#include "rawphoto_ev.h"

/* Inizializzare a zero all'inizio di ogni serie. */
static inline int rp46_measure(uint16_t *reference, uint16_t median, int32_t *ev)
{
    if (!reference)
        return 0;
    uint16_t baseline = *reference ? *reference : median;
    if (!rp45_ev_q16(baseline, median, ev))
        return 0;
    *reference = baseline;
    return 1;
}
#endif
