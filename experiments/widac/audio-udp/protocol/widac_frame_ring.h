#ifndef WIDAC_FRAME_RING_H
#define WIDAC_FRAME_RING_H

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#define WIDAC_FRAME_RING_CAPACITY 4096u

typedef struct {
    int16_t samples[WIDAC_FRAME_RING_CAPACITY][2];
    _Atomic uint32_t write_frame;
    _Atomic uint32_t read_frame;
} widac_frame_ring_t;

typedef struct {
    uint64_t phase_q16;
    int32_t integral_error;
    int32_t correction_ppm;
    bool primed;
    /* Opt-in clock candidate; zero-initialized at existing generation boundaries. */
    int32_t filtered_error_q8;
    int32_t integral_ppm_q16;
    uint16_t phase_sub_q16;
} widac_asrc_t;

void widac_frame_ring_init(widac_frame_ring_t *ring);
uint32_t widac_frame_ring_used(const widac_frame_ring_t *ring);
uint32_t widac_frame_ring_write(widac_frame_ring_t *ring,const int16_t *stereo,uint32_t frames);
uint32_t widac_frame_ring_read(widac_frame_ring_t *ring,int16_t *stereo,uint32_t frames);
/* Producer owns write_frame; consumer owns read_frame. Call from that owner only. */
void widac_frame_ring_discard_produced(widac_frame_ring_t *ring);
void widac_frame_ring_discard_queued(widac_frame_ring_t *ring);
/* Caller must serialize with the consumer; retain only the newest keep_frames. */
void widac_frame_ring_keep_latest(widac_frame_ring_t *ring,uint32_t keep_frames);
uint32_t widac_frame_ring_read_asrc(widac_frame_ring_t *ring,widac_asrc_t *asrc,
                                    int16_t *stereo_out,uint32_t frames,uint32_t target_frames,
                                    uint32_t *underflow_frames);

#endif
