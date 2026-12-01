#ifndef WIDAC_JITTER_H
#define WIDAC_JITTER_H

#include "widac_wire.h"
#include <stdbool.h>
#include <stdint.h>

#define WIDAC_JITTER_SLOTS 16u
#define WIDAC_JITTER_PRIME_PACKETS 6u

typedef struct {
    bool valid;
    uint32_t sequence;
    uint64_t first_frame;
    uint8_t pcm[WIDAC_PACKET_PCM_BYTES];
} widac_jitter_slot_t;

typedef struct {
    widac_jitter_slot_t slots[WIDAC_JITTER_SLOTS];
    bool have_session;
    bool primed;
    uint32_t session_id;
    uint32_t expected_sequence;
    uint64_t expected_frame;
    uint8_t queued;
    uint32_t accepted_packets;
    uint32_t duplicate_packets;
    uint32_t stale_packets;
    uint32_t future_packets;
    uint32_t missing_packets;
    uint32_t session_resets;
    uint32_t sequence_resyncs;
    uint32_t frame_discontinuities;
} widac_jitter_t;

typedef struct { uint32_t sequence; uint64_t first_frame; bool concealed; } widac_playout_info_t;

void widac_jitter_init(widac_jitter_t *jitter);
bool widac_jitter_push(widac_jitter_t *jitter,const widac_packet_view_t *packet);
bool widac_jitter_pop(widac_jitter_t *jitter,uint8_t *pcm,widac_playout_info_t *info);

#endif
