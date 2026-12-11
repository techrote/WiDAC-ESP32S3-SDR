#ifndef WIDAC_RESAMPLER_H
#define WIDAC_RESAMPLER_H
#include <stdint.h>
/* Eight frames x[-3]..x[4], position x[0]+fraction_q32. The same phase is
 * used for both channels. No allocation, floating point, or mutable table. */
typedef enum {
    WIDAC_RESAMPLER_LINEAR_Q32 = 0,
    WIDAC_RESAMPLER_CUBIC = 1,
    WIDAC_RESAMPLER_FIR8 = 2
} widac_resampler_kind_t;
void widac_resampler_stereo(const int16_t window[8][2], uint32_t fraction_q32,
                            widac_resampler_kind_t kind, int16_t out[2],
                            uint32_t *clipped_samples);
unsigned widac_resampler_lookahead(widac_resampler_kind_t kind);
const char *widac_resampler_name(widac_resampler_kind_t kind);
#endif
