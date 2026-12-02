/* Offline synthetic one-ring clock laboratory; no networking or devices. */
#include "widac_clock_candidate.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t (*reader)(widac_frame_ring_t*,widac_asrc_t*,int16_t*,uint32_t,uint32_t,uint32_t*);
static int16_t wave[48000][2];
static uint32_t rng=123456789u;
static uint32_t random32(void) { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng; }
static void fixture(void) {
    for (unsigned i=0;i<48000;++i) {
        double t=6.283185307179586*i/48000.0;
        wave[i][0]=(int16_t)(12000*sin(997*t)+4000*sin(6001*t));
        wave[i][1]=(int16_t)(8000*sin(431*t)+5000*sin(16001*t));
    }
}
static void fill(int16_t *pcm,uint32_t n,uint64_t at) {
    for(uint32_t i=0;i<n;++i) {
        pcm[2*i]=wave[(at+i)%48000][0]; pcm[2*i+1]=wave[(at+i)%48000][1];
    }
}
static void run(const char *name,reader read,unsigned seconds,unsigned block,int ppm,int stress,uint32_t target) {
    widac_frame_ring_t r; widac_asrc_t a={0}; widac_frame_ring_init(&r);
    int16_t in[2048],out[1024]; uint64_t produced=0,missing=0,dropped=0,starvation=0,waiting=0,checks=0;
    unsigned min=4096,max=0; double sum=0,variation=0,err2=0; int previous=0;
    uint64_t remainder=0; unsigned backlog=0;
    unsigned steps=seconds*48000/block; rng=123456789u;
    for(unsigned k=0;k<steps;++k) {
        int drift=ppm+(stress==2?(int)(200.0*sin(6.283185307179586*k/steps)):0);
        remainder+=(uint64_t)block*(1000000+drift);
        unsigned n=(unsigned)(remainder/1000000); remainder%=1000000;
        backlog+=n;
        /* Jitter delays at most one production block, never silently deletes it. */
        if (stress==1 && backlog<2*block && random32()%53==0) n=0; else n=backlog;
        if(stress==3 && k%(48000/block*15)==0 && k) {
            widac_frame_ring_keep_latest(&r, target); memset(&a,0,sizeof(a));
        }
        assert(n<=1024); fill(in,n,produced); produced+=n; backlog-=n;
        unsigned accepted=widac_frame_ring_write(&r,in,n); dropped+=n-accepted;
        uint32_t used=widac_frame_ring_used(&r),uf=0;
        if(used<min)min=used;
        if(used>max)max=used;
        bool was=a.primed;
        uint32_t rd=atomic_load_explicit(&r.read_frame,memory_order_relaxed);
        double phase=(double)a.phase_q16/65536.0+(double)a.phase_sub_q16/4294967296.0;
        uint32_t count=read(&r,&a,out,block,target,&uf);
        assert(count+uf==block); assert(widac_frame_ring_used(&r)<=4096); assert(abs(a.correction_ppm)<=2000);
        missing+=uf; if(was) starvation+=uf; else waiting+=uf;
        /* Independent floating-point interpolation oracle, aligned to actual consumed PCM.
         * Sample one output per callback; does not claim end-to-end signal identity. */
        if(count && !dropped && stress!=3) {
            uint32_t ix=rd&(4096u-1u),iy=(rd+1u)&(4096u-1u);
            if(!was)phase=0;
            for(unsigned c=0;c<2;++c) {
                double ref=(1-phase)*r.samples[ix][c]+phase*r.samples[iy][c];
                double error=out[c]-ref; err2+=error*error; ++checks;
            }
        }
        if(k>=(48000/block)*10) { sum+=used; variation+=abs(a.correction_ppm-previous); }
        previous=a.correction_ppm;
    }
    printf("{\"mode\":\"%s\",\"seconds\":%u,\"block\":%u,\"target\":%u,\"ppm\":%d,\"stress\":%d,\"unprimed_zero_frames\":%" PRIu64 ",\"hard_zero_frames\":%" PRIu64 ",\"all_zero_fill_frames\":%" PRIu64 ",\"dropped_frames\":%" PRIu64 ",\"min_pre_read\":%u,\"max_pre_read\":%u,\"mean_after_10s\":%.3f,\"mean_correction_step_ppm\":%.3f,\"final_correction_ppm\":%d,\"pcm_reference_checks\":%" PRIu64 ",\"pcm_reference_rmse_lsb\":%.6f}\n",name,seconds,block,target,ppm,stress,waiting,starvation,missing,dropped,min,max,sum/(steps-(48000/block)*10),variation/(steps-(48000/block)*10),a.correction_ppm,checks,checks?sqrt(err2/checks):0);
}
int main(int argc,char **argv) {
    unsigned seconds=argc>1?(unsigned)strtoul(argv[1],NULL,10):120;
    if(seconds<11 || seconds>7200)return 2;
    fixture();
    for(unsigned v=0;v<3;++v) {
        reader f=v?widac_frame_ring_read_asrc_v2:widac_frame_ring_read_asrc;
        const char *name=v==2?"smoothed_pi_q32_guard":v?"smoothed_pi_q32":"pinned_q16";
        unsigned target=v==2?1200:960;
        run(name,f,seconds,240,200,0,target); run(name,f,seconds,480,-200,0,target);
        run(name,f,seconds,480,900,1,target); run(name,f,seconds,480,-900,2,target);
        run(name,f,seconds,480,200,3,target);
    }
    return 0;
}
