#ifndef WIDAC_DUPLEX_SCHEDULE_H
#define WIDAC_DUPLEX_SCHEDULE_H
#include <stdbool.h>
#include <stdint.h>
/* Experimental task-context scheduling core, NOT a full-duplex firmware claim.
 * Caller supplies two independent bounded packet owners and monotonic extended
 * microseconds, serializes calls, checks valid() immediately before each send,
 * and preserves packet ownership until actual send handling is complete.
 * Counts below mean scheduled send attempts, never wireless delivery. */
typedef struct {
    uint64_t window_start_us;
    uint32_t period_us, generation[2], ticket;
    uint8_t total_limit, per_lane_limit, used[2], turn;
    bool have_window;
    uint64_t planned[2], completed_attempts[2], stale_plans, invalid_completions;
} widac_duplex_schedule_t;
typedef struct {
    uint64_t window_start_us;
    uint32_t generation[2], ticket;
    uint8_t budget[2];
} widac_duplex_plan_t;
bool widac_duplex_schedule_init(widac_duplex_schedule_t *, uint32_t period_us,
                                unsigned total_limit,unsigned per_lane_limit);
void widac_duplex_schedule_epoch(widac_duplex_schedule_t *,unsigned lane,uint32_t generation);
widac_duplex_plan_t widac_duplex_schedule_plan(widac_duplex_schedule_t *,uint64_t now_us,
                                              const unsigned pending[2],
                                              const uint64_t deadlines_us[2]);
bool widac_duplex_schedule_valid(const widac_duplex_schedule_t *,const widac_duplex_plan_t *,
                                 unsigned lane,uint64_t now_us);
bool widac_duplex_schedule_complete(widac_duplex_schedule_t *,const widac_duplex_plan_t *,
                                    const unsigned attempted[2],uint64_t now_us);
#endif
