#ifndef WIDAC_PACKET_RECOVERY_H
#define WIDAC_PACKET_RECOVERY_H
#include "widac_audio_recovery.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
/* Playout task owns this state. Distinct from any ASRC recovery state. These
 * counters describe generated PCM before ring admission, never host delivery. */
typedef struct {
    widac_audio_recovery_t signal;
    uint32_t generation;
    bool have_generation;
    uint64_t unavailable_frames;
    uint64_t concealed_frames;
    uint64_t hard_zero_frames;
    uint64_t recovery_modified_frames;
    uint64_t original_input_frames;
    uint32_t epoch_resets;
} widac_packet_recovery_t;

static inline void widac_packet_recovery_init_mode(widac_packet_recovery_t *r,
                                                   widac_audio_recovery_mode_t mode)
{
    memset(r, 0, sizeof(*r));
    widac_audio_recovery_init_mode(&r->signal, mode);
}

static inline void widac_packet_recovery_init(widac_packet_recovery_t *r)
{
    widac_packet_recovery_init_mode(r, WIDAC_RECOVERY_AR2);
}

static inline void widac_packet_recovery_apply(widac_packet_recovery_t *r,
    int16_t *samples, uint32_t frames, bool missing, uint32_t generation)
{
    if (!r->have_generation || r->generation != generation) {
        const widac_audio_recovery_mode_t mode = r->signal.mode;
        widac_audio_recovery_init_mode(&r->signal, mode);
        r->generation = generation;
        r->have_generation = true;
        ++r->epoch_resets;
    }
    const uint64_t before_missing = r->signal.unavailable_output_frames;
    const uint64_t before_concealed = r->signal.concealed_frames;
    const uint64_t before_zero = r->signal.hard_zero_frames;
    const uint64_t before_modified = r->signal.recovery_modified_frames;
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t original[2] = {samples[2u*i], samples[2u*i+1u]};
        widac_audio_recovery_process(&r->signal, missing ? NULL : original,
            !missing, samples + 2u*i);
    }
    r->unavailable_frames += r->signal.unavailable_output_frames - before_missing;
    r->concealed_frames += r->signal.concealed_frames - before_concealed;
    r->hard_zero_frames += r->signal.hard_zero_frames - before_zero;
    r->recovery_modified_frames += r->signal.recovery_modified_frames - before_modified;
    if (!missing) r->original_input_frames += frames;
}
#endif
