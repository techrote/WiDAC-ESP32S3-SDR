#ifndef WIDAC_REVERSE_CORE_H
#define WIDAC_REVERSE_CORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "widac_frame_ring.h"
#include "widac_adaptive_playout.h"
/* Reverse-port experiment v1. Caller serializes all operations in task context.
 * Reuses otherwise unused main ring and Source jitter; allocates no memory. */
#define WIDAC_REVERSE_EXPERIMENT_VERSION 1u
#define WIDAC_REVERSE_RING_TARGET 1200u
#define WIDAC_REVERSE_SOURCE_TARGET 720u
#define WIDAC_REVERSE_MAX_CALLBACK_FRAMES 1024u
typedef struct {
    uint64_t usb_input_frames, usb_input_rejected_frames, ring_written_frames;
    uint64_t ring_consumed_frames, ring_discarded_frames;
    uint64_t tx_packets_built, tx_priming_zero_frames, tx_source_underflow_frames;
    uint64_t rx_packets_seen, rx_packets_accepted, rx_packets_rejected;
    uint64_t rx_original_packets_played, rx_generated_gap_packets, rx_ring_drop_frames;
    uint64_t capture_frames, capture_ring_supported_frames;
    uint64_t capture_priming_zero_frames, capture_hard_zero_frames, capture_inactive_zero_frames;
    uint64_t epoch_resets, source_session_resets, service_deadline_misses;
    uint32_t ring_max_frames, jitter_max_packets;
    int32_t correction_ppm;
} widac_reverse_stats_t;
typedef struct {
    bool sender, active;
    uint32_t epoch, session, sequence;
    uint64_t first_frame, next_service_us;
    widac_frame_ring_t *ring;
    widac_jitter_t *jitter;
    widac_asrc_t asrc;
    widac_adaptive_playout_t playout;
    widac_reverse_stats_t stats;
} widac_reverse_core_t;
bool widac_reverse_core_init(widac_reverse_core_t *, bool sender,
                             widac_frame_ring_t *, widac_jitter_t *);
void widac_reverse_core_reset(widac_reverse_core_t *, uint32_t epoch,
                              uint32_t session, bool active, uint64_t now_us);
uint32_t widac_reverse_core_write(widac_reverse_core_t *, const int16_t *, uint32_t);
size_t widac_reverse_core_packet(widac_reverse_core_t *, uint8_t *, size_t, uint64_t);
/* 0 rejected, 1 accepted current/initial session, 2 accepted new source session. */
unsigned widac_reverse_core_accept(widac_reverse_core_t *, const widac_packet_view_t *, uint64_t);
unsigned widac_reverse_core_service(widac_reverse_core_t *, uint64_t);
uint32_t widac_reverse_core_capture(widac_reverse_core_t *, int16_t *, uint32_t);
bool widac_reverse_core_accounting(const widac_reverse_core_t *);
#endif
