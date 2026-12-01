#ifndef WIDAC_UNDERFLOW_TRACE_H
#define WIDAC_UNDERFLOW_TRACE_H

#include <stdint.h>

#define WIDAC_UNDERFLOW_TRACE_CAPACITY 2u
#define WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES 56u

typedef struct {
    uint32_t uptime_ms;
    uint32_t missing_frames;
    uint32_t available_frames;
    uint32_t callback_frames;
    uint32_t ring_read_index;
    uint32_t ring_write_index;
    uint16_t asrc_phase_q16;
    int32_t asrc_correction_ppm;
    uint32_t packet_age_us;
    uint8_t jitter_queued;
    uint8_t last_playout_result;
    uint32_t expected_sequence;
} widac_underflow_trace_event_t;

/* Convert monotonic microseconds to wrapping 32-bit milliseconds. Divide
 * before narrowing so timestamps wrap after about 49.7 days, not 71.6 min. */
uint32_t widac_underflow_trace_ms32_from_us(uint64_t uptime_us);

/* Encode up to two chronological records into the 56-byte HID payload.
 * This is allocation-free and writes every byte, including reserved fields. */
void widac_underflow_trace_encode(
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES],
    uint8_t role,
    uint16_t total_events_low16,
    uint16_t overwritten_events_low16,
    const widac_underflow_trace_event_t *events,
    uint8_t event_count);

#endif
