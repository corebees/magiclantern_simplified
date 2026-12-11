#ifndef RAWPHOTO_EV_H
#define RAWPHOTO_EV_H
#include <stdint.h>

/* Input positivo a 14 bit. Risultato in stop Q16. */
static inline int32_t rp45_log2_q16(uint32_t value)
{
    int32_t result = 0;
    while (value < 32768u) {
        value <<= 1;
        result -= 65536;
    }
    result += 15 * 65536;
    for (int bit = 15; bit >= 0; --bit) {
        value = (value * value) >> 15;
        if (value >= 65536u) {
            value >>= 1;
            result += 1 << bit;
        }
    }
    return result;
}

static inline int rp45_ev_q16(uint16_t reference, uint16_t measured, int32_t *out)
{
    if (!out || !reference || !measured || reference > 16383 || measured > 16383)
        return 0;
    *out = rp45_log2_q16(reference) - rp45_log2_q16(measured);
    return 1;
}
#endif
