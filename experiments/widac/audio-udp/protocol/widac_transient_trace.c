#include "widac_transient_trace.h"

#include <stddef.h>
#include <string.h>

static void increment_saturating_u32(uint32_t *value)
{
    if (*value != UINT32_MAX) {
        ++*value;
    }
}

static uint32_t abs_i32(int32_t value)
{
    return value < 0 ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
}

static void update_history(widac_transient_trace_t *trace,
                           const int16_t current[2])
{
    trace->history[trace->history_next][0] = current[0];
    trace->history[trace->history_next][1] = current[1];
    trace->history_next = (uint8_t)((trace->history_next + 1u) %
                                    WIDAC_TRANSIENT_TRACE_PRE_FRAMES);
    if (trace->history_count < WIDAC_TRANSIENT_TRACE_PRE_FRAMES) {
        ++trace->history_count;
    }
}

static void begin_event(widac_transient_trace_t *trace,
                        const int16_t current[2],
                        uint32_t block_id,
                        uint32_t block_frame_offset,
                        int32_t delta_left,
                        int32_t delta_right,
                        uint32_t abs_left,
                        uint32_t abs_right)
{
    const uint8_t slot = trace->head;
    widac_transient_event_t *event = &trace->events[slot];
    const uint8_t start = trace->history_count == WIDAC_TRANSIENT_TRACE_PRE_FRAMES
        ? trace->history_next : 0u;
    memset(event, 0, sizeof(*event));

    event->event_id = trace->next_event_id;
    event->frame_index = trace->frames_scanned;
    event->block_id = block_id;
    event->block_frame_offset = block_frame_offset;
    event->trigger_delta[0] = delta_left;
    event->trigger_delta[1] = delta_right;
    event->trigger_abs_delta = abs_left > abs_right ? abs_left : abs_right;
    event->trigger_channel_mask = (uint8_t)((abs_left > trace->threshold ? 1u : 0u) |
                                            (abs_right > trace->threshold ? 2u : 0u));

    for (uint8_t i = 0; i < trace->history_count; ++i) {
        const uint8_t history_index = (uint8_t)((start + i) %
            WIDAC_TRANSIENT_TRACE_PRE_FRAMES);
        event->samples[i][0] = trace->history[history_index][0];
        event->samples[i][1] = trace->history[history_index][1];
    }
    event->pre_frames = trace->history_count;
    event->samples[event->pre_frames][0] = current[0];
    event->samples[event->pre_frames][1] = current[1];

    trace->pending_slot = slot;
    trace->pending_post_frames = 0;
    trace->pending = true;
    trace->head = (uint8_t)((trace->head + 1u) % WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    ++trace->count;
    increment_saturating_u32(&trace->events_stored);
    ++trace->next_event_id;
}

void widac_transient_trace_init(widac_transient_trace_t *trace)
{
    if (trace != NULL) {
        memset(trace, 0, sizeof(*trace));
    }
}

void widac_transient_trace_arm(widac_transient_trace_t *trace, uint32_t threshold)
{
    if (trace == NULL) {
        return;
    }
    memset(trace, 0, sizeof(*trace));
    trace->threshold = threshold;
    trace->armed = threshold != 0;
}

void widac_transient_trace_freeze(widac_transient_trace_t *trace)
{
    if (trace != NULL) {
        trace->armed = false;
    }
}

bool widac_transient_trace_scan(widac_transient_trace_t *trace,
                                const int16_t *interleaved_stereo,
                                uint32_t frames,
                                uint32_t block_id)
{
    if (trace == NULL || (frames != 0u && interleaved_stereo == NULL)) {
        return false;
    }
    if (!trace->armed || frames == 0u) {
        return true;
    }

    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t current[2] = {
            interleaved_stereo[2u * i],
            interleaved_stereo[2u * i + 1u],
        };
        int32_t delta_left = 0;
        int32_t delta_right = 0;
        uint32_t abs_left = 0;
        uint32_t abs_right = 0;
        bool triggered = false;
        bool started_event = false;

        if (trace->have_previous) {
            delta_left = (int32_t)current[0] - (int32_t)trace->previous[0];
            delta_right = (int32_t)current[1] - (int32_t)trace->previous[1];
            abs_left = abs_i32(delta_left);
            abs_right = abs_i32(delta_right);
            const uint32_t frame_max = abs_left > abs_right ? abs_left : abs_right;
            if (frame_max > trace->max_abs_delta) {
                trace->max_abs_delta = frame_max;
            }
            triggered = frame_max > trace->threshold;
        }

        if (triggered) {
            increment_saturating_u32(&trace->trigger_count);
            if (trace->next_event_id == 0u) {
                trace->next_event_id = 1u;
            }
            if (trace->pending) {
                increment_saturating_u32(&trace->overlapping_triggers);
            } else if (trace->count == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY) {
                increment_saturating_u32(&trace->dropped_full);
                ++trace->next_event_id;
            } else {
                begin_event(trace, current, block_id, i, delta_left, delta_right,
                            abs_left, abs_right);
                started_event = true;
            }
        }

        if (trace->pending && !started_event) {
            widac_transient_event_t *event = &trace->events[trace->pending_slot];
            if (trace->pending_post_frames < WIDAC_TRANSIENT_TRACE_POST_FRAMES) {
                const uint8_t sample_index = (uint8_t)(event->pre_frames + 1u +
                                                       trace->pending_post_frames);
                event->samples[sample_index][0] = current[0];
                event->samples[sample_index][1] = current[1];
                ++trace->pending_post_frames;
                event->post_frames = trace->pending_post_frames;
                if (trace->pending_post_frames == WIDAC_TRANSIENT_TRACE_POST_FRAMES) {
                    event->complete = true;
                    trace->pending = false;
                }
            }
        }

        trace->previous[0] = current[0];
        trace->previous[1] = current[1];
        trace->have_previous = true;
        update_history(trace, current);
        if (trace->frames_scanned != UINT64_MAX) {
            ++trace->frames_scanned;
        }
    }
    return true;
}

uint8_t widac_transient_trace_count(const widac_transient_trace_t *trace)
{
    return trace != NULL ? trace->count : 0u;
}

const widac_transient_event_t *widac_transient_trace_get(
    const widac_transient_trace_t *trace, uint8_t chronological_index)
{
    if (trace == NULL || chronological_index >= trace->count) {
        return NULL;
    }
    const uint8_t slot = (uint8_t)((trace->tail + chronological_index) %
                                   WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    return &trace->events[slot];
}

bool widac_transient_trace_pop(widac_transient_trace_t *trace,
                               widac_transient_event_t *event)
{
    if (trace == NULL || event == NULL || trace->count == 0u) {
        return false;
    }
    *event = trace->events[trace->tail];
    if (trace->pending && trace->pending_slot == trace->tail) {
        trace->pending = false;
    }
    trace->tail = (uint8_t)((trace->tail + 1u) % WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    --trace->count;
    return true;
}
