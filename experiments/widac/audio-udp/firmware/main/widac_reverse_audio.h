#ifndef WIDAC_REVERSE_AUDIO_H
#define WIDAC_REVERSE_AUDIO_H
#include <stdatomic.h>
#include "esp_err.h"
#include "widac_reverse_core.h"
/* WIDAC_DUPLEX_EXPERIMENT only. Reverse v1 uses UDP49001; primary UDP49000
 * and HID Reports1-8 retain their contracts. */
#define WIDAC_REVERSE_PORT 49001u
typedef struct {
    widac_reverse_stats_t audio;
    uint32_t wire_packets_sent, wire_send_errors, wire_invalid_packets;
    uint32_t wire_wrong_peer_packets, socket_errors, callback_lock_misses;
    uint32_t callback_lock_zero_frames, callback_lock_rejected_frames;
    uint32_t invalid_callback_frames, input_epoch, stack_low_water_bytes;
    uint32_t service_max_us, socket_epoch_reopens, generation_discarded_packets;
    uint32_t post_enqueue_epoch_packets, wire_lock_rejected_packets, service_lock_misses;
} widac_reverse_snapshot_t;
esp_err_t widac_reverse_audio_init(bool source_board, widac_frame_ring_t *unused_ring,
    widac_jitter_t *unused_source_jitter, const _Atomic bool *wifi_connected);
esp_err_t widac_reverse_audio_start(void);
void widac_reverse_audio_peer_changed(void);
void widac_reverse_audio_stream_changed(bool capture_direction, bool active);
uint32_t widac_reverse_audio_epoch(void);
esp_err_t widac_reverse_audio_playback(uint8_t *, size_t);
esp_err_t widac_reverse_audio_capture(uint8_t *, size_t, size_t *);
bool widac_reverse_audio_snapshot(widac_reverse_snapshot_t *);
#endif
