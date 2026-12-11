#include "widac_adaptive_clock.h"
#include <stddef.h>
#include <string.h>
static int32_t clamp32(int64_t x,int32_t limit) {
    return x>limit?limit:x< -limit?-limit:(int32_t)x;
}
void widac_rate_observer_init_profile(widac_rate_observer_t *o,widac_rate_observer_profile_t profile) {
    if(!o)return;
    memset(o,0,sizeof(*o));
    o->profile=(uint8_t)(profile>=WIDAC_RATE_OBSERVER_STABLE&&profile<=WIDAC_RATE_OBSERVER_TRACKING?profile:WIDAC_RATE_OBSERVER_STABLE);
    o->regression_points=o->profile==WIDAC_RATE_OBSERVER_TRACKING?16u:32u;
    o->minimum_points=o->profile==WIDAC_RATE_OBSERVER_TRACKING?8u:16u;
    o->smoothing_divisor=o->profile==WIDAC_RATE_OBSERVER_TRACKING?4u:16u;
}
void widac_rate_observer_init(widac_rate_observer_t *o) {
    widac_rate_observer_init_profile(o,WIDAC_RATE_OBSERVER_STABLE);
}
static void observer_restart(widac_rate_observer_t *o) {
    o->have_origin=false;o->valid=false;o->point_count=0;o->next_point=0;
    o->bin_count=0;o->bin_source_sum=0;o->bin_output_sum=0;
    o->estimate_ppm=0;o->estimate_ppm_q16=0;o->raw_ppm=0;++o->resets;
}
static bool observer_fit(widac_rate_observer_t *o) {
    /* Source-output phase vs USB output count over configured4..16 seconds.
     * Center coordinates; x uses 16-frame units to bound int64 products. */
    uint32_t n=o->point_count;
    if(n<o->minimum_points){o->valid=false;return false;}
    uint32_t oldest=n==o->regression_points?o->next_point:0;
    uint64_t bs=o->source[oldest],bo=o->output[oldest];
    int64_t sx=0,sy=0,sxx=0,sxy=0;
    for(uint32_t k=0;k<n;++k) {
        uint32_t p=(oldest+k)%o->regression_points;
        uint64_t od=o->output[p]-bo,sd=o->source[p]-bs;
        if(od>2000000u||sd>2000000u){o->valid=false;return false;}
        int64_t x=(int64_t)(od/16u),y=(int64_t)sd-(int64_t)od;
        if(y< -10000||y>10000){o->valid=false;return false;}
        sx+=x;sy+=y;sxx+=x*x;sxy+=x*y;
    }
    int64_t denominator=(int64_t)n*sxx-sx*sx;
    if(denominator<=0){o->valid=false;return false;}
    int64_t numerator=(int64_t)n*sxy-sx*sy;
    int64_t ppm=numerator*1000000/(denominator*16);
    if(ppm< -5000||ppm>5000) {o->valid=false;return false;}
    o->raw_ppm=(int32_t)ppm;
    int32_t bounded=clamp32(ppm,1800);
    if(o->profile==WIDAC_RATE_OBSERVER_STABLE) {
        o->estimate_ppm=o->valid?o->estimate_ppm+(bounded-o->estimate_ppm)/16:bounded;
        o->estimate_ppm_q16=o->estimate_ppm*65536;
    }else{
        int32_t requested=bounded*65536;
        o->estimate_ppm_q16=o->valid?o->estimate_ppm_q16+
            (requested-o->estimate_ppm_q16)/o->smoothing_divisor:requested;
        o->estimate_ppm=(o->estimate_ppm_q16+(o->estimate_ppm_q16>=0?32768:-32768))/65536;
    }
    o->valid=true;++o->estimates;return true;
}
bool widac_rate_observer_update(widac_rate_observer_t *o,
                                uint64_t source,uint64_t sender_us,uint64_t arrival_us,
                                uint64_t output,uint32_t generation,bool eligible) {
    if(!o)return false;
    if(!eligible) {if(o->have_origin)observer_restart(o);return false;}
    if(o->have_origin&&generation!=o->generation)observer_restart(o);
    if(o->have_origin) {
        uint64_t ds=source-o->last_source,dt=sender_us-o->last_sender_us;
        uint64_t da=arrival_us-o->last_arrival_us,dout=output-o->last_output;
        if(!ds||ds>UINT64_MAX/2||!dt||dt>UINT64_MAX/2||
           da>UINT64_MAX/2||dout>UINT64_MAX/2) {
            ++o->rejected_observations;return false;
        }
        if(dout)o->last_output_change_us=arrival_us;
        if(dt>500000u||da>500000u||ds>24000u||dout>24000u||
           arrival_us-o->last_output_change_us>100000u)observer_restart(o);
    }
    if(!o->have_origin) {
        o->source_origin=source;o->output_origin=output;o->bin_start_us=arrival_us;
        o->generation=generation;o->have_origin=true;o->last_output_change_us=arrival_us;
    }
    o->last_source=source;o->last_sender_us=sender_us;
    o->last_arrival_us=arrival_us;o->last_output=output;
    uint64_t rs=source-o->source_origin,ro=output-o->output_origin;
    /* Also bound malformed repeated-timestamp inputs. */
    if(rs>(UINT64_C(1)<<48)||ro>(UINT64_C(1)<<48)||o->bin_count>=4096u) {
        observer_restart(o);return false;
    }
    o->bin_source_sum+=rs;o->bin_output_sum+=ro;++o->bin_count;++o->accepted_observations;
    if(arrival_us-o->bin_start_us<500000u)return o->valid;
    o->source[o->next_point]=o->bin_source_sum/o->bin_count;
    o->output[o->next_point]=o->bin_output_sum/o->bin_count;
    o->next_point=(o->next_point+1u)%o->regression_points;
    if(o->point_count<o->regression_points)++o->point_count;
    o->bin_source_sum=0;o->bin_output_sum=0;o->bin_count=0;o->bin_start_us=arrival_us;
    (void)observer_fit(o);return o->valid;
}
/* Coarse callback counters carry a 480-frame staircase. Over a short rate
 * window that staircase can alias a slowly changing relative clock phase.
 * This opt-in path projects from the last actual callback demand timestamp.
 * It does not synthesize delivered audio frames or change any counters. */
bool widac_rate_observer_update_phase(widac_rate_observer_t *o,
                                      uint64_t source,uint64_t sender_us,uint64_t arrival_us,
                                      uint64_t output,uint64_t output_event_us,
                                      uint32_t generation,bool eligible) {
    if(!o)return false;
    if(!eligible||(!output&&!output_event_us)) {
        o->phase_have_anchor=false;o->phase_good_intervals=0;
        return widac_rate_observer_update(o,source,sender_us,arrival_us,output,generation,false);
    }
    if(o->phase_have_anchor&&o->phase_generation!=generation) {
        o->phase_have_anchor=false;o->phase_good_intervals=0;
        observer_restart(o);
    }
    uint64_t age=arrival_us-output_event_us;
    /* A callback can race a timestamp sampled just before its coherent
     * snapshot. Skip that observation rather than extrapolating backwards. */
    if(age>UINT64_MAX/2u){++o->phase_invalid_intervals;return o->valid;}
    if(age>20000u) {
        ++o->phase_invalid_intervals;o->phase_have_anchor=false;o->phase_good_intervals=0;
        return widac_rate_observer_update(o,source,sender_us,arrival_us,output,generation,false);
    }
    if(!o->phase_have_anchor) {
        o->phase_output_frame=output;o->phase_output_time_us=output_event_us;
        o->phase_generation=generation;o->phase_us_per_frame_q16=0;
        o->phase_good_intervals=0;o->phase_have_anchor=true;
        return widac_rate_observer_update(o,source,sender_us,arrival_us,output,generation,false);
    }
    uint64_t df=output-o->phase_output_frame,dt=output_event_us-o->phase_output_time_us;
    if(df||dt) {
        bool plausible=df&&df<=9600u&&dt&&dt<=200000u;
        uint32_t sample=plausible?(uint32_t)((dt<<16)/df):0;
        /* ±25% individual scheduling jitter is allowed. Genuine long callback
         * stalls invalidate the estimate instead of becoming clock feedforward. */
        plausible=plausible&&sample>=16u*65536u&&sample<=26u*65536u;
        o->phase_output_frame=output;o->phase_output_time_us=output_event_us;
        if(!plausible) {
            ++o->phase_invalid_intervals;o->phase_good_intervals=0;o->phase_us_per_frame_q16=0;
            return widac_rate_observer_update(o,source,sender_us,arrival_us,output,generation,false);
        }
        if(!o->phase_good_intervals)o->phase_us_per_frame_q16=sample;
        else o->phase_us_per_frame_q16=(uint32_t)((int32_t)o->phase_us_per_frame_q16+
            ((int32_t)sample-(int32_t)o->phase_us_per_frame_q16)/8);
        if(o->phase_good_intervals<255u)++o->phase_good_intervals;
    }
    if(o->phase_good_intervals<3u)
        return widac_rate_observer_update(o,source,sender_us,arrival_us,output,generation,false);
    uint64_t projected=output+(age*65536u+o->phase_us_per_frame_q16/2u)/o->phase_us_per_frame_q16;
    /* Bounded callback jitter may make the new clock coordinate fall behind
     * the previous projection. Hold that coordinate; never move time backwards. */
    if(o->have_origin&&o->generation==generation&&projected-o->last_output>UINT64_MAX/2u) {
        projected=o->last_output;++o->phase_monotonic_clamps;
    }
    ++o->phase_projected_observations;
    return widac_rate_observer_update(o,source,sender_us,arrival_us,projected,generation,true);
}
void widac_adaptive_asrc_init(widac_adaptive_asrc_t *s,
                             widac_resampler_kind_t kernel,bool recovery) {
    if(!s)return;
    memset(s,0,sizeof(*s));
    s->kernel=kernel>=WIDAC_RESAMPLER_LINEAR_Q32&&kernel<=WIDAC_RESAMPLER_FIR16?kernel:WIDAC_RESAMPLER_LINEAR_Q32;
    s->recovery_enabled=recovery;
}
static int32_t phase_proportional(const widac_adaptive_asrc_t *s,bool rate_valid,bool gentle) {
    return gentle&&rate_valid&&!s->v2_control_dynamics?s->core.filtered_error_q8/512:3*s->core.filtered_error_q8/256;
}
void widac_adaptive_asrc_set_v2_control(widac_adaptive_asrc_t *s,bool enabled) {
    if(!s||s->v2_control_dynamics==enabled)return;
    int32_t old=phase_proportional(s,s->rate_valid,s->gentle_phase_servo);
    s->v2_control_dynamics=enabled;
    int32_t next=phase_proportional(s,s->rate_valid,s->gentle_phase_servo);
    s->core.integral_ppm_q16=clamp32((int64_t)s->core.integral_ppm_q16+(int64_t)(old-next)*65536,1500*65536);
}
void widac_adaptive_asrc_set_phase_servo(widac_adaptive_asrc_t *s,bool enabled) {
    if(!s||s->gentle_phase_servo==enabled)return;
    int32_t old=phase_proportional(s,s->rate_valid,s->gentle_phase_servo);
    int32_t next=phase_proportional(s,s->rate_valid,enabled);
    s->core.integral_ppm_q16=clamp32((int64_t)s->core.integral_ppm_q16+(int64_t)(old-next)*65536,1500*65536);
    s->gentle_phase_servo=enabled;
}
void widac_adaptive_asrc_set_rate(widac_adaptive_asrc_t *s,
                                 int32_t rate_ppm,bool valid,bool disturbed) {
    if(!s)return;
    int32_t old_feedforward=s->rate_valid?s->rate_ppm:0;
    int32_t new_rate=clamp32(rate_ppm,1800);
    int32_t new_feedforward=valid?new_rate:0;
    if(valid!=s->rate_valid) {
        int32_t old_prop=phase_proportional(s,s->rate_valid,s->gentle_phase_servo);
        int32_t next_prop=phase_proportional(s,valid,s->gentle_phase_servo);
        s->core.integral_ppm_q16=clamp32((int64_t)s->core.integral_ppm_q16+
            (int64_t)(old_feedforward-new_feedforward+old_prop-next_prop)*65536,1500*65536);
    }
    s->rate_ppm=new_rate;s->rate_valid=valid;s->disturbed=disturbed;
}
static void remember(widac_adaptive_asrc_t *s,const int16_t frame[2]) {
    unsigned n=s->kernel==WIDAC_RESAMPLER_FIR16?7u:3u;
    for(unsigned j=1;j<n;++j){s->history[j-1u][0]=s->history[j][0];s->history[j-1u][1]=s->history[j][1];}
    s->history[n-1u][0]=frame[0];s->history[n-1u][1]=frame[1];
    if(s->history_count<n)++s->history_count;
}
uint32_t widac_frame_ring_read_adaptive(widac_frame_ring_t *r,widac_adaptive_asrc_t *s,
                                      int16_t *out,uint32_t frames,uint32_t target,
                                      uint32_t *underflow) {
    if(!r||!s||!out||!frames)return 0;
    uint32_t w=atomic_load_explicit(&r->write_frame,memory_order_acquire);
    uint32_t rd=atomic_load_explicit(&r->read_frame,memory_order_relaxed),available=w-rd;
    if(available>WIDAC_FRAME_RING_CAPACITY) {
        rd=w;available=0;++s->invalid_ring_resets;
        atomic_store_explicit(&r->read_frame,rd,memory_order_release);
        memset(&s->core,0,sizeof(s->core));s->history_count=0;
        /* Recovery state cannot bridge a corrupted ring epoch. */
        widac_audio_recovery_init(&s->recovery);
    }
    unsigned future=widac_resampler_lookahead(s->kernel);
    unsigned past=s->kernel==WIDAC_RESAMPLER_FIR16?7u:3u;
    if(target<future)target=future;
    if(target>WIDAC_FRAME_RING_CAPACITY)target=WIDAC_FRAME_RING_CAPACITY;
    if(s->target_frames!=target) {
        if(s->target_frames)++s->target_changes;
        s->target_frames=target;s->core.filtered_error_q8=0;s->core.integral_ppm_q16=0;
    }
    if(!s->core.primed) {
        if(available<target||available<future) {
            memset(out,0,(size_t)frames*2u*sizeof(*out));
            if(underflow)*underflow+=frames;
            s->priming_zero_frames+=frames;return 0;
        }
        s->core.primed=true;s->core.phase_q16=0;s->core.phase_sub_q16=0;
        /* Endpoint extension for unavailable pre-epoch history. No extra
         * delivered frame is invented; only interpolation boundary support. */
        for(unsigned j=0;j<past;++j) {
            s->history[j][0]=r->samples[rd&(WIDAC_FRAME_RING_CAPACITY-1u)][0];
            s->history[j][1]=r->samples[rd&(WIDAC_FRAME_RING_CAPACITY-1u)][1];
        }
        s->history_count=past;
    }
    uint32_t dt=frames>WIDAC_FRAME_RING_CAPACITY?WIDAC_FRAME_RING_CAPACITY:frames;
    int32_t error=(int32_t)available-(int32_t)target;
    s->core.filtered_error_q8+=(int32_t)(((int64_t)error*256-s->core.filtered_error_q8)*dt/(12000u+dt));
    int32_t prop=phase_proportional(s,s->rate_valid,s->gentle_phase_servo);
    int32_t feedforward=s->rate_valid?s->rate_ppm:0;
    int32_t integral=s->core.integral_ppm_q16;
    if(!s->disturbed)
        integral=clamp32((int64_t)integral+(int64_t)s->core.filtered_error_q8*dt*256*
            (s->v2_control_dynamics?3u:1u)/
            (48000u*(s->gentle_phase_servo&&s->rate_valid&&!s->v2_control_dynamics?8u:1u)),1500*65536);
    int32_t proposed=prop+integral/65536+feedforward;
    if((proposed>=-2000&&proposed<=2000)||
       (proposed>2000&&integral<s->core.integral_ppm_q16)||
       (proposed< -2000&&integral>s->core.integral_ppm_q16))s->core.integral_ppm_q16=integral;
    int32_t requested=clamp32(prop+s->core.integral_ppm_q16/65536+feedforward,2000);
    int32_t slew=(int32_t)((uint64_t)dt*800/48000);
    if(slew<1)slew=1;
    if(s->v2_control_dynamics)s->core.correction_ppm=requested;
    else s->core.correction_ppm+=clamp32((int64_t)requested-s->core.correction_ppm,slew);
    uint64_t step=(uint64_t)(INT64_C(4294967296)+INT64_C(4294967296)*s->core.correction_ppm/1000000);
    uint64_t phase=(s->core.phase_q16<<16)|s->core.phase_sub_q16;
    uint32_t missing=0;
    for(uint32_t i=0;i<frames;++i) {
        int16_t sample[2];bool valid=w-rd>=future;
        if(valid) {
            int16_t window[16][2];
            uint32_t current=rd&(WIDAC_FRAME_RING_CAPACITY-1u);
            for(unsigned j=0;j<past;++j)for(unsigned c=0;c<2;++c)
                window[j][c]=j<past-s->history_count?r->samples[current][c]:s->history[j][c];
            unsigned width=s->kernel==WIDAC_RESAMPLER_FIR16?16u:8u;
            for(unsigned j=0;j<width-past;++j) {
                uint32_t offset=j<future?j:future-1u;
                uint32_t at=(rd+offset)&(WIDAC_FRAME_RING_CAPACITY-1u);
                window[j+past][0]=r->samples[at][0];window[j+past][1]=r->samples[at][1];
            }
            widac_resampler_stereo(window,(uint32_t)phase,s->kernel,sample,&s->clipped_samples);
            phase+=step;unsigned consumed=(unsigned)(phase>>32);phase&=UINT64_C(0xffffffff);
            for(unsigned j=0;j<consumed;++j) {remember(s,r->samples[rd&(WIDAC_FRAME_RING_CAPACITY-1u)]);++rd;}
            s->consumed_input_frames+=consumed;
        } else {sample[0]=sample[1]=0;++missing;}
        if(s->recovery_enabled)
            widac_audio_recovery_process(&s->recovery,valid?sample:NULL,valid,out+2u*i);
        else {out[2u*i]=sample[0];out[2u*i+1u]=sample[1];}
    }
    atomic_store_explicit(&r->read_frame,rd,memory_order_release);
    s->core.phase_q16=phase>>16;s->core.phase_sub_q16=(uint16_t)phase;
    s->unavailable_output_frames+=missing;s->ring_supported_output_frames+=frames-missing;
    if(underflow)*underflow+=missing;
    return frames-missing;
}
