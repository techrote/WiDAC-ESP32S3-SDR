#ifndef WIDAC_WIRE_H
#define WIDAC_WIRE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIDAC_WIRE_MAGIC UINT32_C(0x43444957)
#define WIDAC_WIRE_VERSION 1u
#define WIDAC_WIRE_HEADER_BYTES 40u
#define WIDAC_AUDIO_RATE 48000u
#define WIDAC_CHANNELS 2u
#define WIDAC_PACKET_FRAMES 240u
#define WIDAC_FRAME_BYTES 4u
#define WIDAC_PACKET_PCM_BYTES (WIDAC_PACKET_FRAMES * WIDAC_FRAME_BYTES)
#define WIDAC_PACKET_BYTES (WIDAC_WIRE_HEADER_BYTES + WIDAC_PACKET_PCM_BYTES)

typedef struct {
    uint32_t session_id;
    uint32_t sequence;
    uint64_t first_frame;
    uint64_t sender_time_us;
    uint16_t frames;
    const uint8_t *pcm;
    uint16_t pcm_bytes;
} widac_packet_view_t;

uint32_t widac_crc32(const void *data, size_t length);
size_t widac_packet_encode(uint8_t *dst, size_t capacity, uint32_t session_id,
                           uint32_t sequence, uint64_t first_frame, uint64_t sender_time_us,
                           const uint8_t *pcm, uint16_t frames);
bool widac_packet_decode(const uint8_t *src, size_t length, widac_packet_view_t *view);

#endif
