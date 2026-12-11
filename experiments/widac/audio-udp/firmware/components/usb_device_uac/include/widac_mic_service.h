/* SPDX-License-Identifier: Apache-2.0 */
#ifndef WIDAC_MIC_SERVICE_H
#define WIDAC_MIC_SERVICE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Production microphone handoff policy. The UAC adapter serializes every call
 * with a context-correct task/ISR critical section. No allocation or waiting.
 * Byte/event counters wrap modulo 2^32, like the existing HID diagnostics. */
typedef struct {
    uint32_t generation;
    uint32_t input_epoch;
} widac_mic_ticket_t;

typedef struct {
    uint32_t generation;
    uint32_t input_epoch;
    uint32_t pending_bytes;
    uint32_t pending_offset;
    uint32_t produced_bytes;
    uint32_t queued_bytes;
    uint32_t cross_epoch_queued_bytes; /* subset of queued_bytes; not retractable */
    uint32_t discarded_epoch_bytes;
    uint32_t discarded_overwrite_bytes;
    uint32_t rejected_callback_bytes;
    uint32_t partial_writes;
    uint32_t callback_errors;
    uint32_t callbacks;
    uint32_t generation_changes;
    bool active;
} widac_mic_service_t;

/* The centered policy aligns the 10 ms producer's sawtooth with TinyUSB's
 * half-FIFO flow-control setpoint. Half an endpoint interval accounts for
 * request/production/enqueue phasing. Actual task stalls remain measurable. */
/* Optional recovery experiment: a pending production need persisting for
 * three milliseconds permits capacity refill for 250 ms. One trigger per need
 * episode; no buffer growth. Caller serializes this with the microphone state. */
#define WIDAC_MIC_NEED_TIMEOUT_US UINT64_C(3000)
#define WIDAC_MIC_RECOVERY_WINDOW_US UINT64_C(250000)
typedef struct {
    uint64_t need_since_us, boost_since_us, last_observation_us;
    uint32_t activations, resets;
    bool waiting, triggered, have_boost, have_observation;
} widac_mic_recovery_window_t;
static inline void widac_mic_recovery_window_reset(widac_mic_recovery_window_t *s)
{
    s->waiting = false; s->triggered = false; s->have_boost = false;
    s->have_observation = false; ++s->resets;
}
static inline void widac_mic_recovery_window_note_need(widac_mic_recovery_window_t *s,
                                                       uint64_t now_us, bool needed)
{
    if (s->have_observation && now_us - s->last_observation_us > UINT64_MAX / 2u)
        widac_mic_recovery_window_reset(s);
    s->last_observation_us = now_us; s->have_observation = true;
    if (!needed) { s->waiting = false; s->triggered = false; return; }
    if (!s->waiting) {
        s->waiting = true; s->triggered = false; s->need_since_us = now_us;
    } else if (!s->triggered && now_us - s->need_since_us >= WIDAC_MIC_NEED_TIMEOUT_US) {
        s->have_boost = true; s->boost_since_us = now_us; s->triggered = true;
        ++s->activations;
    }
}
static inline bool widac_mic_recovery_window_boosted(const widac_mic_recovery_window_t *s,
                                                      uint64_t now_us)
{
    return s->have_boost && now_us - s->boost_since_us < WIDAC_MIC_RECOVERY_WINDOW_US;
}

static inline bool widac_mic_service_can_produce(size_t depth, size_t used,
    size_t block_bytes, size_t bytes_per_ms, bool centered)
{
    if (block_bytes == 0 || bytes_per_ms == 0 || bytes_per_ms > block_bytes ||
        used > depth || block_bytes > depth || depth - used < block_bytes) return false;
    if (!centered) return true;
    const size_t half = depth / 2u;
    const size_t half_block = block_bytes / 2u;
    size_t low = half > half_block ? half - half_block : 0;
    low += bytes_per_ms / 2u;
    if (low > depth - block_bytes) low = depth - block_bytes;
    return used <= low;
}

static inline void widac_mic_service_discard(widac_mic_service_t *s, bool epoch)
{
    if (epoch) s->discarded_epoch_bytes += s->pending_bytes;
    else s->discarded_overwrite_bytes += s->pending_bytes;
    s->pending_bytes = 0;
    s->pending_offset = 0;
}

static inline void widac_mic_service_transition(widac_mic_service_t *s,
                                               bool active, uint32_t input_epoch,
                                               bool force)
{
    if (force || s->active != active || s->input_epoch != input_epoch) {
        widac_mic_service_discard(s, true);
        ++s->generation;
        ++s->generation_changes;
        s->active = active;
        s->input_epoch = input_epoch;
    }
}

static inline widac_mic_ticket_t widac_mic_service_ticket(const widac_mic_service_t *s)
{
    widac_mic_ticket_t ticket = {s->generation, s->input_epoch};
    return ticket;
}

static inline bool widac_mic_service_publish(widac_mic_service_t *s,
                                            widac_mic_ticket_t ticket,
                                            size_t bytes, size_t capacity,
                                            bool preserve_pending)
{
    ++s->callbacks;
    if (!s->active || ticket.generation != s->generation ||
        ticket.input_epoch != s->input_epoch || bytes > capacity ||
        (preserve_pending && s->pending_bytes != 0)) {
        s->rejected_callback_bytes += (uint32_t)bytes;
        return false;
    }
    widac_mic_service_discard(s, false);
    s->pending_bytes = (uint32_t)bytes;
    s->produced_bytes += (uint32_t)bytes;
    return true;
}

static inline void widac_mic_service_written(widac_mic_service_t *s,
                                             size_t accepted, bool retain_partial)
{
    if (accepted > s->pending_bytes) accepted = s->pending_bytes;
    if (accepted < s->pending_bytes) ++s->partial_writes;
    s->queued_bytes += (uint32_t)accepted;
    s->pending_bytes -= (uint32_t)accepted;
    s->pending_offset += (uint32_t)accepted;
    if (!retain_partial) widac_mic_service_discard(s, false);
    if (s->pending_bytes == 0) s->pending_offset = 0;
}
#endif
