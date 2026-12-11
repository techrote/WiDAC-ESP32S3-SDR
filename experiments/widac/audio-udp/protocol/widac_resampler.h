#ifndef WIDAC_RESAMPLER_H
#define WIDAC_RESAMPLER_H
#include <stdint.h>
/* Eight input frames x[-3]..x[4] for linear/cubic/FIR8, sixteen frames
 * x[-7]..x[8] for FIR16. Position x[0]+fraction_q32, identical stereo phase.
 * Caller supplies the window selected by kind. No allocation or float. */
typedef enum {
    WIDAC_RESAMPLER_LINEAR_Q32 = 0,
    WIDAC_RESAMPLER_CUBIC = 1,
    WIDAC_RESAMPLER_FIR8 = 2,
    WIDAC_RESAMPLER_FIR16 = 3
} widac_resampler_kind_t;
void widac_resampler_stereo(const int16_t window[][2], uint32_t fraction_q32,
                            widac_resampler_kind_t kind, int16_t out[2],
                            uint32_t *clipped_samples);
unsigned widac_resampler_lookahead(widac_resampler_kind_t kind);
const char *widac_resampler_name(widac_resampler_kind_t kind);
#endif
