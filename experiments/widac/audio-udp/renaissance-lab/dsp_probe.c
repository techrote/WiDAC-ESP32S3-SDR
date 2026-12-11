/* Host-only bulk adapters for independent NumPy analysis of actual C kernels. */
#include "widac_adaptive_clock.h"
#include <stddef.h>
#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif
EXPORT uint32_t widac_dsp_probe_resample(const int16_t *input,uint32_t input_frames,
                                        int16_t *output,uint32_t output_frames,
                                        int32_t ppm,unsigned kind,uint32_t initial_phase){
    if(!input||!output||!input_frames||kind>3u||ppm< -2000||ppm>2000)return UINT32_MAX;
    uint64_t phase=initial_phase;
    uint64_t step=(uint64_t)(INT64_C(4294967296)+INT64_C(4294967296)*ppm/1000000);
    uint32_t clipped=0;
    for(uint32_t i=0;i<output_frames;++i){
        uint64_t index=phase>>32;int16_t window[16][2];
        for(unsigned j=0;j<(kind==3u?16u:8u);++j){
            int64_t at=(int64_t)index+(int)j-(kind==3u?7:3);
            if(at<0)at=0;
            if((uint64_t)at>=input_frames)at=input_frames-1;
            window[j][0]=input[2u*(uint32_t)at];window[j][1]=input[2u*(uint32_t)at+1u];
        }
        widac_resampler_stereo(window,(uint32_t)phase,(widac_resampler_kind_t)kind,output+2u*i,&clipped);
        phase+=step;
    }
    return clipped;
}
static void probe_recovery(const int16_t *input,const uint8_t *available,
                           int16_t *output,uint32_t frames,unsigned mode,uint64_t *counts){
    widac_audio_recovery_t state;
    widac_audio_recovery_init_mode(&state,(widac_audio_recovery_mode_t)mode);
    for(uint32_t i=0;i<frames;++i)widac_audio_recovery_process(&state,input+2u*i,available[i]!=0,output+2u*i);
    counts[0]=state.unavailable_output_frames;counts[1]=state.concealed_frames;
    counts[2]=state.hard_zero_frames;counts[3]=state.recovery_modified_frames;counts[4]=state.loss_events;
    counts[5]=state.guarded_rejections;counts[6]=state.held_events;
    counts[7]=state.last_residual_q16;counts[8]=state.last_coefficient_change_q14;
}
EXPORT void widac_dsp_probe_recovery(const int16_t *input,const uint8_t *available,
                                     int16_t *output,uint32_t frames,uint64_t *counts){
    uint64_t all[9];probe_recovery(input,available,output,frames,WIDAC_RECOVERY_AR2,all);
    for(unsigned i=0;i<5;++i)counts[i]=all[i];
}
EXPORT void widac_dsp_probe_recovery_mode(const int16_t *input,const uint8_t *available,
                                         int16_t *output,uint32_t frames,unsigned mode,uint64_t *counts){
    probe_recovery(input,available,output,frames,mode,counts);
}
