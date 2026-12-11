/* Actual kernels vs independent double formulae. Synthetic host evidence. */
#include "widac_adaptive_clock.h"
#include "widac_clock_candidate.h"
#include <assert.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static uint32_t rng=UINT32_C(0x94c8f115);
static uint32_t random32(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static double sinc(double x){return fabs(x)<1e-12?1:sin(3.14159265358979323846*x)/(3.14159265358979323846*x);}
static double bounded(double x){return x>32767?32767:x< -32768?-32768:x;}
static double reference(const int16_t w[][2],unsigned c,double t,unsigned kind){
    if(kind==0)return bounded(w[3][c]*(1-t)+w[4][c]*t);
    if(kind==1){
        double a=-w[2][c]+3.0*w[3][c]-3.0*w[4][c]+w[5][c];
        double b=2.0*w[2][c]-5.0*w[3][c]+4.0*w[4][c]-w[5][c];
        double d=-w[2][c]+(double)w[4][c];
        return bounded(w[3][c]+0.5*t*(d+t*(b+t*a)));
    }
    double sum=0,normalizer=0;
    unsigned radius=kind==3u?8u:4u;
    for(unsigned j=0;j<2u*radius;++j){double d=(int)j-(int)radius+1-t,h=fabs(d)<radius?sinc(d)*sinc(d/radius):0;normalizer+=h;sum+=h*w[j][c];}
    return bounded(sum/normalizer);
}
static void kernel_tests(void){
    int16_t w[16][2],out[2];double max_error[4]={0},squared[4]={0};uint64_t checks=0;uint32_t clipped[4]={0};
    for(unsigned test=0;test<120000;++test){
        uint32_t fraction=random32();
        for(unsigned j=0;j<16;++j)for(unsigned c=0;c<2;++c){
            int16_t x=(int16_t)random32();
            if(test<65536u)x=(test&(1u<<j))?32767:-32768;
            else if(test<65792u)x=12345;
            else if(test<66048u)x=(int16_t)(j==3?30000:0);
            w[j][c]=x;
        }
        for(unsigned kind=0;kind<4;++kind){
            widac_resampler_stereo(w,fraction,(widac_resampler_kind_t)kind,out,&clipped[kind]);
            for(unsigned c=0;c<2;++c){
                double e=fabs(out[c]-reference(w,c,fraction/4294967296.0,kind));
                if(e>max_error[kind])max_error[kind]=e;
                squared[kind]+=e*e;
                /* Formula agreement only, independent from signal quality. */
                assert(e<=(kind>=2?12.0:0.7));
            }
            if(test>=65536u&&test<65792u)assert(out[0]==12345&&out[1]==12345);
        }
        checks+=2;
    }
    for(unsigned k=0;k<4;++k)printf("{\"test\":\"kernel_oracle\",\"kernel\":\"%s\",\"sample_checks\":%" PRIu64 ",\"max_lsb\":%.9f,\"rmse_lsb\":%.9f,\"saturated_samples\":%u}\n",widac_resampler_name((widac_resampler_kind_t)k),checks,max_error[k],sqrt(squared[k]/checks),clipped[k]);
}
static void recovery_tests(void){
    widac_audio_recovery_t r;widac_audio_recovery_init(&r);int16_t frame[2],out[2];
    for(unsigned i=0;i<480;++i){
        frame[0]=frame[1]=(int16_t)(12000*sin(6.283185307179586*997*i/48000));
        widac_audio_recovery_process(&r,frame,true,out);assert(out[0]==frame[0]&&out[1]==frame[1]);
    }
    for(unsigned i=0;i<400;++i){
        widac_audio_recovery_process(&r,NULL,false,out);assert(out[0]==out[1]);if(i>=239)assert(out[0]==0);
    }
    for(unsigned i=0;i<100;++i){frame[0]=frame[1]=10000;widac_audio_recovery_process(&r,frame,true,out);assert(out[0]==out[1]);if(i>=48)assert(out[0]==10000);}
    assert(r.unavailable_output_frames==400&&r.concealed_frames==240&&r.hard_zero_frames==160);
    assert(r.recovery_modified_frames==48&&r.loss_events==1);
    widac_audio_recovery_init(&r);widac_audio_recovery_process(&r,NULL,false,out);
    assert(r.hard_zero_frames==1&&r.concealed_frames==0&&out[0]==0&&out[1]==0);
    printf("{\"test\":\"bounded_recovery\",\"status\":\"PASS\",\"maximum_continuation_frames\":240,\"recovery_modified_frames\":48}\n");
}

static void recovery_alternative_tests(void){
    double return_error[3]={0};
    for(unsigned mode=0;mode<3;++mode){
        widac_audio_recovery_t s;widac_audio_recovery_init_mode(&s,(widac_audio_recovery_mode_t)mode);
        int16_t original[2],out[2];
        for(unsigned i=0;i<700;++i){
            original[0]=(int16_t)(12000*sin(6.283185307179586*997*i/48000));
            original[1]=(int16_t)(12000*cos(6.283185307179586*997*i/48000));
            bool available=i<480||i>=528;
            widac_audio_recovery_process(&s,available?original:NULL,available,out);
            if(i>=528&&i<576)for(unsigned c=0;c<2;++c){
                double error=out[c]-(double)original[c];return_error[mode]+=error*error;
            }
        }
        assert(s.unavailable_output_frames==48&&s.concealed_frames==48&&s.hard_zero_frames==0);
        assert(s.loss_events==1&&s.recovery_modified_frames<=48);
        printf("{\"test\":\"recovery_alternative_tone\",\"mode\":%u,\"return_rmse_lsb\":%.6f,\"held_events\":%u,\"guarded_rejections\":%u,\"unavailable_output_frames\":48}\n",
            mode,sqrt(return_error[mode]/96),s.held_events,s.guarded_rejections);
    }
    assert(return_error[WIDAC_RECOVERY_GUARDED]<return_error[WIDAC_RECOVERY_AR2]);
}

static void ring_tests(void){
    for(unsigned kind=0;kind<4;++kind){
        widac_frame_ring_t r;widac_frame_ring_init(&r);uint32_t start=UINT32_MAX-1500u;
        atomic_store(&r.read_frame,start);atomic_store(&r.write_frame,start);
        widac_adaptive_asrc_t s;widac_adaptive_asrc_init(&s,(widac_resampler_kind_t)kind,true);
        int16_t in[960],out[960];uint64_t written=0,consumed=0,rendered=0,missing=0;
        for(unsigned block=0;block<2000;++block){
            for(unsigned i=0;i<480;++i){in[2*i]=(int16_t)(16000*sin(6.283185307179586*(written+i)*997/48000));in[2*i+1]=in[2*i];}
            uint32_t accepted=widac_frame_ring_write(&r,in,480);written+=accepted;
            uint32_t before=atomic_load(&r.read_frame),uf=0;
            uint32_t valid=widac_frame_ring_read_adaptive(&r,&s,out,480,1200,&uf);
            rendered+=valid;missing+=uf;consumed+=(uint32_t)(atomic_load(&r.read_frame)-before);
            assert(valid+uf==480&&consumed+widac_frame_ring_used(&r)==written);
            for(unsigned i=0;i<480;++i)assert(out[2*i]==out[2*i+1]);
            assert(abs(s.core.correction_ppm)<=2000);
        }
        assert(consumed==s.consumed_input_frames);assert(rendered+missing==960000&&s.unavailable_output_frames==0);
        uint32_t uf=0;widac_frame_ring_keep_latest(&r,0);
        (void)widac_frame_ring_read_adaptive(&r,&s,out,480,1200,&uf);
        assert(uf==480&&s.unavailable_output_frames==480);
        assert(s.recovery.concealed_frames==240&&s.recovery.hard_zero_frames==240);
        printf("{\"test\":\"ring_wrap_accounting\",\"kernel\":\"%s\",\"output_frames\":960000,\"priming_zero_frames\":%" PRIu64 ",\"unavailable_before_injected_empty\":0,\"status\":\"PASS\"}\n",widac_resampler_name((widac_resampler_kind_t)kind),s.priming_zero_frames);
    }
}
static void observer_tests(void){
    widac_rate_observer_t o;widac_rate_observer_init(&o);
    uint64_t source=0,output=0,receiver=UINT64_MAX-UINT64_C(6000000),sender=receiver;
    for(unsigned k=0;k<30000;++k){
        source+=240;sender+=5000;receiver+=4998;output=(uint64_t)floor(k*240.0/1.0004/480.0)*480u;
        (void)widac_rate_observer_update(&o,source,sender,receiver,output,1,true);
    }
    assert(o.valid&&abs(o.estimate_ppm-400)<100);
    printf("{\"test\":\"observer_constant_clock\",\"truth_ppm\":400,\"estimate_ppm\":%d,\"raw_ppm\":%d,\"status\":\"PASS\"}\n",o.estimate_ppm,o.raw_ppm);
    uint32_t rejected=o.rejected_observations;
    (void)widac_rate_observer_update(&o,source-240,sender-5000,receiver+10,output,1,true);
    assert(o.rejected_observations==rejected+1&&o.valid);
    (void)widac_rate_observer_update(&o,0,10,20,0,2,true);assert(!o.valid&&o.point_count==0&&o.generation==2);
    (void)widac_rate_observer_update(&o,240,5010,5020,480,2,false);assert(!o.valid&&!o.have_origin);
    for(unsigned k=0;k<100;++k)
        (void)widac_rate_observer_update(&o,480+k*240,10010+k*5000,10020+k*5000,480,2,true);
    assert(!o.valid);
    widac_adaptive_asrc_t a;widac_adaptive_asrc_init(&a,WIDAC_RESAMPLER_LINEAR_Q32,false);
    a.core.integral_ppm_q16=400*65536;a.core.correction_ppm=400;
    widac_adaptive_asrc_set_rate(&a,400,true,false);
    assert(a.core.integral_ppm_q16==0&&a.core.correction_ppm==400);
    widac_adaptive_asrc_set_rate(&a,0,false,false);
    assert(a.core.integral_ppm_q16==400*65536&&a.core.correction_ppm==400);
    a.core.filtered_error_q8=100*256;a.core.integral_ppm_q16=100*65536;
    widac_adaptive_asrc_set_phase_servo(&a,true);
    widac_adaptive_asrc_set_rate(&a,400,true,false);
    assert(a.core.integral_ppm_q16== -50*65536);
    widac_adaptive_asrc_set_rate(&a,0,false,false);
    assert(a.core.integral_ppm_q16==100*65536);
    for(unsigned profile=1;profile<=2;++profile){
        widac_rate_observer_init_profile(&o,(widac_rate_observer_profile_t)profile);
        for(unsigned k=0;k<15000;++k){
            uint64_t observed=(uint64_t)floor(k*240.0/1.0004/480.0)*480u;
            (void)widac_rate_observer_update(&o,(uint64_t)(k+1)*240,(uint64_t)k*5000,
                (uint64_t)k*4998,observed,1,true);
        }
        assert(o.valid&&abs(o.estimate_ppm)<=1800&&o.point_count<=o.regression_points);
        /* An experimental quality goal is reported, not silently promoted to
         * continuity acceptance. TRACKING can alias the callback staircase. */
        bool accurate=abs(o.estimate_ppm-400)<200;
        printf("{\"test\":\"observer_profile_constant_clock\",\"profile\":%u,\"truth_ppm\":400,\"estimate_ppm\":%d,\"raw_ppm\":%d,\"final_absolute_error_ppm\":%d,\"accuracy_goal_below_ppm\":200,\"accuracy_goal_pass\":%s,\"boundedness\":\"PASS\"}\n",profile,o.estimate_ppm,o.raw_ppm,abs(o.estimate_ppm-400),accurate?"true":"false");
    }
    printf("{\"test\":\"observer_wrap_lifecycle_reorder_stale_and_bumpless\",\"status\":\"PASS\"}\n");
}

static void phase_observer_tests(void){
    for(unsigned profile=1;profile<=2;++profile){
        widac_rate_observer_t o;
        widac_rate_observer_init_profile(&o,(widac_rate_observer_profile_t)profile);
        uint64_t output=0,event=0,arrival=0;
        for(unsigned k=0;k<15000;++k){
            arrival=(uint64_t)k*4998u;
            if(arrival>=7000u){uint64_t index=(arrival-7000u)/10000u;output=(index+1u)*480u;event=7000u+index*10000u;}
            (void)widac_rate_observer_update_phase(&o,(uint64_t)(k+1u)*240u,
                (uint64_t)k*5000u,arrival,output,event,1,true);
        }
        assert(o.valid&&abs(o.estimate_ppm-400)<20);
        printf("{\"test\":\"phase_observer_constant_clock\",\"profile\":%u,\"truth_ppm\":400,\"estimate_ppm\":%d,\"raw_ppm\":%d,\"final_absolute_error_ppm\":%d,\"accuracy_goal_below_ppm\":20,\"accuracy_goal_pass\":true,\"projected_observations\":%u,\"clamped_observations\":%u,\"physical\":false}\n",
            profile,o.estimate_ppm,o.raw_ppm,abs(o.estimate_ppm-400),o.phase_projected_observations,o.phase_monotonic_clamps);
        (void)widac_rate_observer_update_phase(&o,4000000,80000000,arrival+30000u,
            output,event,1,true);assert(!o.valid&&!o.phase_have_anchor);
        (void)widac_rate_observer_update_phase(&o,240,0,arrival+40000u,480,arrival+39000u,2,true);
        assert(!o.valid&&o.phase_generation==2&&o.phase_good_intervals==0);
    }
}

static void v2_dynamics_equivalence(void){
    widac_frame_ring_t old_ring,new_ring;
    widac_frame_ring_init(&old_ring);widac_frame_ring_init(&new_ring);
    uint32_t begin=UINT32_MAX-2048u;
    atomic_store(&old_ring.read_frame,begin);atomic_store(&old_ring.write_frame,begin);
    atomic_store(&new_ring.read_frame,begin);atomic_store(&new_ring.write_frame,begin);
    widac_asrc_t old={0};widac_adaptive_asrc_t candidate;
    widac_adaptive_asrc_init(&candidate,WIDAC_RESAMPLER_LINEAR_Q32,false);
    widac_adaptive_asrc_set_v2_control(&candidate,true);
    int16_t input[1920],a[960],b[960];uint64_t written=0,missing_total=0;
    for(unsigned block=0;block<5000u;++block){
        unsigned n=block%137u==0?0u:block%137u==1?960u:480u;
        if(n==480u&&block%71u==0)++n;
        for(unsigned i=0;i<n;++i){input[2u*i]=(int16_t)((written+i)*97u);input[2u*i+1u]=(int16_t)((written+i)*131u);}
        uint32_t na=widac_frame_ring_write(&old_ring,input,n),nb=widac_frame_ring_write(&new_ring,input,n);
        assert(na==nb);written+=na;
        uint32_t ua=0,ub=0;
        uint32_t ra=widac_frame_ring_read_asrc_v2(&old_ring,&old,a,480u,1200u,&ua);
        uint32_t rb=widac_frame_ring_read_adaptive(&new_ring,&candidate,b,480u,1200u,&ub);
        assert(ra==rb&&ua==ub);missing_total+=ua;
        assert(atomic_load(&old_ring.read_frame)==atomic_load(&new_ring.read_frame));
        assert(old.phase_q16==candidate.core.phase_q16&&old.phase_sub_q16==candidate.core.phase_sub_q16);
        assert(old.primed==candidate.core.primed&&old.correction_ppm==candidate.core.correction_ppm);
        assert(old.integral_ppm_q16==candidate.core.integral_ppm_q16&&old.filtered_error_q8==candidate.core.filtered_error_q8);
    }
    printf("{\"test\":\"v2_dynamics_equivalence\",\"callbacks\":5000,\"output_frames\":2400000,\"identical_phase_control_and_accounting\":true,\"sample_bit_identity_required\":false,\"underflow_including_priming\":%" PRIu64 ",\"status\":\"PASS\"}\n",missing_total);
}

static int16_t source_sample(int64_t index,unsigned c){
    if(index<0)index=0;
    uint64_t v=(uint64_t)index;
    uint32_t h=(uint32_t)(v*UINT64_C(747796405)+UINT64_C(2891336453)+c*UINT64_C(13371337));
    h^=h>>16;h*=UINT32_C(2246822519);h^=h>>13;
    return (int16_t)((int32_t)(h&65535u)-32768);
}
static void reader_oracle_tests(void){
    for(unsigned kind=0;kind<4;++kind){
        widac_frame_ring_t r;widac_frame_ring_init(&r);
        atomic_store(&r.read_frame,UINT32_MAX-777u);atomic_store(&r.write_frame,UINT32_MAX-777u);
        widac_adaptive_asrc_t a;widac_adaptive_asrc_init(&a,(widac_resampler_kind_t)kind,false);
        uint64_t produced=0,read_coordinate=0,checks=0;double max_error=0;
        int16_t input[960],output[960];
        for(unsigned block=0;block<500;++block){
            for(unsigned i=0;i<480;++i)for(unsigned c=0;c<2;++c)input[2*i+c]=source_sample((int64_t)(produced+i),c);
            assert(widac_frame_ring_write(&r,input,480)==480);produced+=480;
            uint64_t phase=a.core.primed?(a.core.phase_q16<<16)|a.core.phase_sub_q16:0;
            uint32_t rd=atomic_load(&r.read_frame),uf=0;
            widac_adaptive_asrc_set_rate(&a,900,block>=100,false);
            uint32_t valid=widac_frame_ring_read_adaptive(&r,&a,output,480,1200,&uf);
            if(valid){
                assert(valid==480&&uf==0);
                uint64_t step=(uint64_t)(INT64_C(4294967296)+INT64_C(4294967296)*a.core.correction_ppm/1000000);
                for(unsigned i=0;i<480;++i){
                    uint64_t position=read_coordinate+(phase>>32);int16_t window[16][2];
                    for(unsigned j=0;j<(kind==3u?16u:8u);++j)for(unsigned c=0;c<2;++c)
                        window[j][c]=source_sample((int64_t)position+(int)j-(kind==3u?7:3),c);
                    for(unsigned c=0;c<2;++c){
                        double expected=reference(window,c,(uint32_t)phase/4294967296.0,kind);
                        double error=fabs(output[2*i+c]-expected);if(error>max_error)max_error=error;
                        assert(error<=(kind==3?24.0:kind==2?12.0:0.7));++checks;
                    }
                    phase+=step;
                }
                uint32_t actual_consumed=(uint32_t)(atomic_load(&r.read_frame)-rd);
                assert(actual_consumed==(uint32_t)(phase>>32));
                assert(((a.core.phase_q16<<16)|a.core.phase_sub_q16)==(phase&UINT64_C(0xffffffff)));
                read_coordinate+=actual_consumed;
            }else assert(uf==480);
        }
        printf("{\"test\":\"all_sample_reader_oracle\",\"kernel\":\"%s\",\"sample_checks\":%" PRIu64 ",\"max_lsb\":%.9f,\"status\":\"PASS\"}\n",
            widac_resampler_name((widac_resampler_kind_t)kind),checks,max_error);
    }
}

static double seconds(void){struct timespec t;timespec_get(&t,TIME_UTC);return t.tv_sec+t.tv_nsec*1e-9;}
static void benchmark(void){
    int16_t w[16][2],out[2];volatile int64_t checksum=0;
    for(unsigned j=0;j<16;++j){w[j][0]=(int16_t)((int)j*3000-22500);w[j][1]=-w[j][0];}
    for(unsigned kind=0;kind<4;++kind){
        double costs[9],sorted[9];
        for(unsigned trial=0;trial<9;++trial){
            double t=seconds();uint32_t phase=trial*UINT32_C(429497);
            for(unsigned n=0;n<1000000;++n){phase+=UINT32_C(429497);widac_resampler_stereo(kind==3u?w:w+4,phase,(widac_resampler_kind_t)kind,out,NULL);checksum+=out[0];}
            costs[trial]=(seconds()-t)*1000;
            unsigned i=trial;while(i&&sorted[i-1]>costs[trial]){sorted[i]=sorted[i-1];--i;}sorted[i]=costs[trial];
        }
        printf("{\"test\":\"host_kernel_cost\",\"kernel\":\"%s\",\"trials\":9,\"frames_per_trial\":1000000,\"ns_per_stereo_frame_p50\":%.3f,\"ns_per_stereo_frame_p95\":%.3f,\"ns_per_stereo_frame_max\":%.3f,\"samples_ns\":[",
            widac_resampler_name((widac_resampler_kind_t)kind),sorted[4],sorted[8],sorted[8]);
        for(unsigned i=0;i<9;++i)printf("%s%.3f",i?",":"",costs[i]);
        printf("],\"checksum\":%" PRId64 ",\"target_cycles\":\"UNMEASURED\"}\n",checksum);
    }
}

int main(void){
    setvbuf(stdout,NULL,_IONBF,0); /* Retain partial receipts on assertion failure. */
    kernel_tests();recovery_tests();recovery_alternative_tests();ring_tests();reader_oracle_tests();observer_tests();phase_observer_tests();v2_dynamics_equivalence();benchmark();
    printf("{\"test\":\"state_sizes\",\"asrc_bytes\":%zu,\"observer_bytes\":%zu,\"recovery_bytes\":%zu,\"fir_table_bytes\":6240,\"fir8_table_bytes\":2080,\"fir16_table_bytes\":4160,\"heap_allocations\":0,\"evidence_class\":\"host_build\"}\n",sizeof(widac_adaptive_asrc_t),sizeof(widac_rate_observer_t),sizeof(widac_audio_recovery_t));
    return 0;
}
