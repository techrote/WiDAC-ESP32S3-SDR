/* Deterministic actual-core transport comparison. No USB FIFO or host capture:
 * ages end at ASRC pre-read, not Windows. Identical packet-indexed disturbances
 * are replayed for all modes. No bit-exact packet-loss oracle through ASRC. */
#include "widac_adaptive_playout.h"
#include "widac_clock_candidate.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NEVER UINT64_MAX
#define NS_US UINT64_C(1000)
#define NS_MS UINT64_C(1000000)
#define PENDING 64u
#define HIST 512u
#define SCENARIOS 10u
#define MODES 14u
typedef struct {
    uint64_t due,generated,stamp,frame;
    uint32_t seq,session;
} delivery;
typedef struct {
    uint64_t packets,injected_loss,injected_duplicates,accepted,rejected;
    uint64_t original,concealed,missing_resync,discard_packets,ring_written,ring_consumed;
    uint64_t ring_drop,ring_discard,hard_zero,prime_zero,lifecycle_zero;
    uint64_t rendered,service_calls,consumed_calls,starts,restarts;
    uint64_t q_hist[17],ring_hist[65],residence_hist[HIST],age_hist[HIST],target_hist[17];
    uint64_t residence_count,residence_sum,age_count,age_sum;
    uint64_t recovery_ns,recovery_events,recovery_max;
    uint32_t max_q,max_ring,max_target,residence_max,age_max;
} stats;
static const char *scenarios[SCENARIOS]={
    "nominal","tx_plus200_rx_minus200","tx_minus200_rx_plus200","variable_drift",
    "network_jitter","loss_duplicate_reorder","source_15ms_stall","playout_25ms_stall",
    "source_and_receiver_restart","correlated_80ms_network_stall"};
static const char *modes[MODES]={
    "legacy","clock_v2","fixed_5ms","fixed_10ms","fixed_20ms","fixed_40ms",
    "adaptive_5_to40ms","adaptive_10_to40ms",
    "guarded_fixed_5ms","guarded_fixed_10ms","guarded_fixed_20ms","guarded_fixed_40ms",
    "guarded_adaptive_5_to40ms","guarded_adaptive_10_to40ms"};
static unsigned reserves[MODES]={0,0,5,10,20,40,5,10,5,10,20,40,5,10};
static const char *trace_directory;
static int16_t tones[48000];
static uint32_t hash32(uint32_t x){
    x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;
}
static uint64_t interval(uint64_t ns,int ppm){return ns*1000000u/(uint64_t)(1000000+ppm);}
static uint64_t min64(uint64_t a,uint64_t b){return a<b?a:b;}
static int source_ppm(unsigned scenario,uint64_t t){
    if(scenario==1)return 200;
    if(scenario==2)return -200;
    if(scenario==3)return (int)(100+850*sin((double)t/NS_MS*6.283185307179586/120000.0));
    return 0;
}
static int receiver_ppm(unsigned scenario,uint64_t t){
    if(scenario==1)return -200;
    if(scenario==2)return 200;
    if(scenario==3)return (int)(-250+350*sin((double)t/NS_MS*6.283185307179586/87000.0+0.7));
    return 0;
}
static unsigned bucket(uint64_t ns){
    uint64_t b=ns/NS_MS;return b>=HIST?HIST-1u:(unsigned)b;
}
static double percentile(const uint64_t *h,unsigned size,uint64_t n,unsigned pct){
    if(!n)return -1.0;
    uint64_t rank=(n*pct+99u)/100u,seen=0;
    for(unsigned k=0;k<size;++k){seen+=h[k];if(seen>=rank)return (double)k;}
    return -1.0;
}
static void make_pcm(int16_t *pcm,uint64_t frame){
    for(unsigned k=0;k<240;++k){
        pcm[2*k]=tones[(frame+k)%48000];
        pcm[2*k+1]=tones[(frame+k+731)%48000];
    }
}
static void conservation(const stats *s,const widac_adaptive_playout_t *a,
                          const widac_jitter_t *j,const widac_frame_ring_t *r,unsigned mode){
    assert(s->ring_written==s->ring_consumed+s->ring_discard+widac_frame_ring_used(r));
    assert(j->queued<=16&&widac_frame_ring_used(r)<=4096);
    if(mode>=2){
        assert(j->accepted_packets==a->metrics.delivered_original_packets+j->queued+
            a->metrics.discarded_session_packets+a->metrics.discarded_resync_packets+
            a->metrics.discarded_lifecycle_packets);
        assert(j->missing_packets==a->metrics.generated_gap_packets+a->metrics.inferred_resync_missing_packets);
    }
}
static void enqueue(delivery *pending,delivery p){
    unsigned k=0;
    while(k<PENDING&&pending[k].due!=NEVER)++k;
    assert(k<PENDING);pending[k]=p;
}
static void run(unsigned seconds,unsigned mode,unsigned scenario){
    FILE *trace=NULL;uint64_t last_trace=NEVER;
    if(trace_directory){
        char name[1024];
        int n=snprintf(name,sizeof(name),"%s/transport-m%u-s%u-%us.csv",trace_directory,mode,scenario,seconds);
        if(n<0||(size_t)n>=sizeof(name)){fputs("trace path too long\n",stderr);exit(2);}
        trace=fopen(name,"w");if(!trace){perror("trace fopen");exit(2);}
        fputs("time_ms,queue_packets,ring_frames,reserve_packets,state,asrc_ppm,hard_zero_frames,gap_packets,session\n",trace);
    }
    widac_jitter_t j;widac_jitter_init(&j);
    widac_frame_ring_t r;widac_frame_ring_init(&r);
    widac_asrc_t asrc={0};widac_adaptive_playout_t a;
    widac_adaptive_playout_config_t cfg=widac_adaptive_playout_defaults(mode==6u||mode==7u||mode>=12u,reserves[mode]);
    cfg.reserve_guard=mode>=8u;
    assert(widac_adaptive_playout_init(&a,&cfg));
    delivery pending[PENDING];
    for(unsigned k=0;k<PENDING;++k)pending[k].due=NEVER;
    uint64_t q_stamp[16]={0},q_arrival[16]={0},ring_stamp[4096]={0};
    stats s={0};
    uint32_t seq=0,session=1,generation=0,ring_epoch=0;
    uint64_t source_frame=0,source_stamp=0,packet_index=0;
    uint64_t next_source=2*NS_MS,next_service=3*NS_MS,next_audio=7*NS_MS;
    uint64_t end=(uint64_t)seconds*1000u*NS_MS;
    unsigned target=mode?1200u:960u;
    bool audio_active=false,receiver_restarted=false,reset_pending=false;
    uint64_t first_original=NEVER,first_audio=NEVER,first_nonzero=NEVER,recovery_start=NEVER;
    int16_t pcm[480],out[960];widac_playout_info_t info;
    while(true){
        uint64_t t=min64(next_source,min64(next_service,next_audio));
        unsigned event=t==next_source?0:t==next_service?1:2;
        for(unsigned k=0;k<PENDING;++k)if(pending[k].due<t){t=pending[k].due;event=3+k;}
        if(t>=end)break;
        if(event==0){
            uint32_t seed=hash32((uint32_t)packet_index^0x42e38a17u);
            uint64_t period=interval(5*NS_MS,source_ppm(scenario,t));
            uint64_t stamp_period=5000;
            if(scenario==6&&packet_index&&packet_index%400u==0){period+=15*NS_MS;stamp_period+=15000;}
            next_source+=period;
            if(scenario==8&&session==1&&t>=20u*1000u*NS_MS){
                session=2;seq=0;source_frame=0;source_stamp=1000;
                delivery late={.due=t+100*NS_MS,.generated=t-5*NS_MS,.stamp=19995000,
                    .frame=3999u*240u,.seq=3999,.session=1};
                enqueue(pending,late);
            }
            uint64_t delay=(2u+seed%5u)*NS_MS;
            if(scenario==4)delay=(2u+seed%19u)*NS_MS;
            if(scenario==5&&seed%17u==0)delay+=17*NS_MS;
            if(scenario==9&&t%(30u*1000u*NS_MS)>=12u*1000u*NS_MS&&
                t%(30u*1000u*NS_MS)<12080u*NS_MS)
                delay+=12080u*NS_MS-t%(30u*1000u*NS_MS);
            bool lost=scenario==5&&packet_index%211u==53u;
            if(lost)++s.injected_loss;
            else{
                delivery p={.due=t+delay,.generated=t,.stamp=source_stamp,.frame=source_frame,
                    .seq=seq,.session=session};
                enqueue(pending,p);
                if(scenario==5&&packet_index%313u==127u){
                    p.due+=3*NS_MS;enqueue(pending,p);++s.injected_duplicates;
                }
            }
            source_stamp+=stamp_period;
            ++s.packets;++seq;source_frame+=240;++packet_index;
        }else if(event==1){
            next_service+=interval(5*NS_MS,receiver_ppm(scenario,t));
            if(scenario==7&&t%(3u*1000u*NS_MS)>=1000u*NS_MS&&
                t%(3u*1000u*NS_MS)<1025u*NS_MS)continue;
            ++s.service_calls;
            unsigned used=widac_frame_ring_used(&r);
            unsigned budget=mode==0?1u:mode==1?
                widac_clock_playout_budget(j.primed,j.queued,used,target):
                widac_adaptive_playout_budget(&a,&j,used,target,t/NS_US);
            assert(budget<=2);
            for(unsigned b=0;b<budget;++b){
                bool ready=mode<2?widac_jitter_pop(&j,(uint8_t*)pcm,&info):
                    widac_adaptive_playout_pop(&a,&j,(uint8_t*)pcm,&info,t/NS_US);
                if(!ready)break;
                uint64_t stamp=0;
                if(info.concealed){
                    ++s.concealed;if(recovery_start==NEVER)recovery_start=t;
                }else{
                    ++s.original;if(first_original==NEVER)first_original=t;
                    stamp=q_stamp[info.sequence%16u];
                    uint64_t age=t-q_arrival[info.sequence%16u];
                    ++s.residence_hist[bucket(age)];++s.residence_count;s.residence_sum+=age/NS_US;
                    if(age/NS_US>s.residence_max)s.residence_max=(uint32_t)(age/NS_US);
                }
                uint32_t write=atomic_load(&r.write_frame);
                unsigned written=widac_frame_ring_write(&r,pcm,240);
                for(unsigned n=0;n<written;++n)ring_stamp[(write+n)%4096u]=stamp;
                s.ring_written+=written;s.ring_drop+=240u-written;
            }
            if(!audio_active){
                unsigned before=widac_frame_ring_used(&r);
                widac_frame_ring_keep_latest(&r,target+960u);
                s.ring_discard+=before-widac_frame_ring_used(&r);
            }
        }else if(event==2){
            next_audio+=interval(10*NS_MS,receiver_ppm(scenario,t));
            bool next=t>=250*NS_MS;
            if(scenario==8&&t>=10u*1000u*NS_MS&&t<12u*1000u*NS_MS)next=false;
            if(next&&!audio_active){
                ++s.starts;audio_active=true;
                unsigned before=widac_frame_ring_used(&r);
                widac_frame_ring_keep_latest(&r,target);
                s.ring_discard+=before-widac_frame_ring_used(&r);memset(&asrc,0,sizeof(asrc));
                if(first_audio==NEVER)first_audio=t;
            }else if(!next)audio_active=false;
            if(scenario==8&&!receiver_restarted&&t>=30u*1000u*NS_MS){
                s.ring_discard+=widac_frame_ring_used(&r);widac_frame_ring_keep_latest(&r,0);
                if(mode>=2)widac_adaptive_playout_reset(&a,&j,t/NS_US);
                else widac_jitter_init(&j);
                memset(&asrc,0,sizeof(asrc));receiver_restarted=true;++s.restarts;
                recovery_start=t;
            }
            if(audio_active){
                ++s.consumed_calls;
                uint32_t before=atomic_load(&r.read_frame);
                bool primed=asrc.primed;uint32_t uf=0;
                uint64_t stamp=widac_frame_ring_used(&r)?ring_stamp[before%4096u]:0;
                if(reset_pending){
                    memset(out,0,sizeof(out));reset_pending=false;
                    s.lifecycle_zero+=480;stamp=0;
                }else{
                    if(mode)widac_frame_ring_read_asrc_v2(&r,&asrc,out,480,target,&uf);
                    else widac_frame_ring_read_asrc(&r,&asrc,out,480,target,&uf);
                    if(primed)s.hard_zero+=uf;
                    else s.prime_zero+=uf;
                }
                uint32_t after=atomic_load(&r.read_frame);
                s.ring_consumed+=(uint32_t)(after-before);s.rendered+=480;
                if(uf&&recovery_start==NEVER)recovery_start=t;
                if(stamp&&uf<480){
                    uint64_t age=t-stamp;
                    ++s.age_hist[bucket(age)];++s.age_count;s.age_sum+=age/NS_US;
                    if(age/NS_US>s.age_max)s.age_max=(uint32_t)(age/NS_US);
                    if(first_nonzero==NEVER)first_nonzero=t;
                }
                if(recovery_start!=NEVER&&!uf&&(mode<2||widac_adaptive_playout_healthy(&a))){
                    uint64_t d=t-recovery_start;s.recovery_ns+=d;++s.recovery_events;
                    if(d>s.recovery_max)s.recovery_max=d;
                    recovery_start=NEVER;
                }
            }
        }else{
            delivery *p=&pending[event-3];make_pcm(pcm,p->frame);
            uint32_t old_session=j.session_id;bool had=j.have_session;
            widac_packet_view_t view={.session_id=p->session,.sequence=p->seq,.first_frame=p->frame,
                .sender_time_us=p->stamp,.frames=240,.pcm=(uint8_t*)pcm,.pcm_bytes=960};
            bool accepted=mode<2?widac_jitter_push(&j,&view):
                widac_adaptive_playout_push(&a,&j,&view,t/NS_US);
            if(accepted){++s.accepted;q_stamp[p->seq%16u]=p->generated;q_arrival[p->seq%16u]=t;}
            else ++s.rejected;
            if(accepted&&had&&old_session!=j.session_id){
                ++generation;unsigned before=widac_frame_ring_used(&r);
                widac_clock_ring_epoch(&r,&ring_epoch,generation);
                s.ring_discard+=before-widac_frame_ring_used(&r);
                memset(&asrc,0,sizeof(asrc));reset_pending=true;recovery_start=t;
            }
            p->due=NEVER;
        }
        unsigned used=widac_frame_ring_used(&r);
        if(j.queued>s.max_q)s.max_q=j.queued;
        if(used>s.max_ring)s.max_ring=used;
        if(mode>=2&&a.reserve_packets>s.max_target)s.max_target=a.reserve_packets;
        if(event==2){
            ++s.q_hist[j.queued];++s.ring_hist[used/64u];
            ++s.target_hist[mode>=2?a.reserve_packets:0u];
        }
        conservation(&s,&a,&j,&r,mode);
        if(trace&&event==2&&(last_trace==NEVER||t-last_trace>=100*NS_MS)){
            fprintf(trace,"%.3f,%u,%u,%u,%u,%d,%"PRIu64",%"PRIu64",%u\n",
                (double)t/NS_MS,j.queued,used,mode>=2?a.reserve_packets:0u,
                mode>=2?(unsigned)a.state:0u,asrc.correction_ppm,s.hard_zero,s.concealed,j.session_id);
            last_trace=t;
        }
    }
    if(trace&&fclose(trace)){perror("trace fclose");exit(2);}
    s.discard_packets=mode>=2?a.metrics.discarded_session_packets+a.metrics.discarded_resync_packets+
        a.metrics.discarded_lifecycle_packets:0;
    s.missing_resync=mode>=2?a.metrics.inferred_resync_missing_packets:0;
    printf("{\"mode\":\"%s\",\"scenario\":\"%s\",\"seconds\":%u,"
        "\"packets\":%"PRIu64",\"injected_loss\":%"PRIu64",\"injected_duplicates\":%"PRIu64","
        "\"accepted\":%"PRIu64",\"rejected\":%"PRIu64",\"delivered_original_packets\":%"PRIu64","
        "\"generated_gap_packets\":%"PRIu64",\"resync_missing_packets\":%"PRIu64","
        "\"discarded_received_packets\":%"PRIu64",\"ring_drop_frames\":%"PRIu64","
        "\"hard_zero_frames\":%"PRIu64",\"priming_zero_frames\":%"PRIu64","
        "\"session_reset_silence_frames\":%"PRIu64",\"rendered_frames\":%"PRIu64","
        "\"ring_written\":%"PRIu64",\"ring_consumed\":%"PRIu64",\"ring_discarded\":%"PRIu64","
        "\"ring_remaining\":%u,\"max_queue_packets\":%u,\"max_ring_frames\":%u,\"max_reserve_packets\":%u,"
        "\"residence_mean_ms\":%.4f,\"residence_p50_ms_lower_bound\":%.0f,"
        "\"residence_p99_ms_lower_bound\":%.0f,\"residence_max_ms\":%.3f,"
        "\"packet_to_asrc_age_mean_ms\":%.4f,\"packet_to_asrc_age_p50_ms_lower_bound\":%.0f,"
        "\"packet_to_asrc_age_p99_ms_lower_bound\":%.0f,\"packet_to_asrc_age_max_ms\":%.3f,"
        "\"first_playout_ms\":%.3f,\"first_app_audio_after_start_ms\":%.3f,"
        "\"recovery_events\":%"PRIu64",\"recovery_mean_ms\":%.3f,\"recovery_max_ms\":%.3f,"
        "\"retired_session_rejects\":%"PRIu64",\"target_increases\":%u,\"target_decreases\":%u,"
        "\"controller_state\":\"%s\",\"queue_histogram\":[",
        modes[mode],scenarios[scenario],seconds,s.packets,s.injected_loss,s.injected_duplicates,
        s.accepted,s.rejected,s.original,s.concealed,s.missing_resync,s.discard_packets,
        s.ring_drop,s.hard_zero,s.prime_zero,s.lifecycle_zero,s.rendered,
        s.ring_written,s.ring_consumed,s.ring_discard,widac_frame_ring_used(&r),
        s.max_q,s.max_ring,s.max_target,
        s.residence_count?(double)s.residence_sum/s.residence_count/1000:-1,
        percentile(s.residence_hist,HIST,s.residence_count,50),
        percentile(s.residence_hist,HIST,s.residence_count,99),s.residence_max/1000.0,
        s.age_count?(double)s.age_sum/s.age_count/1000:-1,
        percentile(s.age_hist,HIST,s.age_count,50),percentile(s.age_hist,HIST,s.age_count,99),
        s.age_max/1000.0,first_original==NEVER?-1.0:(double)first_original/NS_MS,
        first_nonzero==NEVER?-1.0:(double)(first_nonzero-first_audio)/NS_MS,
        s.recovery_events,s.recovery_events?(double)s.recovery_ns/s.recovery_events/NS_MS:0,
        (double)s.recovery_max/NS_MS,a.metrics.rejected_retired_session,a.metrics.target_increases,
        a.metrics.target_decreases,widac_adaptive_playout_state_name(a.state));
    for(unsigned k=0;k<17;++k)printf("%s%"PRIu64,k?",":"",s.q_hist[k]);
    printf("],\"ring_histogram_64frames\":[");
    for(unsigned k=0;k<65;++k)printf("%s%"PRIu64,k?",":"",s.ring_hist[k]);
    printf("],\"reserve_histogram\":[");
    for(unsigned k=0;k<17;++k)printf("%s%"PRIu64,k?",":"",s.target_hist[k]);
    printf("],\"ownership_conservation\":\"PASS\","
           "\"evidence_domain\":\"host virtual clocks; no USB FIFO or physical execution\"}\n");
}
int main(int argc,char **argv){
    unsigned seconds=argc>1?(unsigned)strtoul(argv[1],NULL,10):120;
    int mode=argc>2?atoi(argv[2]):-1,scenario=argc>3?atoi(argv[3]):-1;
    trace_directory=argc>4?argv[4]:NULL;
    if(seconds<40||seconds>21600||mode>=(int)MODES||scenario>=(int)SCENARIOS)return 2;
    for(unsigned k=0;k<48000;++k)tones[k]=(int16_t)(12000*sin(6.283185307179586*997*k/48000));
    for(unsigned m=0;m<MODES;++m)if(mode<0||m==(unsigned)mode)
        for(unsigned s=0;s<SCENARIOS;++s)if(scenario<0||s==(unsigned)scenario)run(seconds,m,s);
    return 0;
}
