#include "widac_frame_ring.h"

#include <stddef.h>
#include <string.h>

void widac_frame_ring_init(widac_frame_ring_t *r) {
    if(!r) return;
    memset(r->samples,0,sizeof(r->samples));
    atomic_store_explicit(&r->write_frame,0,memory_order_relaxed);
    atomic_store_explicit(&r->read_frame,0,memory_order_relaxed);
}

uint32_t widac_frame_ring_used(const widac_frame_ring_t *r) {
    if(!r) return 0;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_acquire);
    return w-rd;
}

uint32_t widac_frame_ring_write(widac_frame_ring_t *r,const int16_t *pcm,uint32_t frames) {
    if(!r||!pcm||!frames) return 0;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_relaxed);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_acquire);
    uint32_t used=w-rd;
    if(used>WIDAC_FRAME_RING_CAPACITY) return 0;
    uint32_t accepted=WIDAC_FRAME_RING_CAPACITY-used;
    if(accepted>frames) accepted=frames;
    for(uint32_t i=0;i<accepted;++i) {
        uint32_t n=(w+i)&(WIDAC_FRAME_RING_CAPACITY-1u);
        r->samples[n][0]=pcm[2u*i]; r->samples[n][1]=pcm[2u*i+1u];
    }
    atomic_store_explicit(&r->write_frame,w+accepted,memory_order_release);
    return accepted;
}

uint32_t widac_frame_ring_read(widac_frame_ring_t *r,int16_t *pcm,uint32_t frames) {
    if(!r||!pcm||!frames) return 0;
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_relaxed);
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t available=w-rd;
    if(available>WIDAC_FRAME_RING_CAPACITY) return 0;
    uint32_t count=available<frames?available:frames;
    for(uint32_t i=0;i<count;++i) {
        uint32_t n=(rd+i)&(WIDAC_FRAME_RING_CAPACITY-1u);
        pcm[2u*i]=r->samples[n][0]; pcm[2u*i+1u]=r->samples[n][1];
    }
    atomic_store_explicit(&r->read_frame,rd+count,memory_order_release);
    return count;
}

void widac_frame_ring_discard_produced(widac_frame_ring_t *r) {
    if(!r) return;
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_acquire);
    atomic_store_explicit(&r->write_frame,rd,memory_order_release);
}

void widac_frame_ring_discard_queued(widac_frame_ring_t *r) {
    if(!r) return;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    atomic_store_explicit(&r->read_frame,w,memory_order_release);
}

void widac_frame_ring_keep_latest(widac_frame_ring_t *r,uint32_t keep_frames) {
    if(!r) return;
    if(keep_frames>WIDAC_FRAME_RING_CAPACITY) keep_frames=WIDAC_FRAME_RING_CAPACITY;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_relaxed);
    uint32_t used=w-rd;
    if(used>WIDAC_FRAME_RING_CAPACITY) {
        atomic_store_explicit(&r->read_frame,w-keep_frames,memory_order_release);
    } else if(used>keep_frames) {
        atomic_store_explicit(&r->read_frame,w-keep_frames,memory_order_release);
    }
}

uint32_t widac_frame_ring_read_asrc(widac_frame_ring_t *r,widac_asrc_t *a,
                                    int16_t *out,uint32_t frames,uint32_t target,
                                    uint32_t *underflow) {
    if(!r||!a||!out) return 0;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_relaxed);
    uint32_t available=w-rd;
    if(available>WIDAC_FRAME_RING_CAPACITY) {
        available=0; rd=w; atomic_store_explicit(&r->read_frame,rd,memory_order_release);
        a->phase_q16=0;
    }
    if(!a->primed) {
        if(available<target) {
            memset(out,0,(size_t)frames*2u*sizeof(int16_t));
            if(underflow) *underflow+=frames;
            return 0;
        }
        a->primed=true; a->phase_q16=0;
    }
    int32_t error=(int32_t)available-(int32_t)target;
    int32_t integral=a->integral_error+error;
    if(integral>20000) integral=20000; else if(integral< -20000) integral= -20000;
    a->integral_error=integral;
    int32_t ppm=error*3+integral/64;
    if(ppm>2000) ppm=2000; else if(ppm< -2000) ppm= -2000;
    a->correction_ppm=ppm;
    const int64_t step=INT64_C(65536)+(INT64_C(65536)*ppm)/1000000;
    uint64_t phase=a->phase_q16; uint32_t missing=0;
    for(uint32_t i=0;i<frames;++i) {
        if(w-rd<2u) { out[2u*i]=0; out[2u*i+1u]=0; missing++; continue; }
        uint32_t n0=rd&(WIDAC_FRAME_RING_CAPACITY-1u);
        uint32_t n1=(rd+1u)&(WIDAC_FRAME_RING_CAPACITY-1u);
        int32_t fraction=(int32_t)(phase&UINT64_C(0xFFFF));
        for(unsigned c=0;c<2;++c) {
            int64_t mixed=(int64_t)r->samples[n0][c]*(65536-fraction)+
                          (int64_t)r->samples[n1][c]*fraction;
            out[2u*i+c]=(int16_t)(mixed/65536);
        }
        phase+=(uint64_t)step; rd+=(uint32_t)(phase>>16); phase&=UINT64_C(0xFFFF);
    }
    atomic_store_explicit(&r->read_frame,rd,memory_order_release);
    a->phase_q16=phase;
    if(underflow) *underflow+=missing;
    return frames-missing;
}
