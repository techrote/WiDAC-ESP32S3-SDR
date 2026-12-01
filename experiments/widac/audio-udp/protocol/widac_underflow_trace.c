#include "widac_underflow_trace.h"

#include <limits.h>
#include <string.h>

#define HEADER_BYTES 8u
#define ENTRY_BYTES 24u
#define MAX_12BIT 0x0FFFu

uint32_t widac_underflow_trace_ms32_from_us(uint64_t uptime_us)
{
    return (uint32_t)(uptime_us / UINT64_C(1000));
}

static uint16_t saturate_u12(uint32_t value)
{
    return value > MAX_12BIT ? (uint16_t)MAX_12BIT : (uint16_t)value;
}

static uint16_t saturate_u16(uint32_t value)
{
    return value > UINT16_MAX ? UINT16_MAX : (uint16_t)value;
}

static int16_t saturate_i16(int32_t value)
{
    if (value > INT16_MAX) return INT16_MAX;
    if (value < INT16_MIN) return INT16_MIN;
    return (int16_t)value;
}

static void write_u16_le(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
}

static void write_u32_le(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static void encode_event(uint8_t *destination,
                         const widac_underflow_trace_event_t *event)
{
    const uint16_t missing = saturate_u12(event->missing_frames);
    const uint16_t available = saturate_u12(event->available_frames);
    const uint16_t callback = saturate_u12(event->callback_frames);
    const uint16_t read_index = (uint16_t)(event->ring_read_index & MAX_12BIT);
    const uint16_t write_index = (uint16_t)(event->ring_write_index & MAX_12BIT);

    write_u32_le(destination, event->uptime_ms);
    destination[4] = (uint8_t)missing;
    destination[5] = (uint8_t)(((missing >> 8) & 0x0Fu) |
                               ((available & 0x0Fu) << 4));
    destination[6] = (uint8_t)(available >> 4);
    destination[7] = (uint8_t)callback;
    destination[8] = (uint8_t)(callback >> 8);
    destination[9] = (uint8_t)read_index;
    destination[10] = (uint8_t)(((read_index >> 8) & 0x0Fu) |
                                ((write_index & 0x0Fu) << 4));
    destination[11] = (uint8_t)(write_index >> 4);
    write_u16_le(destination + 12, event->asrc_phase_q16);
    write_u16_le(destination + 14,
                 (uint16_t)saturate_i16(event->asrc_correction_ppm));
    write_u16_le(destination + 16, saturate_u16(event->packet_age_us));
    destination[18] = event->jitter_queued;
    destination[19] = event->last_playout_result;
    destination[20] = (uint8_t)event->expected_sequence;
    destination[21] = (uint8_t)(event->expected_sequence >> 8);
    destination[22] = (uint8_t)(event->expected_sequence >> 16);
    destination[23] = 0;
}

void widac_underflow_trace_encode(
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES],
    uint8_t role,
    uint16_t total_events_low16,
    uint16_t overwritten_events_low16,
    const widac_underflow_trace_event_t *events,
    uint8_t event_count)
{
    if (payload == NULL) return;
    memset(payload, 0, WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES);
    payload[0] = 1;
    payload[1] = role;
    const uint8_t count = (events == NULL || event_count > WIDAC_UNDERFLOW_TRACE_CAPACITY)
        ? (events == NULL ? 0u : WIDAC_UNDERFLOW_TRACE_CAPACITY)
        : event_count;
    payload[2] = count;
    write_u16_le(payload + 4, total_events_low16);
    write_u16_le(payload + 6, overwritten_events_low16);
    for (uint8_t index = 0; index < count; ++index) {
        encode_event(payload + HEADER_BYTES + (size_t)index * ENTRY_BYTES,
                     &events[index]);
    }
}
