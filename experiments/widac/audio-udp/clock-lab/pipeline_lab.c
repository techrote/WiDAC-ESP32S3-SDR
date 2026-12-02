/* Deterministic virtual audio pipeline. Actual PCM rings, ASRC and jitter core.
 * The USB FIFOs and callback timing are abstractions, not TinyUSB emulation. */
#include "widac_clock_candidate.h"
#include "widac_jitter.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NS_MS UINT64_C(1000000)
#define NEVER UINT64_MAX
#define PACKETS 16u
#define HOST_FIFO 1078u

typedef struct { uint64_t time; uint32_t seq,session; int16_t pcm[480]; } packet;
static uint32_t rng=0x594d4143u;
static uint32_t random32(void) { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng; }
static int16_t tone[48000];
static uint64_t period(uint64_t ns,int ppm) { return ns*1000000/(1000000+ppm); }
static unsigned min_u(unsigned a,unsigned b) { return a<b?a:b; }
static void run(unsigned seconds,int mode,int skew,int lifecycle) {
    widac_frame_ring_t tx,rx; widac_asrc_t ta={0},ra={0}; widac_jitter_t j;
    widac_frame_ring_init(&tx); widac_frame_ring_init(&rx); widac_jitter_init(&j);
    packet pending[PACKETS]; for(unsigned i=0;i<PACKETS;++i)pending[i].time=NEVER;
    int16_t pcm[960],out[960]; unsigned seq=0,session=1,src_fifo=0,host_fifo=0;
    uint64_t produced=0,host_src_drop=0,tx_unprimed=0,tx_hard=0,tx_drop=0,network_loss=0;
    uint64_t reject=0,conceal=0,rx_drop=0,rx_wait=0,rx_hard=0,reset_zero=0,trim=0;
    uint64_t host_short=0,host_drop=0,host_prefill=0,output_frames=0,silent_blocks=0,hold=0,extra=0;
    unsigned starts=0,max_j=0,max_rx=0,max_tx=0; uint64_t first_nonzero=NEVER,first_start=NEVER;
    bool active=false,reset_pending=false; uint32_t generation=0,ring_epoch=0; unsigned target=mode?1200:960; uint64_t end=(uint64_t)seconds*1000*NS_MS;
    /* Host source, source service, TX packet clock, RX playout, RX mic callback,
     * host capture. Fixed virtual epochs, integer nanoseconds; synthetic offsets. */
    uint64_t times[]={0,NS_MS/2,2*NS_MS,3*NS_MS,7*NS_MS,8*NS_MS};
    uint64_t periods[]={period(NS_MS,skew/2),period(NS_MS,skew),period(5*NS_MS,skew),
        period(5*NS_MS,-skew),period(10*NS_MS,-skew),period(NS_MS,-skew/2)};
    rng=0x594d4143u;
    for (;;) {
        uint64_t t=NEVER; unsigned event=0;
        for(unsigned i=0;i<6;++i)if(times[i]<t){t=times[i];event=i;}
        for(unsigned i=0;i<PACKETS;++i)if(pending[i].time<t){t=pending[i].time;event=6+i;}
        if(t>=end)break;
        if(event<6)times[event]+=periods[event];
        if(event==0) { unsigned n=min_u(48,2048-src_fifo); src_fifo+=n; host_src_drop+=48-n; }
        else if(event==1) {
            unsigned n=min_u(src_fifo,240); src_fifo-=n;
            for(unsigned k=0;k<n;++k){pcm[2*k]=tone[(produced+k)%48000];pcm[2*k+1]=pcm[2*k];}
            produced+=n; tx_drop+=n-widac_frame_ring_write(&tx,pcm,n);
        } else if(event==2) {
            /* One controlled 30 ms transport interruption and one source epoch change. */
            if(lifecycle && session==1 && t>=UINT64_C(22)*1000*NS_MS) { session++;seq=0; }
            bool primed=ta.primed; uint32_t uf=0;
            widac_frame_ring_read_asrc(&tx,&ta,pcm,240,720,&uf);
            if(primed)tx_hard+=uf;else tx_unprimed+=uf;
            if(lifecycle && t>=UINT64_C(12)*1000*NS_MS && t<UINT64_C(12030)*NS_MS) network_loss++;
            else {
                unsigned k=0; while(k<PACKETS && pending[k].time!=NEVER)++k;
                assert(k<PACKETS); pending[k].time=t+(2+random32()%5)*NS_MS;
                pending[k].seq=seq; pending[k].session=session; memcpy(pending[k].pcm,pcm,960);
            }
            ++seq;
        } else if(event==3) {
            if(mode==2)widac_clock_ring_epoch(&rx,&ring_epoch,generation);
            unsigned n=mode==2?widac_clock_playout_budget(j.primed,j.queued,widac_frame_ring_used(&rx),target):1;
            if(!n)++hold;
            if(n==2)++extra;
            for(unsigned k=0;k<n;++k) {
                widac_playout_info_t info;
                if(!widac_jitter_pop(&j,(uint8_t*)pcm,&info))break;
                if(info.concealed)++conceal;
                rx_drop+=240-widac_frame_ring_write(&rx,pcm,240);
            }
            if(!active) {
                unsigned old=widac_frame_ring_used(&rx); widac_frame_ring_keep_latest(&rx,target+960);
                trim+=old-widac_frame_ring_used(&rx);
            }
        } else if(event==4) {
            bool next=t>=250*NS_MS && (!lifecycle || (t%(15*1000*NS_MS))<10*1000*NS_MS);
            if(next&&!active) {
                active=true; ++starts; if(first_start==NEVER)first_start=t;
                unsigned old=widac_frame_ring_used(&rx); widac_frame_ring_keep_latest(&rx,target);
                trim+=old-widac_frame_ring_used(&rx); memset(&ra,0,sizeof(ra));
                host_fifo=539; host_prefill+=539; /* pinned UAC silence, abstract FIFO */
            } else if(!next) { active=false; host_fifo=0; }
            if(active) {
                uint32_t uf=0; bool primed=ra.primed;
                if(reset_pending) {
                    if(mode==2)widac_clock_ring_epoch(&rx,&ring_epoch,generation);
                    else widac_frame_ring_discard_queued(&rx);
                    memset(&ra,0,sizeof(ra)); memset(out,0,sizeof(out)); reset_zero+=480; reset_pending=false;
                }
                else {
                    if(mode)widac_frame_ring_read_asrc_v2(&rx,&ra,out,480,target,&uf);
                    else widac_frame_ring_read_asrc(&rx,&ra,out,480,target,&uf);
                    if(primed)rx_hard+=uf;else rx_wait+=uf;
                }
                bool nonzero=false;for(unsigned k=0;k<960;++k)if(out[k]){nonzero=true;break;}
                if(nonzero && first_nonzero==NEVER)first_nonzero=t;
                if(!nonzero)++silent_blocks;
                output_frames+=480;
                unsigned accepted=min_u(480,HOST_FIFO-host_fifo); host_fifo+=accepted; host_drop+=480-accepted;
            }
        } else if(event==5) {
            if(active) { unsigned n=min_u(48,host_fifo); host_fifo-=n; host_short+=48-n; }
        } else {
            packet *p=&pending[event-6];
            bool changed=j.have_session && j.session_id!=p->session;
            widac_packet_view_t view={.session_id=p->session,.sequence=p->seq,.first_frame=(uint64_t)p->seq*240,
                .frames=240,.pcm=(uint8_t*)p->pcm,.pcm_bytes=960};
            if(!widac_jitter_push(&j,&view))++reject;
            if(changed) {
                ++generation;
                if(mode!=2)widac_frame_ring_discard_queued(&rx);
                reset_pending=true;
            }
            p->time=NEVER;
        }
        if(j.queued>max_j)max_j=j.queued;
        unsigned u=widac_frame_ring_used(&rx);if(u>max_rx)max_rx=u;
        u=widac_frame_ring_used(&tx);if(u>max_tx)max_tx=u;
        assert(max_j<=16 && max_rx<=4096 && max_tx<=4096 && host_fifo<=HOST_FIFO);
    }
    printf("{\"mode\":%d,\"seconds\":%u,\"clock_skew_ppm\":%d,\"lifecycle\":%d,\"starts\":%u,\"first_app_nonzero_ms\":%.3f,\"host_source_drop\":%" PRIu64 ",\"tx_wait\":%" PRIu64 ",\"tx_hard\":%" PRIu64 ",\"tx_drop\":%" PRIu64 ",\"network_loss\":%" PRIu64 ",\"jitter_reject\":%" PRIu64 ",\"concealed_packets\":%" PRIu64 ",\"rx_drop\":%" PRIu64 ",\"rx_wait\":%" PRIu64 ",\"rx_hard\":%" PRIu64 ",\"session_reset_zero\":%" PRIu64 ",\"discarded_idle_frames\":%" PRIu64 ",\"app_output_frames\":%" PRIu64 ",\"app_silent_blocks\":%" PRIu64 ",\"abstract_usb_prefill\":%" PRIu64 ",\"abstract_usb_short\":%" PRIu64 ",\"abstract_usb_drop\":%" PRIu64 ",\"max_jitter_packets\":%u,\"max_rx_frames\":%u,\"max_tx_frames\":%u,\"playout_holds\":%" PRIu64 ",\"playout_extra_budgets\":%" PRIu64 "}\n",mode,seconds,skew,lifecycle,starts,first_nonzero==NEVER?-1.0:(double)(first_nonzero-first_start)/NS_MS,host_src_drop,tx_unprimed,tx_hard,tx_drop,network_loss,reject,conceal,rx_drop,rx_wait,rx_hard,reset_zero,trim,output_frames,silent_blocks,host_prefill,host_short,host_drop,max_j,max_rx,max_tx,hold,extra);
}
int main(int argc,char **argv) {
    unsigned seconds=argc>1?(unsigned)strtoul(argv[1],NULL,10):120;
    if(seconds<30 || seconds>7200)return 2;
    for(unsigned i=0;i<48000;++i)tone[i]=(int16_t)(12000*sin(6.283185307179586*997*i/48000.0));
    for(int mode=0;mode<3;++mode){run(seconds,mode,200,0);run(seconds,mode,-200,0);run(seconds,mode,200,1);}
    return 0;
}
