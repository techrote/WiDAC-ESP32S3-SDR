#ifndef WIDAC_CLOCK_CANDIDATE_H
#define WIDAC_CLOCK_CANDIDATE_H
#include "widac_frame_ring.h"
#include <stddef.h>
#include <string.h>

/* Shared host/firmware candidate. One consumer; same serialization as v1.
 * Target is PRE-read occupancy, not the low-water mark. No allocations.
 * PI gains: 3 ppm/frame, 3 ppm/frame/s; 250 ms occupancy smoothing.
 * Fractional phase Q32; upper half preserves report-8 phase semantics. */
/* Separate bounded packet service from the PCM controller. The caller takes
 * coherent snapshots under its respective locks; no nested lock is required. */
static inline unsigned widac_clock_playout_budget(bool primed, unsigned queued,
    uint32_t used, uint32_t target) {
    if (!primed) return 1;
    if (queued>=8u && used<=WIDAC_FRAME_RING_CAPACITY-480u) return 2;
    if (queued<=4u && used>=target+240u) return 0;
    return 1;
}
/* Caller serializes ring producer and consumer. Clear each transport epoch once
 * so producer-first and consumer-first reset orders preserve new PCM equally. */
static inline void widac_clock_ring_epoch(widac_frame_ring_t *r,
    uint32_t *ring_epoch, uint32_t generation) {
    if (*ring_epoch!=generation) {
        widac_frame_ring_keep_latest(r,0);
        *ring_epoch=generation;
    }
}
static inline int32_t widac_clock_clamp(int64_t x, int32_t limit) {
    return x > limit ? limit : x < -limit ? -limit : (int32_t)x;
}
static inline uint32_t widac_frame_ring_read_asrc_v2(widac_frame_ring_t *r,
    widac_asrc_t *a, int16_t *out, uint32_t frames, uint32_t target, uint32_t *underflow) {
    if (!r || !a || !out || !frames) return 0;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_relaxed);
    uint32_t available=w-rd;
    if (available>WIDAC_FRAME_RING_CAPACITY) {
        rd=w; available=0;
        atomic_store_explicit(&r->read_frame,rd,memory_order_release);
        memset(a,0,sizeof(*a));
    }
    if (!a->primed) {
        if (available<target || available<2u) {
            memset(out,0,(size_t)frames*2u*sizeof(*out));
            if (underflow) *underflow+=frames;
            return 0;
        }
        a->primed=true;
        a->phase_q16=0; a->phase_sub_q16=0;
    }
    /* Bound controller timestep to ring size even for unusual callback lengths. */
    uint32_t dt=frames>WIDAC_FRAME_RING_CAPACITY?WIDAC_FRAME_RING_CAPACITY:frames;
    int32_t error=(int32_t)available-(int32_t)(target>WIDAC_FRAME_RING_CAPACITY?WIDAC_FRAME_RING_CAPACITY:target);
    a->filtered_error_q8+=(int32_t)(((int64_t)error*256-a->filtered_error_q8)*dt/(12000u+dt));
    int32_t prop=3*a->filtered_error_q8/256;
    int32_t integral=widac_clock_clamp((int64_t)a->integral_ppm_q16+
        (int64_t)a->filtered_error_q8*dt*3*256/48000,1500*65536);
    int32_t proposed=prop+integral/65536;
    if ((proposed<=2000 && proposed>=-2000) ||
        (proposed>2000 && integral<a->integral_ppm_q16) ||
        (proposed< -2000 && integral>a->integral_ppm_q16)) a->integral_ppm_q16=integral;
    a->correction_ppm=widac_clock_clamp(prop+a->integral_ppm_q16/65536,2000);
    const uint64_t step=(uint64_t)(INT64_C(4294967296)+INT64_C(4294967296)*a->correction_ppm/1000000);
    uint64_t phase=(a->phase_q16<<16)|a->phase_sub_q16;
    uint32_t missing=0;
    for (uint32_t i=0;i<frames;++i) {
        if (w-rd<2u) { out[2u*i]=0; out[2u*i+1u]=0; ++missing; continue; }
        uint32_t n0=rd&(WIDAC_FRAME_RING_CAPACITY-1u), n1=(rd+1u)&(WIDAC_FRAME_RING_CAPACITY-1u);
        int32_t frac=(int32_t)(phase>>16);
        for (unsigned c=0;c<2;++c) {
            int64_t mixed=(int64_t)r->samples[n0][c]*(65536-frac)+(int64_t)r->samples[n1][c]*frac;
            out[2u*i+c]=(int16_t)(mixed/65536);
        }
        phase+=step; rd+=(uint32_t)(phase>>32); phase&=UINT64_C(0xffffffff);
    }
    atomic_store_explicit(&r->read_frame,rd,memory_order_release);
    a->phase_q16=phase>>16; a->phase_sub_q16=(uint16_t)phase;
    if (underflow) *underflow+=missing;
    return frames-missing;
}
#endif
