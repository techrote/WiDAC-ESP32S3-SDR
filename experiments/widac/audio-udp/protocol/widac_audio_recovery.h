#ifndef WIDAC_AUDIO_RECOVERY_H
#define WIDAC_AUDIO_RECOVERY_H
#include <stdbool.h>
#include <stdint.h>
#define WIDAC_RECOVERY_HISTORY 32u
#define WIDAC_RECOVERY_MAX_FRAMES 240u
#define WIDAC_RECOVERY_FADE_FRAMES 48u
typedef enum {
    WIDAC_RECOVERY_AR2 = 0,
    WIDAC_RECOVERY_HOLD = 1,
    WIDAC_RECOVERY_GUARDED = 2
} widac_audio_recovery_mode_t;
typedef struct {
    int16_t history[WIDAC_RECOVERY_HISTORY][2];
    uint32_t history_pos;
    uint32_t history_count;
    int32_t prediction[2][2];
    int32_t coefficient_q14;
    int32_t peak_limit;
    uint32_t gap_frames;
    uint32_t fade_remaining;
    uint32_t fade_total;
    int32_t fade_level_q15;
    int32_t step_limit;
    bool fade_predictor;
    widac_audio_recovery_mode_t mode;
    uint32_t guarded_rejections;
    uint32_t held_events;
    uint32_t last_residual_q16;
    uint32_t last_coefficient_change_q14;
    int16_t last_output[2];
    int16_t fade_origin[2];
    bool predictor_valid;
    uint64_t unavailable_output_frames;
    uint64_t concealed_frames;
    uint64_t hard_zero_frames;
    uint64_t recovery_modified_frames;
    uint64_t loss_events;
} widac_audio_recovery_t;
void widac_audio_recovery_init(widac_audio_recovery_t *state);
void widac_audio_recovery_init_mode(widac_audio_recovery_t *state,
                                    widac_audio_recovery_mode_t mode);
/* available=false never becomes original delivery, even if output is nonzero.
 * original may be NULL only when available=false. Caller owns serialization. */
void widac_audio_recovery_process(widac_audio_recovery_t *state,
                                  const int16_t original[2], bool available,
                                  int16_t output[2]);
#endif
