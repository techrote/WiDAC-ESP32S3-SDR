#ifndef WIDAC_ADAPTIVE_CLOCK_H
#define WIDAC_ADAPTIVE_CLOCK_H
#include "widac_frame_ring.h"
#include "widac_resampler.h"
#include "widac_audio_recovery.h"
#define WIDAC_RATE_POINTS 32u
typedef enum {
    WIDAC_RATE_OBSERVER_STABLE = 0,       /* Original integer-filter reference. */
    WIDAC_RATE_OBSERVER_STABLE_Q16 = 1,   /* Same window, fractional smoothing. */
    WIDAC_RATE_OBSERVER_TRACKING = 2      /* Shorter window for varying clocks. */
} widac_rate_observer_profile_t;
/* Feed accepted monotonic arrivals BEFORE jitter buffering. output_frontier
 * counts actual USB callback frames in this epoch. Timestamps only gate
 * observations, so clocks need not be synchronized. Caller owns this object
 * and publishes estimate_ppm/valid separately to the callback. */
typedef struct {
    uint64_t source[WIDAC_RATE_POINTS];
    uint64_t output[WIDAC_RATE_POINTS];
    uint64_t source_origin;
    uint64_t output_origin;
    uint64_t last_source;
    uint64_t last_sender_us;
    uint64_t last_arrival_us;
    uint64_t last_output;
    uint64_t last_output_change_us;
    uint64_t bin_start_us;
    uint64_t bin_source_sum;
    uint64_t bin_output_sum;
    uint32_t bin_count;
    uint32_t point_count;
    uint32_t next_point;
    uint32_t generation;
    int32_t estimate_ppm;
    int32_t raw_ppm;
    bool have_origin;
    bool valid;
    uint32_t accepted_observations;
    uint32_t rejected_observations;
    uint32_t resets;
    uint32_t estimates;
    int32_t estimate_ppm_q16;
    uint8_t profile;
    uint8_t regression_points;
    uint8_t minimum_points;
    uint8_t smoothing_divisor;
    /* Optional phase-assisted demand-clock coordinate. Not delivered frames. */
    uint64_t phase_output_frame;
    uint64_t phase_output_time_us;
    uint32_t phase_generation;
    uint32_t phase_us_per_frame_q16;
    uint32_t phase_good_intervals;
    uint32_t phase_projected_observations;
    uint32_t phase_invalid_intervals;
    uint32_t phase_monotonic_clamps;
    bool phase_have_anchor;
} widac_rate_observer_t;
void widac_rate_observer_init(widac_rate_observer_t *observer);
void widac_rate_observer_init_profile(widac_rate_observer_t *observer,
                                      widac_rate_observer_profile_t profile);
bool widac_rate_observer_update(widac_rate_observer_t *observer,
                                uint64_t source_frontier,
                                uint64_t sender_time_us,
                                uint64_t arrival_time_us,
                                uint64_t output_frontier,
                                uint32_t generation, bool eligible);
/* Additive alternative: timestamp and frontier must be one coherent snapshot
 * at actual microphone callback demand, in the same monotonic clock domain as
 * arrival_time_us. Callback phase is projected only as a regression coordinate.
 * No sample-delivery or loss counter may use the projected coordinate. */
bool widac_rate_observer_update_phase(widac_rate_observer_t *observer,
                                      uint64_t source_frontier,
                                      uint64_t sender_time_us,
                                      uint64_t arrival_time_us,
                                      uint64_t output_frontier,
                                      uint64_t output_event_us,
                                      uint32_t generation, bool eligible);
typedef struct {
    widac_asrc_t core; /* Snapshot preserves historical Report 8 field meanings. */
    widac_resampler_kind_t kernel;
    bool recovery_enabled;
    bool rate_valid;
    bool disturbed;
    bool gentle_phase_servo;
    bool v2_control_dynamics;
    int32_t rate_ppm;
    uint32_t target_frames;
    int16_t history[7][2];
    uint32_t history_count;
    widac_audio_recovery_t recovery;
    uint64_t ring_supported_output_frames;
    uint64_t priming_zero_frames;
    uint64_t unavailable_output_frames;
    uint64_t consumed_input_frames;
    uint32_t clipped_samples;
    uint32_t target_changes;
    uint32_t invalid_ring_resets;
} widac_adaptive_asrc_t;
void widac_adaptive_asrc_init(widac_adaptive_asrc_t *state,
                             widac_resampler_kind_t kernel, bool recovery);
/* Coherent observer snapshot under caller's audio lock. disturbed freezes
 * integral growth. Packet queue target must not drive the PCM ring target. */
/* Isolate predecessor PI dynamics: P3/I3, no extra rate slew. Defaults false.
 * With no feedforward and fixed target, controller/phase match real v2.
 * Kernel and accounting remain the selected new-reader implementation. */
void widac_adaptive_asrc_set_v2_control(widac_adaptive_asrc_t *state, bool enabled);
void widac_adaptive_asrc_set_phase_servo(widac_adaptive_asrc_t *state, bool enabled);
void widac_adaptive_asrc_set_rate(widac_adaptive_asrc_t *state,
                                 int32_t rate_ppm, bool valid, bool disturbed);
/* Returns outputs supported by ring samples, EXCLUDING unavailable frames
 * even if concealment renders sound. Ring samples can already include
 * transport-generated PCM; this is not an original-source delivery oracle.
 * underflow includes unavailable output and priming, preserving v1/v2.
 * Caller serializes lifecycle resets with both ring owners. */
uint32_t widac_frame_ring_read_adaptive(widac_frame_ring_t *ring,
                                      widac_adaptive_asrc_t *state,
                                      int16_t *stereo_out, uint32_t frames,
                                      uint32_t target_frames,
                                      uint32_t *underflow_frames);
#endif
