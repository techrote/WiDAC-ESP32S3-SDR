#ifndef WIDAC_ADAPTIVE_PLAYOUT_H
#define WIDAC_ADAPTIVE_PLAYOUT_H
#include "widac_jitter.h"
/* Opt-in v1-wire transport. One task-context lock owns this object AND jitter.
 * No allocations, ring access or nested locks. Queue reserve and the ASRC's
 * fixed ring target are separate. Requested reserve is opportunistic while
 * active; budget() includes ring deficit in bounded initial priming.
 * Timestamps: microseconds modulo 2^64, observations <2^63 us apart.
 * Callers must extend 32-bit clocks before this API. */
#define WIDAC_AP_DELAY_SAMPLES 32u
#define WIDAC_AP_RETIRED_SESSIONS 4u
#define WIDAC_AP_RESIDENCE_BUCKETS 17u
typedef enum { WIDAC_AP_STARTUP=0, WIDAC_AP_PRIMING=1, WIDAC_AP_ACTIVE=2,
    WIDAC_AP_DISTURBED=3, WIDAC_AP_RECOVERING=4 } widac_adaptive_playout_state_t;
typedef struct {
    bool adaptive;
    uint8_t min_reserve_packets; /* 1/2/4/8 = 5/10/20/40 ms */
    uint8_t max_reserve_packets; /* <=12; actual initial capacity is bounded */
    bool reserve_guard; /* Opt-in hold below reserve except ring safety emergency. */
    uint32_t gap_wait_us;
    uint32_t stable_decay_us;
    uint32_t outage_us;
    uint32_t margin_us;
} widac_adaptive_playout_config_t;
typedef struct {
    uint64_t received_packets, rejected_invalid, rejected_frame_index;
    uint64_t rejected_retired_session, accepted_reordered;
    uint64_t delivered_original_packets, generated_gap_packets;
    uint64_t inferred_resync_missing_packets; /* no output generated */
    uint64_t discarded_session_packets, discarded_resync_packets;
    uint64_t discarded_lifecycle_packets; /* received original PCM */
    uint64_t rebuffer_events, budget_holds, extra_budgets, pop_waits, gap_waits;
    uint64_t quantile_updates, timestamp_resets;
    uint64_t residence_total_us, residence_packets;
    uint32_t residence_min_us, residence_max_us;
    uint32_t residence_hist[WIDAC_AP_RESIDENCE_BUCKETS]; /* 5 ms bins; last >=80 */
    uint32_t target_increases, target_decreases, target_changes, state_changes;
} widac_adaptive_playout_metrics_t;
typedef struct {
    widac_adaptive_playout_config_t config;
    widac_adaptive_playout_metrics_t metrics;
    widac_adaptive_playout_state_t state;
    uint8_t reserve_packets, estimated_reserve_packets, prime_requirement_packets;
    uint8_t delay_count, delay_next, retired_count, retired_next;
    uint8_t quantile_countdown, recovery_valid_packets;
    bool have_arrival, have_forward_timestamp, urgent, gap_waiting, have_decay_time;
    uint32_t latest_sequence, retired_sessions[WIDAC_AP_RETIRED_SESSIONS];
    uint32_t transit_spread_us;
    uint64_t last_arrival_us, forward_arrival_us, forward_sender_us;
    uint64_t last_disturbance_us, last_decay_us, gap_since_us;
    int32_t relative_transit_us, transit_samples[WIDAC_AP_DELAY_SAMPLES];
    uint64_t arrival_us[WIDAC_JITTER_SLOTS];
} widac_adaptive_playout_t;
/* Invalid config returns false and installs safe fixed 10 ms defaults. */
bool widac_adaptive_playout_init(widac_adaptive_playout_t *,
                                 const widac_adaptive_playout_config_t *);
widac_adaptive_playout_config_t widac_adaptive_playout_defaults(bool adaptive,
                                                               unsigned reserve_ms);
/* Endpoint reset retains lifetime counters/retired IDs; same source may resume. */
void widac_adaptive_playout_reset(widac_adaptive_playout_t *, widac_jitter_t *, uint64_t);
bool widac_adaptive_playout_push(widac_adaptive_playout_t *, widac_jitter_t *,
                                const widac_packet_view_t *, uint64_t now_us);
/* 0..2 packets. Conservative ring snapshot is taken outside this lock. */
unsigned widac_adaptive_playout_budget(widac_adaptive_playout_t *, widac_jitter_t *,
                                       uint32_t ring_used, uint32_t fixed_ring_target,
                                       uint64_t now_us);
bool widac_adaptive_playout_pop(widac_adaptive_playout_t *, widac_jitter_t *,
                               uint8_t *, widac_playout_info_t *, uint64_t now_us);
/* Freeze occupancy PI integration while false; independently timed source
 * frontier observations may continue. target_changes is monotonic telemetry. */
bool widac_adaptive_playout_healthy(const widac_adaptive_playout_t *);
const char *widac_adaptive_playout_state_name(widac_adaptive_playout_state_t);
#endif
