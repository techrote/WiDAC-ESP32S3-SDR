#include "widac_audio_recovery.h"
#include <stddef.h>
#include <string.h>
static int32_t abs32(int32_t x) { return x < 0 ? -x : x; }
static int16_t pcm16(int32_t x) {
    return x > 32767 ? 32767 : x < -32768 ? -32768 : (int16_t)x;
}
void widac_audio_recovery_init_mode(widac_audio_recovery_t *s,widac_audio_recovery_mode_t mode) {
    if(!s)return;
    memset(s,0,sizeof(*s));
    s->mode=mode>=WIDAC_RECOVERY_AR2&&mode<=WIDAC_RECOVERY_GUARDED?mode:WIDAC_RECOVERY_AR2;
}
void widac_audio_recovery_init(widac_audio_recovery_t *s) {
    widac_audio_recovery_init_mode(s,WIDAC_RECOVERY_AR2);
}
/* Stereo-coherent AR(2): x[n]+x[n-2]=a*x[n-1]. A residual gate avoids
 * applying a narrow-band predictor to uncorrelated/broadband transients.
 * A shared coefficient preserves stereo phase; prediction is amplitude
 * bounded and fades to silence within five milliseconds regardless of fit. */
static void begin_gap(widac_audio_recovery_t *s) {
    int64_t numerator=0, denominator=0, energy=0;
    int32_t peak=0,step_limit=0;
    int64_t half_num[2]={0},half_den[2]={0},half_energy[2]={0};
    for (uint32_t i=0;i<s->history_count;++i) {
        uint32_t at=(s->history_pos+WIDAC_RECOVERY_HISTORY-s->history_count+i)%WIDAC_RECOVERY_HISTORY;
        for (unsigned c=0;c<2;++c) {
            int32_t x=s->history[at][c];
            if (abs32(x)>peak) peak=abs32(x);
            energy+=(int64_t)x*x;
            half_energy[i<s->history_count/2u?0:1]+=(int64_t)x*x;
            if(i){
                uint32_t prev=(at+WIDAC_RECOVERY_HISTORY-1u)%WIDAC_RECOVERY_HISTORY;
                int32_t delta=abs32(x-s->history[prev][c]);if(delta>step_limit)step_limit=delta;
            }
        }
        if (i<2) continue;
        uint32_t p=(at+WIDAC_RECOVERY_HISTORY-1u)%WIDAC_RECOVERY_HISTORY;
        uint32_t pp=(at+WIDAC_RECOVERY_HISTORY-2u)%WIDAC_RECOVERY_HISTORY;
        for (unsigned c=0;c<2;++c) {
            int32_t middle=s->history[p][c];
            numerator+=(int64_t)(s->history[at][c]+s->history[pp][c])*middle;
            denominator+=(int64_t)middle*middle;
            unsigned half=i<s->history_count/2u?0:1;
            half_num[half]+=(int64_t)(s->history[at][c]+s->history[pp][c])*middle;
            half_den[half]+=(int64_t)middle*middle;
        }
    }
    int64_t coefficient=denominator>0?numerator*16384/denominator:0;
    if (coefficient>32700) coefficient=32700;
    if (coefficient< -32700) coefficient=-32700;
    s->coefficient_q14=(int32_t)coefficient;
    int64_t residual=0;
    for (uint32_t i=2;i<s->history_count;++i) {
        uint32_t at=(s->history_pos+WIDAC_RECOVERY_HISTORY-s->history_count+i)%WIDAC_RECOVERY_HISTORY;
        uint32_t p=(at+WIDAC_RECOVERY_HISTORY-1u)%WIDAC_RECOVERY_HISTORY;
        uint32_t pp=(at+WIDAC_RECOVERY_HISTORY-2u)%WIDAC_RECOVERY_HISTORY;
        for (unsigned c=0;c<2;++c) {
            int64_t estimate=coefficient*s->history[p][c]/16384-s->history[pp][c];
            int64_t error=s->history[at][c]-estimate;
            residual+=error*error;
        }
    }
    s->predictor_valid=s->history_count>=8u&&energy>1024&&residual<energy/8;
    s->last_residual_q16=energy?(uint32_t)((residual*65536/energy)>UINT32_MAX?UINT32_MAX:residual*65536/energy):UINT32_MAX;
    int64_t early=half_den[0]?half_num[0]*16384/half_den[0]:0;
    int64_t late=half_den[1]?half_num[1]*16384/half_den[1]:0;
    int64_t change=early>late?early-late:late-early;
    s->last_coefficient_change_q14=change>UINT32_MAX?UINT32_MAX:(uint32_t)change;
    if(s->mode==WIDAC_RECOVERY_GUARDED){
        bool trusted=s->history_count>=16u&&residual<energy/64&&change<=256&&
            half_energy[0]<=16*half_energy[1]&&half_energy[1]<=16*half_energy[0];
        if(s->predictor_valid&&!trusted)++s->guarded_rejections;
        s->predictor_valid=s->predictor_valid&&trusted;
    }
    if(s->mode==WIDAC_RECOVERY_HOLD)s->predictor_valid=false;
    if(!s->predictor_valid)++s->held_events;
    s->step_limit=step_limit+step_limit/4;
    s->fade_predictor=false;
    s->peak_limit=peak+peak/4;
    if (s->peak_limit>32767) s->peak_limit=32767;
    for (unsigned c=0;c<2;++c) {
        uint32_t last=(s->history_pos+WIDAC_RECOVERY_HISTORY-1u)%WIDAC_RECOVERY_HISTORY;
        uint32_t prev=(s->history_pos+WIDAC_RECOVERY_HISTORY-2u)%WIDAC_RECOVERY_HISTORY;
        s->prediction[c][0]=s->history_count?s->history[last][c]:0;
        s->prediction[c][1]=s->history_count>=2u?s->history[prev][c]:s->prediction[c][0];
    }
    s->fade_remaining=0; ++s->loss_events;
}
void widac_audio_recovery_process(widac_audio_recovery_t *s,
                                  const int16_t original[2], bool available,
                                  int16_t output[2]) {
    if (!s || !output || (available&&!original)) return;
    if (!available) {
        if (!s->gap_frames) begin_gap(s);
        ++s->unavailable_output_frames;
        if (s->gap_frames<WIDAC_RECOVERY_MAX_FRAMES && s->history_count) {
            uint32_t remaining=WIDAC_RECOVERY_MAX_FRAMES-s->gap_frames-1u;
            for (unsigned c=0;c<2;++c) {
                int32_t predicted=s->predictor_valid?
                    (int32_t)((int64_t)s->coefficient_q14*s->prediction[c][0]/16384)-s->prediction[c][1]:
                    s->prediction[c][0];
                if(s->mode==WIDAC_RECOVERY_GUARDED&&s->predictor_valid){
                    int32_t delta=predicted-s->prediction[c][0];
                    if(delta>s->step_limit)predicted=s->prediction[c][0]+s->step_limit;
                    if(delta< -s->step_limit)predicted=s->prediction[c][0]-s->step_limit;
                }
                if (predicted>s->peak_limit) predicted=s->peak_limit;
                if (predicted< -s->peak_limit) predicted=-s->peak_limit;
                s->prediction[c][1]=s->prediction[c][0];
                s->prediction[c][0]=predicted;
                output[c]=pcm16((int32_t)((int64_t)predicted*remaining/WIDAC_RECOVERY_MAX_FRAMES));
            }
            ++s->concealed_frames;
        } else {
            output[0]=output[1]=0; ++s->hard_zero_frames;
        }
        if (s->gap_frames!=UINT32_MAX) ++s->gap_frames;
    } else {
        if (s->gap_frames) {
            s->fade_total=WIDAC_RECOVERY_FADE_FRAMES;
            s->fade_predictor=s->mode==WIDAC_RECOVERY_GUARDED&&s->predictor_valid&&
                s->gap_frames<WIDAC_RECOVERY_MAX_FRAMES;
            s->fade_level_q15=s->gap_frames<WIDAC_RECOVERY_MAX_FRAMES?
                (int32_t)((WIDAC_RECOVERY_MAX_FRAMES-s->gap_frames)*32768u/WIDAC_RECOVERY_MAX_FRAMES):0;
            if(s->mode==WIDAC_RECOVERY_GUARDED){
                int32_t worst=0;
                for(unsigned c=0;c<2;++c){
                    int32_t predicted=s->fade_predictor?
                        (int32_t)((int64_t)s->coefficient_q14*s->prediction[c][0]/16384)-s->prediction[c][1]:
                        s->last_output[c];
                    int32_t difference=abs32(original[c]-predicted);if(difference>worst)worst=difference;
                }
                if(worst>s->peak_limit/2){s->fade_predictor=false;s->fade_total=16u;}
            }
            s->fade_remaining=s->fade_total;
            s->fade_origin[0]=s->last_output[0];s->fade_origin[1]=s->last_output[1];
            s->gap_frames=0;
        }
        for (unsigned c=0;c<2;++c) {
            if (s->fade_remaining) {
                uint32_t remain=s->fade_remaining-1u;
                int32_t origin=s->fade_origin[c];
                if(s->fade_predictor){
                    int32_t predicted=(int32_t)((int64_t)s->coefficient_q14*s->prediction[c][0]/16384)-s->prediction[c][1];
                    if(predicted>s->peak_limit)predicted=s->peak_limit;
                    if(predicted< -s->peak_limit)predicted=-s->peak_limit;
                    s->prediction[c][1]=s->prediction[c][0];s->prediction[c][0]=predicted;
                    origin=(int32_t)((int64_t)predicted*s->fade_level_q15/32768);
                }
                output[c]=pcm16((int32_t)(((int64_t)origin*remain+
                    (int64_t)original[c]*(s->fade_total-remain))/s->fade_total));
            } else output[c]=original[c];
            s->history[s->history_pos][c]=original[c];
        }
        s->history_pos=(s->history_pos+1u)%WIDAC_RECOVERY_HISTORY;
        if (s->history_count<WIDAC_RECOVERY_HISTORY) ++s->history_count;
        if (s->fade_remaining) { --s->fade_remaining; ++s->recovery_modified_frames; }
    }
    s->last_output[0]=output[0];s->last_output[1]=output[1];
}
