/* Matched event populations through real rings/controllers. No USB emulation.
 * stress=1 reproduces the archived ordered 0..3ms + 10ms/137-packet adversary.
 * Stress 3 adds a 30ms ordered delivery stall every 20s; it is not loss. */
#include "widac_adaptive_clock.h"
#include "widac_clock_candidate.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MS UINT64_C(1000000)
#define NEVER UINT64_MAX
#define QUEUE 32u
typedef struct{uint64_t arrival,first,sender_us;} event_t;
typedef struct{int source_ppm,sink_ppm;unsigned stress,variable;} case_t;
static int16_t wave[48000][2];
static uint32_t rng;
static uint32_t random32(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static uint64_t period(uint64_t base,int ppm){return base*1000000/(uint64_t)(1000000+ppm);}
static unsigned percentile(const uint64_t *h,unsigned count,uint64_t total,unsigned q){
    uint64_t n=0,goal=(total*q+99)/100;
    for(unsigned i=0;i<count;++i){n+=h[i];if(n>=goal)return i;}
    return count-1;
}
static void configure_observer(widac_rate_observer_t *o,unsigned variant){
    widac_rate_observer_init_profile(o,variant>=5?WIDAC_RATE_OBSERVER_TRACKING:
        variant==4?WIDAC_RATE_OBSERVER_STABLE_Q16:WIDAC_RATE_OBSERVER_STABLE);
}
static void run(unsigned seconds,unsigned variant,unsigned target,case_t c){
    widac_frame_ring_t r;widac_frame_ring_init(&r);
    atomic_store(&r.read_frame,UINT32_MAX-1234);atomic_store(&r.write_frame,UINT32_MAX-1234);
    widac_asrc_t legacy={0};widac_adaptive_asrc_t a;widac_adaptive_asrc_init(&a,WIDAC_RESAMPLER_LINEAR_Q32,false);
    widac_rate_observer_t o;configure_observer(&o,variant);
    widac_adaptive_asrc_set_phase_servo(&a,variant==6||variant==8);
    widac_adaptive_asrc_set_v2_control(&a,variant>=9);
    event_t queue[QUEUE];unsigned head=0,count=0;uint64_t previous_arrival=0;
    uint64_t source=0,sink=7*MS,reset=c.stress==2?15*1000*MS:NEVER,end=(uint64_t)seconds*1000*MS;
    uint64_t produced=0,accepted=0,dropped=0,consumed=0,trimmed=0,waiting=0,hard=0,output=0,valid=0;
    uint64_t output_epoch=0,output_event_us=0,callbacks=0,occupied_samples=0,occupancy[4097]={0},rate_error[4001]={0},rate_samples=0;
    uint64_t first_valid=NEVER,observer_first=NEVER,unprimed_calls=0;
    uint64_t correction_error[4001]={0},correction_samples=0;double correction_error2=0;
    uint32_t generation=1;int prev_ppm=0;unsigned max_step=0,max_pending=0;double step_sum=0,rate_error2=0;
    int16_t pcm[480],out[960];rng=UINT32_C(0xabc11742);
    while(1){
        uint64_t delivery=count?queue[head].arrival:NEVER;
        uint64_t t=source<sink?source:sink;if(delivery<t)t=delivery;if(reset<t)t=reset;if(t>=end)break;
        double time=(double)t/(1000*MS);
        int sp=c.source_ppm+(c.variable?(int)(600*sin(6.283185307179586*time/120)):0);
        int rp=c.sink_ppm+(c.variable?(int)(100*sin(6.283185307179586*time/73)):0);
        if(t==source){
            uint64_t delay=c.stress?(random32()%4)*MS:0;
            if(c.stress&&((produced/240)%137==70))delay+=10*MS;
            if(c.stress==3&&produced&&((produced/240)%4000==0))delay+=30*MS;
            uint64_t arrival=t+delay;if(arrival<previous_arrival)arrival=previous_arrival;
            assert(count<QUEUE);queue[(head+count)%QUEUE]=(event_t){arrival,produced,(produced/240)*5000};
            ++count;produced+=240;source+=period(5*MS,sp);previous_arrival=arrival;
            if(count>max_pending)max_pending=count;
        }else if(t==delivery){
            event_t e=queue[head];head=(head+1)%QUEUE;--count;
            for(unsigned i=0;i<240;++i){pcm[2*i]=wave[(e.first+i)%48000][0];pcm[2*i+1]=wave[(e.first+i)%48000][1];}
            uint32_t n=widac_frame_ring_write(&r,pcm,240);accepted+=n;dropped+=240-n;
            if(variant>=3&&variant!=9){
                if(variant>=7)
                    (void)widac_rate_observer_update_phase(&o,e.first+240,e.sender_us,t/1000,output_epoch,output_event_us,generation,true);
                else (void)widac_rate_observer_update(&o,e.first+240,e.sender_us,t/1000,output_epoch,generation,true);
                if(o.valid&&observer_first==NEVER)observer_first=t;
            }
        }else if(t==reset){
            trimmed+=widac_frame_ring_used(&r);widac_frame_ring_keep_latest(&r,0);
            memset(&legacy,0,sizeof(legacy));widac_adaptive_asrc_init(&a,WIDAC_RESAMPLER_LINEAR_Q32,false);
            configure_observer(&o,variant);widac_adaptive_asrc_set_phase_servo(&a,variant==6||variant==8);widac_adaptive_asrc_set_v2_control(&a,variant>=9);output_epoch=0;output_event_us=0;++generation;reset+=15*1000*MS;prev_ppm=0;
        }else{
            uint32_t before=widac_frame_ring_used(&r),rd=atomic_load(&r.read_frame),uf=0;
            bool was=variant<2?legacy.primed:a.core.primed;
            uint32_t n;
            if(variant==0)n=widac_frame_ring_read_asrc(&r,&legacy,out,480,target,&uf);
            else if(variant==1)n=widac_frame_ring_read_asrc_v2(&r,&legacy,out,480,target,&uf);
            else{
                widac_adaptive_asrc_set_rate(&a,o.estimate_ppm,variant>=3&&variant!=9&&o.valid,false);
                n=widac_frame_ring_read_adaptive(&r,&a,out,480,target,&uf);
            }
            assert(n+uf==480);if(was)hard+=uf;else{waiting+=uf;++unprimed_calls;}
            if(n&&first_valid==NEVER)first_valid=t;
            consumed+=(uint32_t)(atomic_load(&r.read_frame)-rd);output+=480;output_epoch+=480;output_event_us=t/1000;valid+=n;++callbacks;
            int correction=variant<2?legacy.correction_ppm:a.core.correction_ppm;
            unsigned step=(unsigned)abs(correction-prev_ppm);if(step>max_step)max_step=step;step_sum+=step;prev_ppm=correction;
            if(t>=10*1000*MS){++occupancy[before];++occupied_samples;}
            if(t>=30*1000*MS){
                int truth=(int)(((double)(1000000+sp)/(1000000+rp)-1)*1000000);
                unsigned error=(unsigned)abs(correction-truth);if(error>4000)error=4000;
                ++correction_error[error];++correction_samples;correction_error2+=(double)error*error;
            }
            if(o.valid&&t>=30*1000*MS){
                int truth=(int)(((double)(1000000+sp)/(1000000+rp)-1)*1000000);
                unsigned error=(unsigned)abs(o.estimate_ppm-truth);if(error>4000)error=4000;
                ++rate_error[error];++rate_samples;rate_error2+=(double)error*error;
            }
            assert(abs(correction)<=2000);sink+=period(10*MS,rp);
        }
        unsigned used=widac_frame_ring_used(&r);
        assert(used<=4096&&accepted==consumed+trimmed+used);
        assert(produced==accepted+dropped+(uint64_t)count*240&&output==valid+waiting+hard);
    }
    const char *name=variant==0?"legacy_q16":variant==1?"clock_v2":variant==2?"adaptive_pi_slew":
        variant==3?"arrival_rate_plus_pi":variant==4?"arrival_rate_q16_plus_pi":
        variant==5?"tracking_rate_plus_pi":variant==6?"tracking_rate_gentle_phase":
        variant==7?"phase_rate_plus_pi":variant==8?"phase_rate_gentle_servo":
        variant==9?"v2_dynamics_rounded_linear":"phase_rate_v2_dynamics";
    printf("{\"variant\":\"%s\",\"target_frames\":%u,\"virtual_seconds\":%u,\"source_ppm\":%d,\"sink_ppm\":%d,\"stress\":%u,\"variable_drift\":%u,\"generated_frames\":%" PRIu64 ",\"accepted_frames\":%" PRIu64 ",\"dropped_frames\":%" PRIu64 ",\"consumed_frames\":%" PRIu64 ",\"trimmed_frames\":%" PRIu64 ",\"source_pending_frames\":%u,\"final_ring_frames\":%u,\"output_frames\":%" PRIu64 ",\"ring_supported_frames\":%" PRIu64 ",\"priming_zero_frames\":%" PRIu64 ",\"hard_zero_frames\":%" PRIu64 ",\"first_supported_app_ms\":%.3f,\"unprimed_callbacks\":%" PRIu64 ",\"occupancy_p50\":%u,\"occupancy_p95\":%u,\"occupancy_p99\":%u,\"max_pending_packets\":%u,\"max_correction_step_ppm\":%u,\"mean_correction_step_ppm\":%.6f,\"final_correction_ppm\":%d,\"observer_first_valid_ms\":%.3f,\"observer_final_ppm\":%d,\"observer_error_p50_ppm\":%u,\"observer_error_p95_ppm\":%u,\"observer_error_rmse_ppm\":%.6f,\"observer_error_samples\":%" PRIu64 ",\"correction_error_p50_ppm\":%u,\"correction_error_p95_ppm\":%u,\"correction_error_rmse_ppm\":%.6f,\"correction_error_samples\":%" PRIu64 ",\"accounting\":\"PASS\",\"physical\":false}\n",
        name,target,seconds,c.source_ppm,c.sink_ppm,c.stress,c.variable,produced,accepted,dropped,consumed,trimmed,
        count*240,widac_frame_ring_used(&r),output,valid,waiting,hard,first_valid==NEVER?-1.0:(double)(first_valid-7*MS)/MS,unprimed_calls,
        percentile(occupancy,4097,occupied_samples,50),percentile(occupancy,4097,occupied_samples,95),
        percentile(occupancy,4097,occupied_samples,99),max_pending,max_step,callbacks?step_sum/callbacks:0,prev_ppm,
        observer_first==NEVER?-1.0:(double)observer_first/MS,o.estimate_ppm,
        rate_samples?percentile(rate_error,4001,rate_samples,50):0,
        rate_samples?percentile(rate_error,4001,rate_samples,95):0,rate_samples?sqrt(rate_error2/rate_samples):0,rate_samples,
        correction_samples?percentile(correction_error,4001,correction_samples,50):0,
        correction_samples?percentile(correction_error,4001,correction_samples,95):0,
        correction_samples?sqrt(correction_error2/correction_samples):0,correction_samples);
}
int main(int argc,char **argv){
    unsigned seconds=argc>1?(unsigned)strtoul(argv[1],NULL,10):120;if(seconds<30||seconds>14400)return 2;
    for(unsigned i=0;i<48000;++i){double t=6.283185307179586*i/48000;wave[i][0]=(int16_t)(12000*sin(997*t)+4000*sin(6001*t));wave[i][1]=(int16_t)(8000*sin(431*t)+5000*sin(16001*t));}
    const case_t cases[]={{200,-200,0,0},{-200,200,0,0},{900,-300,1,0},{-900,300,1,0},
        {1200,-300,1,0},{-200,300,1,1},{200,-200,3,0},{900,-200,2,0}};
    for(unsigned v=0;v<11;++v)for(unsigned i=0;i<sizeof(cases)/sizeof(cases[0]);++i)run(seconds,v,v?1200:960,cases[i]);
    /* Same observer/controller at each reserve and matched clock-v2 controls.
     * Additional reserve above one 10ms callback: 5,10,20,40ms. */
    const unsigned targets[]={720,960,1440,2400};
    for(unsigned i=0;i<4;++i){run(seconds,1,targets[i],cases[2]);run(seconds,3,targets[i],cases[2]);}
    return 0;
}
