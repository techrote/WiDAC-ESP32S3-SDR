#ifndef WIDAC_TRANSIENT_TRACE_H
#define WIDAC_TRANSIENT_TRACE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Bounded, allocation-free detector for diagnostic-only stereo PCM traces.
 * One instance has one producer. Read/pop events only after the producer is
 * quiescent (for example, after widac_transient_trace_freeze()).
 */
#define WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY 8u
#define WIDAC_TRANSIENT_TRACE_PRE_FRAMES 8u
#define WIDAC_TRANSIENT_TRACE_POST_FRAMES 8u
#define WIDAC_TRANSIENT_TRACE_EVENT_FRAMES \
    (WIDAC_TRANSIENT_TRACE_PRE_FRAMES + 1u + WIDAC_TRANSIENT_TRACE_POST_FRAMES)

typedef struct {
    uint32_t event_id;
    uint64_t frame_index;
    uint32_t block_id;
    uint32_t block_frame_offset;
    int32_t trigger_delta[2];
    uint32_t trigger_abs_delta;
    uint8_t trigger_channel_mask;
    uint8_t pre_frames;
    uint8_t post_frames;
    bool complete;
    /* Chronological interleaved stereo frames; trigger is at pre_frames. */
    int16_t samples[WIDAC_TRANSIENT_TRACE_EVENT_FRAMES][2];
} widac_transient_event_t;

typedef struct {
    uint32_t threshold;
    uint32_t next_event_id;
    uint64_t frames_scanned;
    uint32_t trigger_count;
    uint32_t events_stored;
    uint32_t dropped_full;
    uint32_t overlapping_triggers;
    uint32_t max_abs_delta;
    uint8_t head;
    uint8_t tail;
    uint8_t count;
    uint8_t history_next;
    uint8_t history_count;
    uint8_t pending_slot;
    uint8_t pending_post_frames;
    bool armed;
    bool have_previous;
    bool pending;
    int16_t previous[2];
    int16_t history[WIDAC_TRANSIENT_TRACE_PRE_FRAMES][2];
    widac_transient_event_t events[WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY];
} widac_transient_trace_t;

/* Initialize disabled. Arm clears previous trace state and event storage. */
void widac_transient_trace_init(widac_transient_trace_t *trace);
void widac_transient_trace_arm(widac_transient_trace_t *trace, uint32_t threshold);
void widac_transient_trace_freeze(widac_transient_trace_t *trace);

/*
 * Scan `frames` interleaved stereo frames from one source block. `block_id`
 * identifies that packet/callback block; frame_index is monotonic since arm.
 * A trigger is abs(current - previous) > threshold in either channel.
 * Returns false for invalid arguments; the input is never modified.
 */
bool widac_transient_trace_scan(widac_transient_trace_t *trace,
                                const int16_t *interleaved_stereo,
                                uint32_t frames,
                                uint32_t block_id);

uint8_t widac_transient_trace_count(const widac_transient_trace_t *trace);

/*
 * Get an event by chronological queue index. The returned pointer remains
 * valid until that slot is popped or arm() is called. Read only while frozen.
 */
const widac_transient_event_t *widac_transient_trace_get(
    const widac_transient_trace_t *trace, uint8_t chronological_index);

/* Pop the oldest event into caller storage; returns false when the queue is empty. */
bool widac_transient_trace_pop(widac_transient_trace_t *trace,
                               widac_transient_event_t *event);

#endif
