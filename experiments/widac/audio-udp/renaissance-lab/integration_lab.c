/* Actual DSP/packet/microphone-policy cores coupled by virtual clocks.
 * Endpoint FIFO scheduling is an abstraction. The packet-size decision below
 * reproduces TinyUSB ab4a1817907ed865b10a712b5e03e5e0a9902df5
 * src/class/audio/audio_device.c:audiod_tx_packet_size for the pinned
 * 48 kHz stereo PCM16, 4312-byte FIFO, 196-byte endpoint profile.
 * No device execution, WASAPI position continuity, or physical latency claim. */
#include "widac_adaptive_playout.h"
#include "widac_adaptive_clock.h"
#include "widac_clock_candidate.h"
#include "widac_packet_recovery.h"
#include "widac_mic_service.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NS_US UINT64_C(1000)
#define NS_MS UINT64_C(1000000)
#define NEVER UINT64_MAX
#define USB_FIFO_FRAMES 1078u
#define USB_PREFILL_FRAMES 539u
#define SOURCE_FIFO_FRAMES 2048u
#define BLOCK 480u
#define PACKET 240u
#define HEAP_CAP 32u
#define HIST 512u
#define SCENARIOS 14u
#ifdef WIDAC_INTEGRATION_OBSERVER_CANDIDATES
#define OBSERVER_PROFILES 2u
#else
#define OBSERVER_PROFILES 0u
#endif
#ifdef WIDAC_INTEGRATION_PHASE_OBSERVER
#define PHASE_PROFILES 2u
#else
#define PHASE_PROFILES 0u
#endif
#ifdef WIDAC_INTEGRATION_RESERVE_GUARD
#define GUARDED_PROFILES 4u
#else
#define GUARDED_PROFILES 0u
#endif
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
#define MIC_RECOVERY_PROFILES 2u
#else
#define MIC_RECOVERY_PROFILES 0u
#endif
#ifdef WIDAC_INTEGRATION_V2_CONTROL
#define V2_CONTROL_PROFILES 5u
#else
#define V2_CONTROL_PROFILES 0u
#endif
#define PROFILES (12u+OBSERVER_PROFILES+PHASE_PROFILES+GUARDED_PROFILES+MIC_RECOVERY_PROFILES+V2_CONTROL_PROFILES)

typedef struct {
    const char *name;
    unsigned asrc,jitter,reserve,target,kernel;
    bool observer,demand,centered,packet_recovery;
    unsigned observer_profile;bool gentle,epoch_fence,phase_observer,reserve_guard,mic_recovery,v2_control,feedforward;
} profile;
static const profile profiles[PROFILES]={
    {"original-periodic",0,0,0,960,0,false,false,false,false,0,false,false,false,false,false,false,true},
    {"clock-v2-periodic",1,1,0,1200,0,false,false,false,false,0,false,false,false,false,false,false,true},
    {"usb-demand-capacity",1,1,0,1200,0,false,true,false,false,0,false,true,false,false,false,false,true},
    {"usb-demand-centered",1,1,0,1200,0,false,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-capacity",2,2,10,1200,1,true,true,false,false,0,false,true,false,false,false,false,true},
    {"integrated-centered",2,2,10,1200,1,true,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-low-centered",2,2,5,1200,1,true,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-resilient-centered",2,2,20,1440,1,true,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-periodic",2,2,10,1200,1,true,false,false,false,0,false,true,false,false,false,false,true},
    {"integrated-linear-centered",2,2,10,1200,0,true,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-fir8-centered",2,2,10,1200,2,true,true,true,false,0,false,true,false,false,false,false,true},
    {"integrated-packet-recovery-centered",2,2,10,1200,1,true,true,true,true,0,false,true,false,false,false,false,true}
#ifdef WIDAC_INTEGRATION_OBSERVER_CANDIDATES
    ,{"integrated-stableq16-gentle-centered",2,2,10,1200,1,true,true,true,false,1,true,true,false,false,false,false,true}
    ,{"integrated-tracking-gentle-centered",2,2,10,1200,1,true,true,true,false,2,true,true,false,false,false,false,true}
#endif
#ifdef WIDAC_INTEGRATION_PHASE_OBSERVER
    ,{"integrated-tracking-phase-centered",2,2,10,1200,1,true,true,true,false,2,false,true,true,false,false,false,true}
    ,{"integrated-tracking-phase-gentle-centered",2,2,10,1200,1,true,true,true,false,2,true,true,true,false,false,false,true}
#endif
#ifdef WIDAC_INTEGRATION_RESERVE_GUARD
    ,{"integrated-guarded-centered",2,2,10,1200,1,true,true,true,false,0,false,true,false,true,false,false,true}
    ,{"integrated-guarded-resilient-centered",2,2,20,1440,1,true,true,true,false,0,false,true,false,true,false,false,true}
    ,{"integrated-guarded-periodic",2,2,10,1200,1,true,false,false,false,0,false,true,false,true,false,false,true}
    ,{"integrated-guarded-capacity",2,2,10,1200,1,true,true,false,false,0,false,true,false,true,false,false,true}
#endif
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
    ,{"integrated-guarded-recovery-centered",2,2,10,1200,1,true,true,true,false,0,false,true,false,true,true,false,true}
    ,{"integrated-guarded-recovery-resilient-centered",2,2,20,1440,1,true,true,true,false,0,false,true,false,true,true,false,true}
#endif
#ifdef WIDAC_INTEGRATION_V2_CONTROL
    ,{"integrated-guarded-v2-centered",2,2,10,1200,1,true,true,true,false,0,false,true,false,true,false,true,true}
    ,{"integrated-guarded-resilient-v2-centered",2,2,20,1440,1,true,true,true,false,0,false,true,false,true,false,true,true}
    ,{"integrated-tracking-phase-v2-centered",2,2,10,1200,1,true,true,true,false,2,false,true,true,false,false,true,true}
    ,{"guarded-balanced-v2-no-feedforward",2,2,10,1200,1,false,true,true,false,0,false,true,false,true,false,true,false}
    ,{"guarded-resilient-v2-no-feedforward",2,2,20,1440,1,false,true,true,false,0,false,true,false,true,false,true,false}
#endif
};
static const char *scenario_names[SCENARIOS]={
    "nominal","independent_plus200_minus200","independent_minus200_plus200",
    "asymmetric_plus1200_minus300","independent_sinusoidal_drift",
    "ordered13ms_jitter_and_reorder","correlated30ms_network_stall",
    "abstract_endpoint_handoff25ms_stall","endpoint_close_reopen_and_source_restart",
    "packet_loss_and_bursts","outside_range_2600ppm","partial_endpoint_acceptance",
    "microphone_task25ms_stall","microphone_task_clustered25ms_stalls"
};
/* Source host, TX device, RX device, host USB SOF are distinct clocks. */
static const int clock_ppm[SCENARIOS][4]={
    {0,0,0,0},{100,200,-200,-100},{-100,-200,200,100},
    {-250,1200,-300,100},{0,0,0,0},{0,0,0,0},{0,0,0,0},
    {0,0,0,0},{0,0,0,0},{0,0,0,0},{0,1800,-800,-800},{0,0,0,0},
    {0,0,0,0},{0,0,0,0}
};
typedef struct { uint8_t kind; uint32_t generation; uint64_t packet_ns,callback_ns,source_ns; } tag;
typedef struct {
    uint64_t due,generated,stamp,frame,source_ns;
    uint32_t sequence,session;
    int16_t pcm[PACKET*2u];
} packet;
typedef struct {
    uint64_t src_host_frames,src_fifo_drop,src_fifo_consumed,src_fifo_discard;
    uint64_t tx_written,tx_consumed,tx_discard,tx_ring_drop,tx_prime_zero,tx_hard_zero;
    uint64_t tx_packets,network_loss,network_duplicates,rx_accepted,rx_rejected;
    uint64_t packet_original,packet_gap,ring_written,ring_consumed,ring_discard,ring_drop;
    uint64_t mic_callbacks,mic_frames,ring_hard_zero,ring_prime_zero,session_zero;
    uint64_t fifo_queued,fifo_consumed,fifo_epoch_discard,prefill_inserted;
    uint64_t usb_frames,usb_events,usb_no_packet_events,usb_47,usb_48,usb_49;
    uint64_t usb_zero_pcm_frames,usb_prefill_frames,usb_ring_hard_frames,usb_prime_frames,usb_reset_frames;
    uint64_t underfilled_transfer_frames,preceding_epoch_fifo_frames,first_slice_unknown_frames;
    uint64_t partial_suffix_discard_frames,mic_task_block_episodes,mic_recovery_boosted_productions;
    uint64_t observer_valid_callbacks,applied_rate_callbacks,integral_frozen_callbacks,correction_saturated_callbacks;
    uint64_t feedforward_opposed_callbacks,correction_change_sum,callback_interval_sum,callback_interval_count;
    uint64_t starts,first_slice_count,first_slice_silent,first_slice_frames;
    uint64_t q_hist[17],ring_hist[65],fifo_hist[35],source_hist[33];
    uint64_t queue_age_hist[HIST],asrc_age_hist[HIST],host_age_hist[HIST],usb_age_hist[HIST];
    uint64_t source_packet_hist[HIST],source_host_hist[HIST];
    uint64_t source_packet_count,source_host_count,source_packet_sum,source_host_sum;
    uint64_t source_packet_max,source_host_max;
    uint64_t queue_age_count,asrc_age_count,host_age_count,usb_age_count;
    uint64_t queue_age_sum,asrc_age_sum,host_age_sum,usb_age_sum;
    uint64_t queue_age_max,asrc_age_max,host_age_max,usb_age_max;
    uint64_t callback_interval_max,first_host_audio_ns,active_ns;
    uint32_t max_queue,max_ring,max_fifo,max_source;
} metrics;
typedef struct {
    const profile *p;unsigned scenario;
    widac_frame_ring_t tx,rx;
    widac_asrc_t tx_asrc,rx_v1;
    widac_adaptive_asrc_t rx_v3;
    widac_rate_observer_t observer;
    widac_jitter_t jitter;
    widac_adaptive_playout_t playout;
    widac_packet_recovery_t plc;
    widac_mic_service_t mic;
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
    widac_mic_recovery_window_t mic_recovery;
#endif
    metrics m;
    uint64_t times[7],end,output_frontier,output_event_us,source_wave_frame,source_stamp,source_first_frame;
    uint64_t ring_stamp[WIDAC_FRAME_RING_CAPACITY],queue_stamp[16],queue_arrival[16];
    uint64_t source_fifo_time[SOURCE_FIFO_FRAMES],tx_ring_time[WIDAC_FRAME_RING_CAPACITY];
    uint64_t rx_ring_source[WIDAC_FRAME_RING_CAPACITY],queue_source[16];
    packet heap[HEAP_CAP];unsigned heap_size;
    int16_t source_fifo[SOURCE_FIFO_FRAMES][2],fifo[USB_FIFO_FRAMES][2],pending[BLOCK][2];
    tag fifo_tags[USB_FIFO_FRAMES],pending_tags[BLOCK];
    int16_t linear_pcm[49][2];tag linear_tags[49];
    uint32_t source_read,source_write,fifo_read,fifo_write;
    uint32_t seq,session,generation,ring_epoch,observer_generation;
    unsigned blackout;
    bool active,reset_pending,source_restarted,first_slice_open;
    uint64_t capture_start,active_start,last_callback,first_slice_nonzero;
    uint64_t periodic_deadline,last_task_block_end;
    int32_t previous_correction;
    FILE *trace;uint64_t last_trace;
} simulation;
static int16_t tone[48000];
static const char *trace_directory;
static unsigned target_override;
static bool fixed48;
static unsigned fault_phase;
static uint32_t hash32(uint32_t x){
    x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;
}
static unsigned min_u(unsigned a,unsigned b){return a<b?a:b;}
static uint64_t period(uint64_t ns,int ppm){return ns*1000000u/(uint64_t)(1000000+ppm);}
static int ppm(const simulation *s,unsigned domain,uint64_t t){
    if(s->scenario!=4)return clock_ppm[s->scenario][domain];
    if(domain==1)return (int)(600*sin(6.283185307179586*(double)t/(120000.0*NS_MS)));
    if(domain==2)return (int)(100*sin(6.283185307179586*(double)t/(73000.0*NS_MS)+0.8));
    return 0;
}
/* Local device timestamp clocks follow the same oscillator model as their
 * scheduled tasks. Integrate the sinusoidal ppm profile analytically rather
 * than multiplying current ppm by the entire elapsed lifetime. */
static uint64_t clock_us(const simulation *s,unsigned domain,uint64_t t){
    double seconds=(double)t/(1000.0*NS_MS),offset;
    if(s->scenario==4&&domain==1){
        double omega=6.283185307179586/120.0;
        offset=600.0/omega*(1.0-cos(omega*seconds));
    }else if(s->scenario==4&&domain==2){
        double omega=6.283185307179586/73.0;
        offset=100.0/omega*(cos(0.8)-cos(omega*seconds+0.8));
    }else offset=clock_ppm[s->scenario][domain]*seconds;
    return (uint64_t)(seconds*1000000.0+offset);
}
static unsigned hist_bucket(uint64_t ns){
    uint64_t x=ns/NS_MS;return x>=HIST?HIST-1u:(unsigned)x;
}
static double pct(const uint64_t *h,unsigned size,uint64_t count,unsigned percentile){
    if(!count)return -1;
    uint64_t need=(count*percentile+99)/100,seen=0;
    for(unsigned k=0;k<size;++k){seen+=h[k];if(seen>=need)return (double)k;}
    return -1;
}
static void age_record(uint64_t *hist,uint64_t *count,uint64_t *sum,uint64_t *maximum,uint64_t age){
    ++hist[hist_bucket(age)];++*count;*sum+=age/NS_US;if(age>*maximum)*maximum=age;
}
static unsigned source_used(const simulation *s){return s->source_write-s->source_read;}
static unsigned fifo_used(const simulation *s){return s->fifo_write-s->fifo_read;}
static void heap_push(simulation *s,const packet *p){
    assert(s->heap_size<HEAP_CAP);unsigned at=s->heap_size++;
    while(at){
        unsigned parent=(at-1u)/2u;
        if(s->heap[parent].due<=p->due)break;
        s->heap[at]=s->heap[parent];at=parent;
    }
    s->heap[at]=*p;
}
static packet heap_pop(simulation *s){
    assert(s->heap_size);packet result=s->heap[0],last=s->heap[--s->heap_size];
    if(!s->heap_size)return result;
    unsigned at=0;
    while(2u*at+1u<s->heap_size){
        unsigned child=2u*at+1u;
        if(child+1u<s->heap_size&&s->heap[child+1u].due<s->heap[child].due)++child;
        if(last.due<=s->heap[child].due)break;
        s->heap[at]=s->heap[child];at=child;
    }
    s->heap[at]=last;return result;
}
static void reset_asrc(simulation *s){
    memset(&s->rx_v1,0,sizeof(s->rx_v1));
    widac_adaptive_asrc_init(&s->rx_v3,(widac_resampler_kind_t)s->p->kernel,false);
#ifdef WIDAC_INTEGRATION_V2_CONTROL
    widac_adaptive_asrc_set_v2_control(&s->rx_v3,s->p->v2_control);
#endif
#ifdef WIDAC_INTEGRATION_OBSERVER_CANDIDATES
    widac_adaptive_asrc_set_phase_servo(&s->rx_v3,s->p->gentle);
#endif
    ++s->observer_generation;s->output_frontier=0;s->output_event_us=0;s->previous_correction=0;
}
static void ring_clear(simulation *s){
    s->m.ring_discard+=widac_frame_ring_used(&s->rx);
    widac_frame_ring_keep_latest(&s->rx,0);
}
static bool mic_recovery_boosted(const simulation *s,uint64_t t){
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
    return s->p->mic_recovery&&widac_mic_recovery_window_boosted(&s->mic_recovery,clock_us(s,2,t));
#else
    (void)s;(void)t;return false;
#endif
}
static bool can_produce(const simulation *s,uint64_t t){
    return widac_mic_service_can_produce(USB_FIFO_FRAMES*4u,fifo_used(s)*4u,
        BLOCK*4u,192u,s->p->centered&&!mic_recovery_boosted(s,t));
}
static void reset_mic_recovery(simulation *s){
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
    widac_mic_recovery_window_reset(&s->mic_recovery);
#else
    (void)s;
#endif
}
static void request_mic(simulation *s,uint64_t t){
    if(s->p->demand&&s->active&&!s->mic.pending_bytes&&can_produce(s,t)){
        uint64_t wanted=t+100*NS_US;
        if(s->times[6]>wanted)s->times[6]=wanted;
    }
}
/* Endpoint alternate-setting close/open clears the endpoint FIFO. This is not
 * the bus suspend/resume path, which does not automatically clear or prefill. */
static void stream_transition(simulation *s,bool active,uint64_t t){
    if(s->active==active)return;
    if(s->active)s->m.active_ns+=t-s->active_start;
    s->active=active;reset_mic_recovery(s);
    widac_mic_service_transition(&s->mic,active,s->generation,true);
    s->m.fifo_epoch_discard+=fifo_used(s);s->fifo_read=s->fifo_write=0;
    if(!active){s->times[6]=NEVER;return;}
    ++s->m.starts;s->capture_start=t;s->active_start=t;
    s->first_slice_nonzero=0;s->first_slice_open=true;
    unsigned before=widac_frame_ring_used(&s->rx);
    widac_frame_ring_keep_latest(&s->rx,s->p->target);
    s->m.ring_discard+=before-widac_frame_ring_used(&s->rx);reset_asrc(s);
    for(unsigned k=0;k<USB_PREFILL_FRAMES;++k){
        s->fifo[k][0]=s->fifo[k][1]=0;
        s->fifo_tags[k]=(tag){.kind=4,.generation=s->generation,.packet_ns=0,.callback_ns=0};
    }
    s->fifo_write=USB_PREFILL_FRAMES;s->m.prefill_inserted+=USB_PREFILL_FRAMES;
    if(s->p->demand)request_mic(s,t);
    else s->times[4]=s->periodic_deadline=t+100*NS_US;
}
/* Exact pinned 48 kHz flow-control specialization. The blackout persists across
 * ordinary stream transitions, matching the static source variable. */
static unsigned usb_packet_frames(simulation *s){
    unsigned count=fifo_used(s)*4u;
    if(fixed48)return count<192u?0u:48u;
    if(count<188u)return 0u;
    if(count<2152u&&!s->blackout){s->blackout=10u;return 47u;}
    if(count>2160u&&!s->blackout){s->blackout=10u;return 49u;}
    if(s->blackout)--s->blackout;
    return 48u;
}
static void source_host(simulation *s,uint64_t t){
    s->times[0]+=period(NS_MS,ppm(s,0,t));
    unsigned room=SOURCE_FIFO_FRAMES-source_used(s),n=min_u(48u,room);
    for(unsigned k=0;k<n;++k){
        unsigned at=(s->source_write+k)%SOURCE_FIFO_FRAMES;
        s->source_fifo[at][0]=tone[(s->source_wave_frame+k)%48000u];
        s->source_fifo[at][1]=tone[(s->source_wave_frame+k+731u)%48000u];
        s->source_fifo_time[at]=t;
    }
    s->source_write+=n;s->source_wave_frame+=48u;
    s->m.src_host_frames+=48u;s->m.src_fifo_drop+=48u-n;
}
static void source_service(simulation *s,uint64_t t){
    s->times[1]+=period(NS_MS,ppm(s,1,t));
    unsigned n=min_u(source_used(s),240u);int16_t pcm[480];uint64_t timestamps[240];
    for(unsigned k=0;k<n;++k){
        unsigned at=(s->source_read+k)%SOURCE_FIFO_FRAMES;
        pcm[2*k]=s->source_fifo[at][0];pcm[2*k+1]=s->source_fifo[at][1];
        timestamps[k]=s->source_fifo_time[at];
    }
    s->source_read+=n;s->m.src_fifo_consumed+=n;
    uint32_t write=atomic_load(&s->tx.write_frame);
    unsigned accepted=widac_frame_ring_write(&s->tx,pcm,n);
    for(unsigned k=0;k<accepted;++k)s->tx_ring_time[(write+k)%WIDAC_FRAME_RING_CAPACITY]=timestamps[k];
    s->m.tx_written+=accepted;s->m.tx_ring_drop+=n-accepted;
}
static void produce_packet(simulation *s,uint64_t t){
    s->times[2]+=period(5*NS_MS,ppm(s,1,t));
    if(s->scenario==8&&!s->source_restarted&&t>=20u*1000u*NS_MS){
        s->source_restarted=true;++s->session;s->seq=0;s->source_first_frame=0;s->source_stamp=clock_us(s,1,t);
        s->m.tx_discard+=widac_frame_ring_used(&s->tx);
        widac_frame_ring_keep_latest(&s->tx,0);memset(&s->tx_asrc,0,sizeof(s->tx_asrc));
        s->m.src_fifo_discard+=source_used(s);s->source_read=s->source_write;
    }
    packet p={.generated=t,.stamp=clock_us(s,1,t)-s->source_stamp,.frame=s->source_first_frame,
        .sequence=s->seq,.session=s->session,.source_ns=NEVER};
    uint32_t before=atomic_load(&s->tx.read_frame),uf=0;bool primed=s->tx_asrc.primed;
    if(widac_frame_ring_used(&s->tx)>=PACKET&&s->tx_asrc.primed)
        p.source_ns=s->tx_ring_time[before%WIDAC_FRAME_RING_CAPACITY];
    widac_frame_ring_read_asrc(&s->tx,&s->tx_asrc,p.pcm,PACKET,720u,&uf);
    if(p.source_ns!=NEVER)
        age_record(s->m.source_packet_hist,&s->m.source_packet_count,&s->m.source_packet_sum,
            &s->m.source_packet_max,t-p.source_ns);
    s->m.tx_consumed+=(uint32_t)(atomic_load(&s->tx.read_frame)-before);
    if(primed)s->m.tx_hard_zero+=uf;else s->m.tx_prime_zero+=uf;
    uint32_t random=hash32((uint32_t)s->m.tx_packets^0xb2f813a7u);
    uint64_t delay=(2u+random%5u)*NS_MS;
    if(s->scenario==5&&s->m.tx_packets%137u==31u)delay+=13*NS_MS;
    if(s->scenario==6&&t%(20u*1000u*NS_MS)>=10u*1000u*NS_MS&&
        t%(20u*1000u*NS_MS)<10030u*NS_MS)
        delay+=10030u*NS_MS-t%(20u*1000u*NS_MS);
    bool loss=s->scenario==9&&(s->m.tx_packets%211u==53u||
        (s->m.tx_packets%1000u>=400u&&s->m.tx_packets%1000u<404u));
    p.due=t+delay;
    if(loss)++s->m.network_loss;
    else{
        heap_push(s,&p);
        if(s->scenario==9&&s->m.tx_packets%313u==127u){
            p.due+=3*NS_MS;heap_push(s,&p);++s->m.network_duplicates;
        }
    }
    ++s->m.tx_packets;++s->seq;s->source_first_frame+=PACKET;
}
static void receive_packet(simulation *s,uint64_t t){
    packet p=heap_pop(s);
    bool had=s->jitter.have_session;uint32_t old=s->jitter.session_id;
    widac_packet_view_t view={.session_id=p.session,.sequence=p.sequence,.first_frame=p.frame,
        .sender_time_us=p.stamp,.frames=PACKET,.pcm=(uint8_t *)p.pcm,.pcm_bytes=PACKET*4u};
    bool accepted=s->p->jitter==2?widac_adaptive_playout_push(&s->playout,&s->jitter,&view,clock_us(s,2,t)):
        widac_jitter_push(&s->jitter,&view);
    if(!accepted){++s->m.rx_rejected;return;}
    ++s->m.rx_accepted;s->queue_stamp[p.sequence%16u]=p.generated;s->queue_arrival[p.sequence%16u]=t;s->queue_source[p.sequence%16u]=p.source_ns;
    if(had&&old!=s->jitter.session_id){
        ++s->generation;ring_clear(s);reset_asrc(s);s->reset_pending=true;reset_mic_recovery(s);
        if(s->p->epoch_fence)
            widac_mic_service_transition(&s->mic,s->active,s->generation,true);
    }
    if(s->p->observer){
#ifdef WIDAC_INTEGRATION_PHASE_OBSERVER
        if(s->p->phase_observer)
            widac_rate_observer_update_phase(&s->observer,p.frame+PACKET,p.stamp,clock_us(s,2,t),
                s->output_frontier,s->output_event_us,s->observer_generation,s->active);
        else
#endif
            widac_rate_observer_update(&s->observer,p.frame+PACKET,p.stamp,clock_us(s,2,t),
                s->output_frontier,s->observer_generation,s->active);
    }
}
static void playout(simulation *s,uint64_t t){
    s->times[3]+=period(5*NS_MS,ppm(s,2,t));
    unsigned used=widac_frame_ring_used(&s->rx);
    unsigned budget=s->p->jitter==0?1u:s->p->jitter==1?
        widac_clock_playout_budget(s->jitter.primed,s->jitter.queued,used,s->p->target):
        widac_adaptive_playout_budget(&s->playout,&s->jitter,used,s->p->target,clock_us(s,2,t));
    int16_t pcm[PACKET*2u];widac_playout_info_t info;
    for(unsigned k=0;k<budget;++k){
        bool ready=s->p->jitter==2?
            widac_adaptive_playout_pop(&s->playout,&s->jitter,(uint8_t *)pcm,&info,clock_us(s,2,t)):
            widac_jitter_pop(&s->jitter,(uint8_t *)pcm,&info);
        if(!ready)break;
        uint64_t stamp=0,source_stamp=NEVER;
        if(info.concealed)++s->m.packet_gap;
        else{
            ++s->m.packet_original;stamp=s->queue_stamp[info.sequence%16u];
            source_stamp=s->queue_source[info.sequence%16u];
            age_record(s->m.queue_age_hist,&s->m.queue_age_count,&s->m.queue_age_sum,
                &s->m.queue_age_max,t-s->queue_arrival[info.sequence%16u]);
        }
        if(s->p->packet_recovery)
            widac_packet_recovery_apply(&s->plc,pcm,PACKET,info.concealed,s->generation);
        uint32_t write=atomic_load(&s->rx.write_frame);
        unsigned accepted=widac_frame_ring_write(&s->rx,pcm,PACKET);
        for(unsigned n=0;n<accepted;++n){
            s->ring_stamp[(write+n)%WIDAC_FRAME_RING_CAPACITY]=stamp;
            s->rx_ring_source[(write+n)%WIDAC_FRAME_RING_CAPACITY]=source_stamp;
        }
        s->m.ring_written+=accepted;s->m.ring_drop+=PACKET-accepted;
    }
    if(!s->active){
        unsigned before=widac_frame_ring_used(&s->rx);
        widac_frame_ring_keep_latest(&s->rx,s->p->target+960u);
        s->m.ring_discard+=before-widac_frame_ring_used(&s->rx);
    }
}
/* Separate, causal producer-task outage: TinyUSB consumes and endpoint
 * callbacks continue while microphone production is unavailable. The clustered
 * population spans all one-millisecond phases of the ten-millisecond producer
 * cycle; it is not a packetizer/ISR blackout. */
static uint64_t microphone_block_end(const simulation *s,uint64_t t){
    if(s->scenario!=12u&&s->scenario!=13u)return t;
    uint64_t phase=t%(20u*1000u*NS_MS);
    uint64_t starts[3]={10000u*NS_MS,(10061u+fault_phase)*NS_MS,
        (10122u+(fault_phase*7u)%10u)*NS_MS};
    unsigned count=s->scenario==12u?1u:3u;
    for(unsigned k=0;k<count;++k)
        if(phase>=starts[k]&&phase<starts[k]+25u*NS_MS)
            return t+starts[k]+25u*NS_MS-phase;
    return t;
}
static void mic_produce(simulation *s,uint64_t t,bool notified){
    uint64_t blocked=microphone_block_end(s,t);
    if(s->active&&blocked>t){
        if(s->last_task_block_end!=blocked){++s->m.mic_task_block_episodes;s->last_task_block_end=blocked;}
        if(notified)s->times[6]=blocked;else s->times[4]=blocked;
        return;
    }
    if(notified)s->times[6]=NEVER;
    else{
        s->periodic_deadline+=period(10*NS_MS,ppm(s,2,t));
        s->times[4]=s->periodic_deadline>t?s->periodic_deadline:t;
    }
    if(!s->active)return;
    if(s->p->demand&&(s->mic.pending_bytes||!can_produce(s,t)))return;
    if(mic_recovery_boosted(s,t))++s->m.mic_recovery_boosted_productions;
    widac_mic_ticket_t ticket=widac_mic_service_ticket(&s->mic);
    uint32_t before=atomic_load(&s->rx.read_frame),uf=0;
    bool primed=s->p->asrc==2?s->rx_v3.core.primed:s->rx_v1.primed;
    uint64_t packet_stamp=widac_frame_ring_used(&s->rx)?
        s->ring_stamp[before%WIDAC_FRAME_RING_CAPACITY]:0;
    uint64_t source_stamp=widac_frame_ring_used(&s->rx)?s->rx_ring_source[before%WIDAC_FRAME_RING_CAPACITY]:NEVER;
    int16_t output[BLOCK*2u];bool reset=s->reset_pending;
    if(reset){memset(output,0,sizeof(output));s->reset_pending=false;s->m.session_zero+=BLOCK;packet_stamp=0;}
    else if(s->p->asrc==0)
        widac_frame_ring_read_asrc(&s->rx,&s->rx_v1,output,BLOCK,s->p->target,&uf);
    else if(s->p->asrc==1)
        widac_frame_ring_read_asrc_v2(&s->rx,&s->rx_v1,output,BLOCK,s->p->target,&uf);
    else{
        bool disturbed=s->p->jitter==2&&!widac_adaptive_playout_healthy(&s->playout);
        widac_adaptive_asrc_set_rate(&s->rx_v3,s->observer.estimate_ppm,
            s->p->observer&&s->p->feedforward&&(s->observer.valid&&s->observer.generation==s->observer_generation),disturbed);
        widac_frame_ring_read_adaptive(&s->rx,&s->rx_v3,output,BLOCK,s->p->target,&uf);
        if((s->observer.valid&&s->observer.generation==s->observer_generation)){
            ++s->m.observer_valid_callbacks;
            if(s->p->feedforward)++s->m.applied_rate_callbacks;
        }
        if(disturbed)++s->m.integral_frozen_callbacks;
    }
    uint32_t after=atomic_load(&s->rx.read_frame);
    s->m.ring_consumed+=(uint32_t)(after-before);
    if(primed)s->m.ring_hard_zero+=uf;else s->m.ring_prime_zero+=uf;
    int32_t correction=s->p->asrc==2?s->rx_v3.core.correction_ppm:s->rx_v1.correction_ppm;
    int64_t change=(int64_t)correction-s->previous_correction;
    s->m.correction_change_sum+=(uint64_t)(change<0?-change:change);s->previous_correction=correction;
    if(correction>=1990||correction<=-1990)++s->m.correction_saturated_callbacks;
    if(s->p->feedforward&&(s->observer.valid&&s->observer.generation==s->observer_generation)&&((correction>100&&s->observer.estimate_ppm< -100)||
        (correction< -100&&s->observer.estimate_ppm>100)))++s->m.feedforward_opposed_callbacks;
    if(s->last_callback!=NEVER){
        uint64_t d=t-s->last_callback;s->m.callback_interval_sum+=d;++s->m.callback_interval_count;
        if(d>s->m.callback_interval_max)s->m.callback_interval_max=d;
    }
    s->last_callback=t;++s->m.mic_callbacks;s->m.mic_frames+=BLOCK;s->output_frontier+=BLOCK;
    s->output_event_us=clock_us(s,2,t);
    bool published=widac_mic_service_publish(&s->mic,ticket,sizeof(output),sizeof(output),s->p->demand);
    if(published){
        for(unsigned k=0;k<BLOCK;++k){
            s->pending[k][0]=output[2*k];s->pending[k][1]=output[2*k+1u];
            unsigned kind=reset?3u:k>=BLOCK-uf?(primed?2u:1u):0u;
            s->pending_tags[k]=(tag){.kind=(uint8_t)kind,.generation=s->generation,
                .packet_ns=k==0&&kind==0?packet_stamp:0,.callback_ns=k==0?t:0,
                .source_ns=k==0&&kind==0?source_stamp:NEVER};
        }
    }
    if(packet_stamp&&uf<BLOCK)
        age_record(s->m.asrc_age_hist,&s->m.asrc_age_count,&s->m.asrc_age_sum,
            &s->m.asrc_age_max,t-packet_stamp);
}
static void endpoint_service(simulation *s,uint64_t t){
    if(s->mic.active&&s->mic.pending_bytes&&(s->p->demand||USB_FIFO_FRAMES-fifo_used(s)>=BLOCK)){
        unsigned available=USB_FIFO_FRAMES-fifo_used(s);
        unsigned wanted=s->mic.pending_bytes/4u,accepted=min_u(wanted,available);
        if(s->scenario==11&&s->m.usb_events%137u==31u)accepted=min_u(accepted,96u);
        unsigned offset=s->mic.pending_offset/4u;
        for(unsigned k=0;k<accepted;++k){
            unsigned dest=(s->fifo_write+k)%USB_FIFO_FRAMES;
            s->fifo[dest][0]=s->pending[offset+k][0];s->fifo[dest][1]=s->pending[offset+k][1];
            s->fifo_tags[dest]=s->pending_tags[offset+k];
        }
        s->fifo_write+=accepted;s->m.fifo_queued+=accepted;
        if(!s->p->demand)s->m.partial_suffix_discard_frames+=wanted-accepted;
        widac_mic_service_written(&s->mic,accepted*4u,s->p->demand);
    }
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
    if(s->p->mic_recovery){
        bool needed=s->active&&!s->mic.pending_bytes&&
            widac_mic_service_can_produce(USB_FIFO_FRAMES*4u,fifo_used(s)*4u,BLOCK*4u,192u,true);
        widac_mic_recovery_window_note_need(&s->mic_recovery,clock_us(s,2,t),needed);
    }
#endif
    request_mic(s,t);
}
static void host_usb(simulation *s,uint64_t t){
    s->times[5]+=period(NS_MS,ppm(s,3,t));
    bool active=t>=250*NS_MS;
    if(s->scenario==8&&t>=10u*1000u*NS_MS&&t<10500u*NS_MS)active=false;
    stream_transition(s,active,t);
    if(!s->active)return;
    ++s->m.usb_events;
    unsigned n=usb_packet_frames(s);
    if(!n)++s->m.usb_no_packet_events;
    else if(n==47)++s->m.usb_47;else if(n==48)++s->m.usb_48;else ++s->m.usb_49;
    unsigned consumed=min_u(n,fifo_used(s));
    s->m.underfilled_transfer_frames+=n-consumed;
    for(unsigned k=0;k<consumed;++k){
        unsigned at=(s->fifo_read+k)%USB_FIFO_FRAMES;
        s->linear_pcm[k][0]=s->fifo[at][0];s->linear_pcm[k][1]=s->fifo[at][1];
        s->linear_tags[k]=s->fifo_tags[at];
    }
    for(unsigned k=consumed;k<n;++k)s->linear_tags[k]=(tag){.kind=5};
    for(unsigned k=0;k<n;++k){
        tag *g=&s->linear_tags[k];
        bool zero=s->linear_pcm[k][0]==0&&s->linear_pcm[k][1]==0;
        if(g->kind==5){
            if(s->first_slice_open&&t-s->capture_start<10*NS_MS)++s->m.first_slice_unknown_frames;
            continue;
        }
        if(g->generation!=s->generation&&g->kind!=4)++s->m.preceding_epoch_fifo_frames;
        if(zero)++s->m.usb_zero_pcm_frames;
        if(g->kind==4)++s->m.usb_prefill_frames;
        if(g->kind==2)++s->m.usb_ring_hard_frames;
        if(g->kind==1)++s->m.usb_prime_frames;
        if(g->kind==3)++s->m.usb_reset_frames;
        if(!zero&&s->m.first_host_audio_ns==NEVER)s->m.first_host_audio_ns=t-s->capture_start;
        if(s->first_slice_open&&t-s->capture_start<10*NS_MS){
            ++s->m.first_slice_frames;if(!zero)++s->first_slice_nonzero;
        }
        if(g->packet_ns)age_record(s->m.host_age_hist,&s->m.host_age_count,&s->m.host_age_sum,
            &s->m.host_age_max,t-g->packet_ns);
        if(g->kind==0&&g->source_ns!=NEVER)
            age_record(s->m.source_host_hist,&s->m.source_host_count,&s->m.source_host_sum,
                &s->m.source_host_max,t-g->source_ns);
        if(g->callback_ns)age_record(s->m.usb_age_hist,&s->m.usb_age_count,&s->m.usb_age_sum,
            &s->m.usb_age_max,t-g->callback_ns);
    }
    s->fifo_read+=consumed;s->m.fifo_consumed+=consumed;s->m.usb_frames+=n;
    if(s->first_slice_open&&t-s->capture_start>=10*NS_MS){
        ++s->m.first_slice_count;if(!s->first_slice_nonzero)++s->m.first_slice_silent;
        s->first_slice_open=false;
    }
    /* Deliberately stall only the endpoint task handoff, not the SOF clock.
     * A no-packet event is abstract endpoint starvation, not a WASAPI finding. */
    bool stall=s->scenario==7&&t%(20u*1000u*NS_MS)>=10u*1000u*NS_MS&&
        t%(20u*1000u*NS_MS)<10025u*NS_MS;
    if(!stall)endpoint_service(s,t);
}
static void conservation(const simulation *s){
    assert(source_used(s)<=SOURCE_FIFO_FRAMES&&fifo_used(s)<=USB_FIFO_FRAMES);
    assert(s->m.src_host_frames==s->m.src_fifo_drop+s->m.src_fifo_consumed+
        s->m.src_fifo_discard+source_used(s));
    assert(s->m.tx_written==s->m.tx_consumed+s->m.tx_discard+widac_frame_ring_used(&s->tx));
    assert(s->m.ring_written==s->m.ring_consumed+s->m.ring_discard+widac_frame_ring_used(&s->rx));
    assert(s->m.fifo_queued+s->m.prefill_inserted==
        s->m.fifo_consumed+s->m.fifo_epoch_discard+fifo_used(s));
    assert(s->mic.produced_bytes==s->mic.queued_bytes+s->mic.pending_bytes+
        s->mic.discarded_epoch_bytes+s->mic.discarded_overwrite_bytes);
    assert((uint64_t)s->mic.queued_bytes==s->m.fifo_queued*4u);
    if(s->p->jitter==2){
        assert(s->jitter.accepted_packets==s->playout.metrics.delivered_original_packets+s->jitter.queued+
            s->playout.metrics.discarded_session_packets+s->playout.metrics.discarded_resync_packets+
            s->playout.metrics.discarded_lifecycle_packets);
        assert(s->jitter.missing_packets==s->playout.metrics.generated_gap_packets+
            s->playout.metrics.inferred_resync_missing_packets);
    }
}
static void observe(simulation *s,uint64_t t,unsigned event){
    unsigned q=s->jitter.queued,ring=widac_frame_ring_used(&s->rx),fifo=fifo_used(s),source=source_used(s);
    if(q>s->m.max_queue)s->m.max_queue=q;
    if(ring>s->m.max_ring)s->m.max_ring=ring;
    if(fifo>s->m.max_fifo)s->m.max_fifo=fifo;
    if(source>s->m.max_source)s->m.max_source=source;
    if(event==5&&s->active){
        ++s->m.q_hist[q];++s->m.ring_hist[ring/64u];++s->m.fifo_hist[fifo/32u];
        ++s->m.source_hist[source/64u];
        if(s->trace&&(s->last_trace==NEVER||t-s->last_trace>=100*NS_MS)){
            int32_t correction=s->p->asrc==2?s->rx_v3.core.correction_ppm:s->rx_v1.correction_ppm;
            fprintf(s->trace,"%.3f,%u,%u,%u,%u,%u,%d,%d,%u,%"PRIu64",%"PRIu64",%"PRIu64"\n",
                (double)t/NS_MS,q,ring,fifo,source,s->playout.reserve_packets,correction,
                s->observer.estimate_ppm,(s->observer.valid&&s->observer.generation==s->observer_generation)?1u:0u,s->m.ring_hard_zero,
                s->m.usb_no_packet_events,s->m.packet_gap);
            s->last_trace=t;
        }
    }
    conservation(s);
}
static void run(unsigned seconds,unsigned mode,unsigned scenario){
    simulation s={0};profile p=profiles[mode];if(target_override)p.target=target_override;
    s.p=&p;s.scenario=scenario;s.end=(uint64_t)seconds*1000u*NS_MS;
    s.times[0]=0;s.times[1]=NS_MS/2;s.times[2]=2*NS_MS;s.times[3]=3*NS_MS;
    s.times[4]=NEVER;s.times[5]=0;s.times[6]=NEVER;
    s.session=1;s.generation=1;s.observer_generation=1;
    s.last_callback=NEVER;s.last_trace=NEVER;s.m.first_host_audio_ns=NEVER;
    widac_frame_ring_init(&s.tx);widac_frame_ring_init(&s.rx);widac_jitter_init(&s.jitter);
#ifdef WIDAC_INTEGRATION_OBSERVER_CANDIDATES
    widac_rate_observer_init_profile(&s.observer,(widac_rate_observer_profile_t)p.observer_profile);
#else
    widac_rate_observer_init(&s.observer);
#endif
    widac_packet_recovery_init(&s.plc);
    widac_adaptive_asrc_init(&s.rx_v3,(widac_resampler_kind_t)p.kernel,false);
#ifdef WIDAC_INTEGRATION_V2_CONTROL
    widac_adaptive_asrc_set_v2_control(&s.rx_v3,p.v2_control);
#endif
#ifdef WIDAC_INTEGRATION_OBSERVER_CANDIDATES
    widac_adaptive_asrc_set_phase_servo(&s.rx_v3,p.gentle);
#endif
    widac_adaptive_playout_config_t cfg=widac_adaptive_playout_defaults(true,p.reserve);
#ifdef WIDAC_INTEGRATION_RESERVE_GUARD
    cfg.reserve_guard=p.reserve_guard;
#endif
    assert(widac_adaptive_playout_init(&s.playout,&cfg));
    if(trace_directory){
        char path[1024];
        int n=snprintf(path,sizeof(path),"%s/integration-m%u-s%u-t%u-%us.csv",
            trace_directory,mode,scenario,p.target,seconds);
        if(n<0||(size_t)n>=sizeof(path)){fputs("trace path too long\n",stderr);exit(2);}
        s.trace=fopen(path,"w");if(!s.trace){perror("trace");exit(2);}
        fputs("time_ms,queue_packets,ring_frames,usb_fifo_frames,source_fifo_frames,requested_reserve,asrc_ppm,observer_ppm,observer_valid,ring_hard_zero,usb_no_packet,gap_packets\n",s.trace);
    }
    while(true){
        uint64_t t=NEVER;unsigned event=0;
        for(unsigned k=0;k<7;++k)if(s.times[k]<t){t=s.times[k];event=k;}
        if(s.heap_size&&s.heap[0].due<t){t=s.heap[0].due;event=7;}
        if(t>=s.end)break;
        switch(event){
        case 0:source_host(&s,t);break;
        case 1:source_service(&s,t);break;
        case 2:produce_packet(&s,t);break;
        case 3:playout(&s,t);break;
        case 4:mic_produce(&s,t,false);break;
        case 5:host_usb(&s,t);break;
        case 6:mic_produce(&s,t,true);break;
        default:receive_packet(&s,t);break;
        }
        observe(&s,t,event);
    }
    if(s.active)s.m.active_ns+=s.end-s.active_start;
    if(s.trace&&fclose(s.trace)){perror("trace close");exit(2);}
    metrics *m=&s.m;
    double flow_ppm=m->usb_events?((double)m->usb_frames/(48.0*m->usb_events)-1.0)*1000000.0:0;
    printf("{\"profile\":\"%s\",\"scenario\":\"%s\",\"seconds\":%u,\"target_frames\":%u,"
        "\"usb_policy\":\"%s\",\"usb_flow_model\":\"%s\",\"source_host_drop_frames\":%"PRIu64","
        "\"source_asrc_priming_zero_frames\":%"PRIu64",\"source_asrc_hard_zero_frames\":%"PRIu64","
        "\"source_ring_drop_frames\":%"PRIu64",\"network_injected_loss_packets\":%"PRIu64","
        "\"accepted_packets\":%"PRIu64",\"rejected_packets\":%"PRIu64","
        "\"generated_gap_packets\":%"PRIu64",\"inferred_resync_missing_packets\":%"PRIu64","
        "\"received_discarded_packets\":%"PRIu64",\"ring_hard_zero_frames\":%"PRIu64","
        "\"ring_priming_zero_frames\":%"PRIu64",\"session_reset_zero_frames\":%"PRIu64","
        "\"ring_drop_frames\":%"PRIu64",\"ring_remaining_frames\":%u,"
        "\"mic_callbacks\":%"PRIu64",\"mic_frames\":%"PRIu64",\"usb_frame_rate_offset_ppm\":%.3f,"
        "\"usb_no_packet_events\":%"PRIu64",\"usb_47_packets\":%"PRIu64","
        "\"usb_48_packets\":%"PRIu64",\"usb_49_packets\":%"PRIu64","
        "\"usb_prefill_frames_delivered\":%"PRIu64",\"usb_ring_hard_frames_delivered\":%"PRIu64","
        "\"usb_prime_frames_delivered\":%"PRIu64",\"usb_reset_frames_delivered\":%"PRIu64","
        "\"pending_overwrite_frames\":%u,\"pending_epoch_discard_frames\":%u,"
        "\"partial_writes\":%u,\"mic_callback_rejected_frames\":%u,"
        "\"packet_plc_unavailable_frames\":%"PRIu64",\"packet_plc_concealed_frames\":%"PRIu64","
        "\"packet_plc_hard_zero_frames\":%"PRIu64",\"packet_plc_modified_frames\":%"PRIu64","
        "\"observer_valid_callbacks\":%"PRIu64",\"observer_estimate_ppm_final\":%d,"
        "\"integral_frozen_callbacks\":%"PRIu64",\"correction_saturated_callbacks\":%"PRIu64","
        "\"feedforward_opposed_callbacks\":%"PRIu64",\"mean_correction_change_ppm\":%.4f,"
        "\"callback_interval_mean_ms\":%.5f,\"callback_interval_max_ms\":%.3f,"
        "\"starts\":%"PRIu64",\"first_10ms_slices\":%"PRIu64",\"first_10ms_silent_slices\":%"PRIu64","
        "\"first_host_nonzero_ms\":%.3f,\"max_queue_packets\":%u,\"max_ring_frames\":%u,"
        "\"max_usb_fifo_frames\":%u,\"queue_residence_p50_ms_lower\":%.0f,"
        "\"queue_residence_p99_ms_lower\":%.0f,\"queue_residence_max_ms\":%.3f,"
        "\"packet_to_asrc_p50_ms_lower\":%.0f,\"packet_to_asrc_p99_ms_lower\":%.0f,"
        "\"packet_to_asrc_max_ms\":%.3f,\"packet_to_host_p50_ms_lower\":%.0f,"
        "\"packet_to_host_p99_ms_lower\":%.0f,\"packet_to_host_max_ms\":%.3f,"
        "\"callback_to_host_p50_ms_lower\":%.0f,\"callback_to_host_p99_ms_lower\":%.0f,"
        "\"callback_to_host_max_ms\":%.3f,\"target_increases\":%u,\"target_decreases\":%u,"
        "\"queue_histogram\":[",
        p.name,scenario_names[scenario],seconds,p.target,p.demand?(p.centered?"centered-demand":"capacity-demand"):"periodic",
        fixed48?"fixed48-counterfactual":"pinned-TinyUSB-47-48-49",
        m->src_fifo_drop,m->tx_prime_zero,m->tx_hard_zero,m->tx_ring_drop,m->network_loss,
        m->rx_accepted,m->rx_rejected,m->packet_gap,s.playout.metrics.inferred_resync_missing_packets,
        s.playout.metrics.discarded_session_packets+s.playout.metrics.discarded_resync_packets+
            s.playout.metrics.discarded_lifecycle_packets,
        m->ring_hard_zero,m->ring_prime_zero,m->session_zero,m->ring_drop,widac_frame_ring_used(&s.rx),
        m->mic_callbacks,m->mic_frames,flow_ppm,m->usb_no_packet_events,m->usb_47,m->usb_48,m->usb_49,
        m->usb_prefill_frames,m->usb_ring_hard_frames,m->usb_prime_frames,m->usb_reset_frames,
        (unsigned)(s.mic.discarded_overwrite_bytes/4u-m->partial_suffix_discard_frames),s.mic.discarded_epoch_bytes/4u,s.mic.partial_writes,
        s.mic.rejected_callback_bytes/4u,s.plc.unavailable_frames,s.plc.concealed_frames,
        s.plc.hard_zero_frames,s.plc.recovery_modified_frames,
        m->observer_valid_callbacks,s.observer.estimate_ppm,m->integral_frozen_callbacks,
        m->correction_saturated_callbacks,m->feedforward_opposed_callbacks,
        m->mic_callbacks?(double)m->correction_change_sum/m->mic_callbacks:0,
        m->callback_interval_count?(double)m->callback_interval_sum/m->callback_interval_count/NS_MS:0,
        (double)m->callback_interval_max/NS_MS,m->starts,m->first_slice_count,m->first_slice_silent,
        m->first_host_audio_ns==NEVER?-1:(double)m->first_host_audio_ns/NS_MS,m->max_queue,m->max_ring,m->max_fifo,
        pct(m->queue_age_hist,HIST,m->queue_age_count,50),pct(m->queue_age_hist,HIST,m->queue_age_count,99),
        (double)m->queue_age_max/NS_MS,pct(m->asrc_age_hist,HIST,m->asrc_age_count,50),
        pct(m->asrc_age_hist,HIST,m->asrc_age_count,99),(double)m->asrc_age_max/NS_MS,
        pct(m->host_age_hist,HIST,m->host_age_count,50),pct(m->host_age_hist,HIST,m->host_age_count,99),
        (double)m->host_age_max/NS_MS,pct(m->usb_age_hist,HIST,m->usb_age_count,50),
        pct(m->usb_age_hist,HIST,m->usb_age_count,99),(double)m->usb_age_max/NS_MS,
        s.playout.metrics.target_increases,s.playout.metrics.target_decreases);
    for(unsigned k=0;k<17;++k)printf("%s%"PRIu64,k?",":"",m->q_hist[k]);
    printf("],\"linear_underfilled_transfer_frames\":%"PRIu64","
        "\"preceding_epoch_fifo_frames\":%"PRIu64",\"first_slice_unknown_frames\":%"PRIu64","
        "\"partial_suffix_discard_frames\":%"PRIu64",\"ring_histogram_64frames\":[",
        m->underfilled_transfer_frames,m->preceding_epoch_fifo_frames,m->first_slice_unknown_frames,
        m->partial_suffix_discard_frames);
    for(unsigned k=0;k<65;++k)printf("%s%"PRIu64,k?",":"",m->ring_hist[k]);
    printf("],\"usb_fifo_histogram_32frames\":[");
    for(unsigned k=0;k<35;++k)printf("%s%"PRIu64,k?",":"",m->fifo_hist[k]);
    printf("],\"source_usb_to_packet_p50_ms_lower\":%.0f,\"source_usb_to_packet_p99_ms_lower\":%.0f,"
        "\"source_usb_to_packet_max_ms\":%.3f,\"source_usb_to_host_p50_ms_lower\":%.0f,"
        "\"source_usb_to_host_p99_ms_lower\":%.0f,\"source_usb_to_host_max_ms\":%.3f",
        pct(m->source_packet_hist,HIST,m->source_packet_count,50),pct(m->source_packet_hist,HIST,m->source_packet_count,99),
        (double)m->source_packet_max/NS_MS,pct(m->source_host_hist,HIST,m->source_host_count,50),
        pct(m->source_host_hist,HIST,m->source_host_count,99),(double)m->source_host_max/NS_MS);
    printf(",\"source_epoch_fence\":%s,\"reserve_guard\":%s,\"phase_observer\":%s",
        p.epoch_fence?"true":"false",p.reserve_guard?"true":"false",p.phase_observer?"true":"false");
#ifdef WIDAC_INTEGRATION_PHASE_OBSERVER
    printf(",\"phase_projected_observations\":%u,\"phase_invalid_intervals\":%u,\"phase_monotonic_clamps\":%u",
        s.observer.phase_projected_observations,s.observer.phase_invalid_intervals,s.observer.phase_monotonic_clamps);
#endif
    printf(",\"microphone_task_block_episodes\":%"PRIu64",\"mic_recovery_boosted_productions\":%"PRIu64","
        "\"fault_phase\":%u,\"mic_recovery_activations\":%u",
        m->mic_task_block_episodes,m->mic_recovery_boosted_productions,fault_phase,
#ifdef WIDAC_INTEGRATION_MIC_RECOVERY
        s.mic_recovery.activations
#else
        0u
#endif
    );
    printf(",\"v2_control\":%s,\"feedforward_enabled\":%s,\"applied_rate_callbacks\":%"PRIu64","
        "\"ownership_conservation\":\"PASS\",\"physical\":\"NOT RUN\"}\n",
        p.v2_control?"true":"false",p.observer&&p.feedforward?"true":"false",m->applied_rate_callbacks);
}
static void policy_tests(void){
    simulation x={0};
    x.fifo_write=1078;x.blackout=0;
    unsigned sum=0;
    for(unsigned k=0;k<11;++k)sum+=usb_packet_frames(&x);
    assert(sum==529u);
    x.fifo_write=47;x.fifo_read=0;x.blackout=1;
    assert(usb_packet_frames(&x)==48u); /* requested exceeds available by one */
    x.fifo_write=0;x.blackout=4;
    assert(usb_packet_frames(&x)==0u&&x.blackout==4u);
    assert(widac_mic_service_can_produce(4312,1292,1920,192,true));
    assert(!widac_mic_service_can_produce(4312,1296,1920,192,true));
    assert(widac_mic_service_can_produce(4312,2392,1920,192,false));
    assert(!widac_mic_service_can_produce(4312,2396,1920,192,false));
}
int main(int argc,char **argv){
    if(argc>1&&strcmp(argv[1],"--profiles")==0){
        putchar('[');
        for(unsigned k=0;k<PROFILES;++k)printf("%s\"%s\"",k?",":"",profiles[k].name);
        puts("]");return 0;
    }
    if(argc>1&&strcmp(argv[1],"--policy-test")==0){
        policy_tests();
        printf("{\"status\":\"PASS\",\"pinned_fifo_bytes\":4312,\"preserved_prefill_frames\":539,"
            "\"centered_threshold_bytes\":1292,\"high_fifo_11_packets_frames\":529,"
            "\"underfilled_request_boundary_frames\":1,\"profiles\":%u,\"simulation_bytes\":%zu}\n",
            PROFILES,sizeof(simulation));
        return 0;
    }
    policy_tests();
    unsigned seconds=argc>1?(unsigned)strtoul(argv[1],NULL,10):60;
    int selected=argc>2?atoi(argv[2]):-1,scenario=argc>3?atoi(argv[3]):-1;
    trace_directory=argc>4&&argv[4][0]?argv[4]:NULL;
    target_override=argc>5?(unsigned)strtoul(argv[5],NULL,10):0;
    fixed48=argc>6&&atoi(argv[6])!=0;
    fault_phase=argc>7?(unsigned)strtoul(argv[7],NULL,10):0u;
    if(seconds<30||seconds>21600||selected>=(int)PROFILES||scenario>=(int)SCENARIOS||
        (target_override&&(target_override<480||target_override>2400))||fault_phase>9u)return 2;
    for(unsigned k=0;k<48000;++k)tone[k]=(int16_t)(12000*sin(6.283185307179586*997*k/48000));
    for(unsigned m=0;m<PROFILES;++m)if(selected<0||m==(unsigned)selected)
        for(unsigned q=0;q<SCENARIOS;++q)if(scenario<0||q==(unsigned)scenario)run(seconds,m,q);
    return 0;
}
