#include "widac_underflow_trace.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint16_t read_u16_le(const uint8_t *source)
{
    return (uint16_t)(source[0] | ((uint16_t)source[1] << 8));
}

static int32_t read_i16_le(const uint8_t *source)
{
    const uint16_t bits = read_u16_le(source);
    return (bits & 0x8000u) != 0u ? (int32_t)bits - 0x10000 : bits;
}

static uint32_t read_u24_le(const uint8_t *source)
{
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8) |
           ((uint32_t)source[2] << 16);
}

static uint32_t read_u32_le(const uint8_t *source)
{
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8) |
           ((uint32_t)source[2] << 16) | ((uint32_t)source[3] << 24);
}

static void test_empty_source_report(void)
{
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES];
    memset(payload, 0xA5, sizeof(payload));
    widac_underflow_trace_encode(payload, 1u, 0u, 0u, NULL, 2u);
    assert(payload[0] == 1u);
    assert(payload[1] == 1u);
    assert(payload[2] == 0u);
    assert(payload[3] == 0u);
    assert(read_u16_le(payload + 4) == 0u);
    assert(read_u16_le(payload + 6) == 0u);
    for (size_t index = 8u; index < sizeof(payload); ++index) assert(payload[index] == 0u);
}

static void test_two_records_encode_all_fields(void)
{
    const widac_underflow_trace_event_t events[2] = {
        {
            .uptime_ms = 123456u,
            .missing_frames = 240u,
            .available_frames = 373u,
            .callback_frames = 480u,
            .ring_read_index = 0x123u,
            .ring_write_index = 0x345u,
            .asrc_phase_q16 = 0x5678u,
            .asrc_correction_ppm = -200,
            .packet_age_us = 5000u,
            .jitter_queued = 8u,
            .last_playout_result = 2u,
            .expected_sequence = 0xAB123456u,
        },
        {
            .uptime_ms = 123900u,
            .missing_frames = 107u,
            .available_frames = 250u,
            .callback_frames = 480u,
            .ring_read_index = 0x333u,
            .ring_write_index = 0x444u,
            .asrc_phase_q16 = 0xBEEFu,
            .asrc_correction_ppm = 375,
            .packet_age_us = 65000u,
            .jitter_queued = 7u,
            .last_playout_result = 1u,
            .expected_sequence = 0xCD654321u,
        },
    };
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES];
    widac_underflow_trace_encode(payload, 2u, 5u, 3u, events, 2u);

    assert(payload[0] == 1u && payload[1] == 2u && payload[2] == 2u);
    assert(payload[3] == 0u);
    assert(read_u16_le(payload + 4) == 5u);
    assert(read_u16_le(payload + 6) == 3u);
    const uint8_t *first = payload + 8u;
    assert(read_u32_le(first) == 123456u);
    assert(first[4] == 240u && first[5] == 0x50u && first[6] == 0x17u);
    assert(first[7] == 0xE0u && first[8] == 0x01u);
    assert(first[9] == 0x23u && first[10] == 0x51u && first[11] == 0x34u);
    assert(read_u16_le(first + 12) == 0x5678u);
    assert(read_i16_le(first + 14) == -200);
    assert(read_u16_le(first + 16) == 5000u);
    assert(first[18] == 8u && first[19] == 2u);
    assert(read_u24_le(first + 20) == 0x123456u);
    assert(first[23] == 0u);

    const uint8_t *second = payload + 8u + 24u;
    assert(read_u32_le(second) == 123900u);
    assert(second[4] == 107u);
    assert(read_u16_le(second + 16) == 65000u);
    assert(read_u24_le(second + 20) == 0x654321u);
}

static void test_saturation_and_bounded_count(void)
{
    const widac_underflow_trace_event_t events[2] = {
        {
            .missing_frames = UINT32_MAX,
            .available_frames = 0x1001u,
            .callback_frames = 480u,
            .ring_read_index = 0x1123u,
            .ring_write_index = 0x2345u,
            .asrc_correction_ppm = INT32_MAX,
            .packet_age_us = UINT32_MAX,
        },
        {
            .asrc_correction_ppm = INT32_MIN,
        },
    };
    uint8_t payload[WIDAC_UNDERFLOW_TRACE_PAYLOAD_BYTES];
    widac_underflow_trace_encode(payload, 2u, 0x1234u, 0xABCDu, events, 255u);

    assert(payload[2] == WIDAC_UNDERFLOW_TRACE_CAPACITY);
    assert(read_u16_le(payload + 4) == 0x1234u);
    assert(read_u16_le(payload + 6) == 0xABCDu);
    const uint8_t *first = payload + 8u;
    assert(first[4] == 0xFFu && first[5] == 0xFFu && first[6] == 0xFFu);
    assert(first[7] == 0xE0u && first[8] == 0x01u);
    assert(first[9] == 0x23u && first[10] == 0x51u && first[11] == 0x34u);
    assert(read_i16_le(first + 14) == INT16_MAX);
    assert(read_u16_le(first + 16) == UINT16_MAX);
    const uint8_t *second = first + 24u;
    assert(read_i16_le(second + 14) == INT16_MIN);
}

static void test_uptime_conversion(void)
{
    /* Crossing the 32-bit microsecond boundary must not wrap milliseconds. */
    assert(widac_underflow_trace_ms32_from_us(UINT64_C(4294967295)) == 4294967u);
    assert(widac_underflow_trace_ms32_from_us(UINT64_C(4294967296)) == 4294967u);
    /* Milliseconds wrap at their own 32-bit boundary (~49.7 days). */
    assert(widac_underflow_trace_ms32_from_us(UINT64_C(4294967296000)) == 0u);
}

int main(void)
{
    test_empty_source_report();
    test_two_records_encode_all_fields();
    test_saturation_and_bounded_count();
    test_uptime_conversion();
    puts("WiDAC underflow trace codec tests passed");
    return 0;
}
