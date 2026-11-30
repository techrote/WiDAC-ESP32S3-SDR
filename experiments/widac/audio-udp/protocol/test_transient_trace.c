#include "widac_transient_trace.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PI_D 3.14159265358979323846

static void fill_stereo(int16_t *samples, uint32_t frames, int16_t left, int16_t right)
{
    for (uint32_t i = 0; i < frames; ++i) {
        samples[2u * i] = left;
        samples[2u * i + 1u] = right;
    }
}

static void assert_event_complete(const widac_transient_event_t *event)
{
    assert(event != NULL);
    assert(event->complete);
    assert(event->pre_frames == WIDAC_TRANSIENT_TRACE_PRE_FRAMES);
    assert(event->post_frames == WIDAC_TRANSIENT_TRACE_POST_FRAMES);
}

static void test_clean_1400_hz_sine(void)
{
    widac_transient_trace_t trace;
    int16_t block[240u * 2u];
    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);

    const uint32_t total_frames = 48000u * 2u;
    uint32_t absolute_frame = 0;
    for (uint32_t block_id = 0; absolute_frame < total_frames; ++block_id) {
        const uint32_t count = total_frames - absolute_frame < 240u
            ? total_frames - absolute_frame : 240u;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t n = absolute_frame + i;
            const double phase = (2.0 * PI_D * 1400.0 * (double)n) / 48000.0;
            const int16_t sample = (int16_t)lround(3276.7 * sin(phase));
            block[2u * i] = sample;
            block[2u * i + 1u] = sample;
        }
        assert(widac_transient_trace_scan(&trace, block, count, block_id));
        absolute_frame += count;
    }
    assert(trace.frames_scanned == total_frames);
    assert(trace.max_abs_delta < 1000u);
    assert(trace.trigger_count == 0u);
    assert(trace.events_stored == 0u);
    assert(trace.dropped_full == 0u);
    assert(widac_transient_trace_count(&trace) == 0u);
}

static void test_step_capture_1714_and_input_unchanged(void)
{
    widac_transient_trace_t trace;
    int16_t samples[32u * 2u];
    int16_t before[32u * 2u];
    fill_stereo(samples, 32u, -1000, -1000);
    fill_stereo(samples + 12u * 2u, 20u, 714, 714);
    memcpy(before, samples, sizeof(samples));

    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);
    assert(widac_transient_trace_scan(&trace, samples, 32u, 42u));
    assert(memcmp(samples, before, sizeof(samples)) == 0);
    assert(trace.trigger_count == 1u);
    assert(trace.events_stored == 1u);
    assert(trace.overlapping_triggers == 0u);
    assert(trace.dropped_full == 0u);

    const widac_transient_event_t *event = widac_transient_trace_get(&trace, 0u);
    assert_event_complete(event);
    assert(event->event_id == 1u);
    assert(event->frame_index == 12u);
    assert(event->block_id == 42u);
    assert(event->block_frame_offset == 12u);
    assert(event->trigger_delta[0] == 1714);
    assert(event->trigger_delta[1] == 1714);
    assert(event->trigger_abs_delta == 1714u);
    assert(event->trigger_channel_mask == 3u);
    for (uint32_t i = 0; i < 8u; ++i) {
        assert(event->samples[i][0] == -1000 && event->samples[i][1] == -1000);
    }
    assert(event->samples[8][0] == 714 && event->samples[8][1] == 714);
    for (uint32_t i = 9u; i < WIDAC_TRANSIENT_TRACE_EVENT_FRAMES; ++i) {
        assert(event->samples[i][0] == 714 && event->samples[i][1] == 714);
    }
}

static void test_step_capture_4158_and_overlap(void)
{
    widac_transient_trace_t trace;
    int16_t samples[32u * 2u];
    int16_t before[32u * 2u];
    fill_stereo(samples, 32u, -3255, -3255);
    samples[12u * 2u] = 903;
    samples[12u * 2u + 1u] = 903;
    fill_stereo(samples + 13u * 2u, 19u, 3194, 3194);
    memcpy(before, samples, sizeof(samples));

    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);
    assert(widac_transient_trace_scan(&trace, samples, 32u, 77u));
    assert(memcmp(samples, before, sizeof(samples)) == 0);
    assert(trace.trigger_count == 2u);
    assert(trace.events_stored == 1u);
    assert(trace.overlapping_triggers == 1u);
    assert(trace.dropped_full == 0u);

    const widac_transient_event_t *event = widac_transient_trace_get(&trace, 0u);
    assert_event_complete(event);
    assert(event->frame_index == 12u);
    assert(event->block_id == 77u);
    assert(event->block_frame_offset == 12u);
    assert(event->trigger_delta[0] == 4158);
    assert(event->trigger_delta[1] == 4158);
    assert(event->trigger_abs_delta == 4158u);
    for (uint32_t i = 0; i < 8u; ++i) {
        assert(event->samples[i][0] == -3255 && event->samples[i][1] == -3255);
    }
    assert(event->samples[8][0] == 903 && event->samples[8][1] == 903);
    assert(event->samples[9][0] == 3194 && event->samples[9][1] == 3194);
    for (uint32_t i = 10u; i < WIDAC_TRANSIENT_TRACE_EVENT_FRAMES; ++i) {
        assert(event->samples[i][0] == 3194 && event->samples[i][1] == 3194);
    }
}

static void test_trigger_across_packet_boundary(void)
{
    widac_transient_trace_t trace;
    int16_t packet_a[12u * 2u];
    int16_t packet_b[20u * 2u];
    int16_t before_a[12u * 2u];
    int16_t before_b[20u * 2u];
    fill_stereo(packet_a, 12u, -1000, -1000);
    fill_stereo(packet_b, 20u, 714, 714);
    memcpy(before_a, packet_a, sizeof(packet_a));
    memcpy(before_b, packet_b, sizeof(packet_b));

    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);
    assert(widac_transient_trace_scan(&trace, packet_a, 12u, 100u));
    assert(widac_transient_trace_scan(&trace, packet_b, 20u, 101u));
    assert(memcmp(packet_a, before_a, sizeof(packet_a)) == 0);
    assert(memcmp(packet_b, before_b, sizeof(packet_b)) == 0);

    assert(trace.trigger_count == 1u);
    const widac_transient_event_t *event = widac_transient_trace_get(&trace, 0u);
    assert_event_complete(event);
    assert(event->frame_index == 12u);
    assert(event->block_id == 101u);
    assert(event->block_frame_offset == 0u);
    assert(event->trigger_delta[0] == 1714);
    for (uint32_t i = 0; i < 8u; ++i) {
        assert(event->samples[i][0] == -1000 && event->samples[i][1] == -1000);
    }
    for (uint32_t i = 8u; i < WIDAC_TRANSIENT_TRACE_EVENT_FRAMES; ++i) {
        assert(event->samples[i][0] == 714 && event->samples[i][1] == 714);
    }
}

static void test_post_window_across_packet_boundary(void)
{
    widac_transient_trace_t trace;
    int16_t packet_a[240u * 2u];
    int16_t packet_b[20u * 2u];
    int16_t before_a[240u * 2u];
    int16_t before_b[20u * 2u];
    fill_stereo(packet_a, 240u, -1000, -1000);
    packet_a[239u * 2u] = 714;
    packet_a[239u * 2u + 1u] = 714;
    fill_stereo(packet_b, 20u, 714, 714);
    memcpy(before_a, packet_a, sizeof(packet_a));
    memcpy(before_b, packet_b, sizeof(packet_b));

    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);
    assert(widac_transient_trace_scan(&trace, packet_a, 240u, 500u));
    assert(widac_transient_trace_scan(&trace, packet_b, 20u, 501u));
    assert(memcmp(packet_a, before_a, sizeof(packet_a)) == 0);
    assert(memcmp(packet_b, before_b, sizeof(packet_b)) == 0);

    assert(trace.trigger_count == 1u);
    const widac_transient_event_t *event = widac_transient_trace_get(&trace, 0u);
    assert_event_complete(event);
    assert(event->frame_index == 239u);
    assert(event->block_id == 500u);
    assert(event->block_frame_offset == 239u);
    assert(event->trigger_delta[0] == 1714);
    for (uint32_t i = 0; i < 8u; ++i) {
        assert(event->samples[i][0] == -1000 && event->samples[i][1] == -1000);
    }
    assert(event->samples[8][0] == 714 && event->samples[8][1] == 714);
    for (uint32_t i = 9u; i < WIDAC_TRANSIENT_TRACE_EVENT_FRAMES; ++i) {
        assert(event->samples[i][0] == 714 && event->samples[i][1] == 714);
    }
}

static void test_int16_extreme_deltas(void)
{
    widac_transient_trace_t trace;
    int16_t samples[20u * 2u];
    int16_t before[20u * 2u];

    fill_stereo(samples, 20u, INT16_MIN, INT16_MIN);
    fill_stereo(samples + 1u * 2u, 19u, INT16_MAX, INT16_MAX);
    memcpy(before, samples, sizeof(samples));
    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 65534u);
    assert(widac_transient_trace_scan(&trace, samples, 20u, 1u));
    assert(memcmp(samples, before, sizeof(samples)) == 0);
    const widac_transient_event_t *event = widac_transient_trace_get(&trace, 0u);
    assert(event != NULL && event->complete);
    assert(event->pre_frames == 1u && event->post_frames == 8u);
    assert(event->trigger_delta[0] == 65535);
    assert(event->trigger_delta[1] == 65535);
    assert(event->trigger_abs_delta == 65535u);
    assert(event->samples[0][0] == INT16_MIN && event->samples[0][1] == INT16_MIN);
    assert(event->samples[1][0] == INT16_MAX && event->samples[1][1] == INT16_MAX);

    fill_stereo(samples, 20u, INT16_MAX, INT16_MAX);
    fill_stereo(samples + 1u * 2u, 19u, INT16_MIN, INT16_MIN);
    memcpy(before, samples, sizeof(samples));
    widac_transient_trace_arm(&trace, 65534u);
    assert(widac_transient_trace_scan(&trace, samples, 20u, 2u));
    assert(memcmp(samples, before, sizeof(samples)) == 0);
    event = widac_transient_trace_get(&trace, 0u);
    assert(event != NULL && event->complete);
    assert(event->pre_frames == 1u && event->post_frames == 8u);
    assert(event->trigger_delta[0] == -65535);
    assert(event->trigger_delta[1] == -65535);
    assert(event->trigger_abs_delta == 65535u);
    assert(event->samples[0][0] == INT16_MAX && event->samples[0][1] == INT16_MAX);
    assert(event->samples[1][0] == INT16_MIN && event->samples[1][1] == INT16_MIN);
}

static void test_full_slots_drop_and_ring_reuse(void)
{
    widac_transient_trace_t trace;
    int16_t block[20u * 2u];
    widac_transient_event_t popped;
    int16_t level = -16000;
    uint32_t block_id = 0;

    widac_transient_trace_init(&trace);
    widac_transient_trace_arm(&trace, 1000u);
    fill_stereo(block, 20u, level, level);
    assert(widac_transient_trace_scan(&trace, block, 20u, block_id++));

    for (uint32_t i = 0; i < WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY; ++i) {
        level = (int16_t)(level + 1500);
        fill_stereo(block, 20u, level, level);
        assert(widac_transient_trace_scan(&trace, block, 20u, block_id++));
    }
    assert(widac_transient_trace_count(&trace) == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.events_stored == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.trigger_count == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.dropped_full == 0u);
    assert(trace.overlapping_triggers == 0u);

    level = (int16_t)(level + 1500);
    fill_stereo(block, 20u, level, level);
    assert(widac_transient_trace_scan(&trace, block, 20u, block_id++));
    assert(widac_transient_trace_count(&trace) == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.trigger_count == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY + 1u);
    assert(trace.events_stored == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.dropped_full == 1u);
    assert(trace.overlapping_triggers == 0u);
    assert(widac_transient_trace_get(&trace, 0u)->event_id == 1u);
    assert(widac_transient_trace_get(&trace, WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY - 1u)->event_id ==
           WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);

    assert(widac_transient_trace_pop(&trace, &popped));
    assert(popped.event_id == 1u);
    assert(widac_transient_trace_count(&trace) == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY - 1u);

    /* A popped slot is reusable after the ring wraps; the dropped event ID is retained as a gap. */
    level = (int16_t)(level + 1500);
    fill_stereo(block, 20u, level, level);
    assert(widac_transient_trace_scan(&trace, block, 20u, block_id++));
    assert(widac_transient_trace_count(&trace) == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY);
    assert(trace.trigger_count == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY + 2u);
    assert(trace.events_stored == WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY + 1u);
    assert(trace.dropped_full == 1u);
    assert(widac_transient_trace_get(&trace, 0u)->event_id == 2u);
    assert(widac_transient_trace_get(&trace,
        WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY - 1u)->event_id ==
        WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY + 2u);
    widac_transient_trace_freeze(&trace);
}

static void test_unarmed_and_invalid_input(void)
{
    widac_transient_trace_t trace;
    int16_t samples[4u * 2u] = {0};
    widac_transient_trace_init(&trace);
    assert(widac_transient_trace_scan(&trace, samples, 4u, 0u));
    assert(!widac_transient_trace_scan(&trace, NULL, 4u, 0u));
    assert(widac_transient_trace_count(&trace) == 0u);
}

int main(void)
{
    test_clean_1400_hz_sine();
    test_step_capture_1714_and_input_unchanged();
    test_step_capture_4158_and_overlap();
    test_trigger_across_packet_boundary();
    test_post_window_across_packet_boundary();
    test_int16_extreme_deltas();
    test_full_slots_drop_and_ring_reuse();
    test_unarmed_and_invalid_input();
    printf("WiDAC transient trace tests PASS: capacity=%u events, %u stereo frames/event, sizeof(trace)=%zu bytes\n",
           WIDAC_TRANSIENT_TRACE_EVENT_CAPACITY,
           WIDAC_TRANSIENT_TRACE_EVENT_FRAMES,
           sizeof(widac_transient_trace_t));
    return 0;
}
