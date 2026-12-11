#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include "../firmware/main/widac_packet_recovery.h"
#ifndef WIDAC_PACKET_RECOVERY_TEST_MODE
#define WIDAC_PACKET_RECOVERY_TEST_MODE 0
#endif
static unsigned checks;
#define CHECK(x) do {++checks;assert(x);} while (0)
static void tone(int16_t *s,unsigned frame){
    for(unsigned i=0;i<240;++i){
        int16_t x=(int16_t)(12000*sin(6.2831853071795864769*997*(frame+i)/48000));
        s[2*i]=x;s[2*i+1]=-x;
    }
}
int main(void){
    widac_packet_recovery_t r;
#if WIDAC_PACKET_RECOVERY_TEST_MODE
    widac_packet_recovery_init_mode(&r,(widac_audio_recovery_mode_t)WIDAC_PACKET_RECOVERY_TEST_MODE);
#else
    widac_packet_recovery_init(&r);
#endif
    int16_t samples[480], reference[480];
    tone(samples,0);memcpy(reference,samples,sizeof(samples));
    widac_packet_recovery_apply(&r,samples,240,false,1);
    CHECK(memcmp(samples,reference,sizeof(samples))==0);
    CHECK(r.original_input_frames==240&&r.unavailable_frames==0);
    memset(samples,0,sizeof(samples));widac_packet_recovery_apply(&r,samples,240,true,1);
    CHECK(r.unavailable_frames==240&&r.concealed_frames==240&&r.hard_zero_frames==0);
    for(unsigned i=0;i<240;++i)CHECK(abs((int)samples[2*i]+samples[2*i+1])<=2);
    memset(samples,0xff,sizeof(samples));widac_packet_recovery_apply(&r,samples,240,true,1);
    CHECK(r.unavailable_frames==480&&r.hard_zero_frames==240);
    for(unsigned i=0;i<480;++i)CHECK(samples[i]==0);
    tone(samples,720);widac_packet_recovery_apply(&r,samples,240,false,1);
    CHECK(r.recovery_modified_frames==48);
    CHECK(r.original_input_frames==480);
    /* A new transport epoch cannot extrapolate an old source waveform. */
    memset(samples,0xff,sizeof(samples));widac_packet_recovery_apply(&r,samples,240,true,2);
    CHECK(r.unavailable_frames==720&&r.hard_zero_frames==480);
    CHECK(r.epoch_resets==2);
    CHECK(r.signal.mode==WIDAC_PACKET_RECOVERY_TEST_MODE);
    for(unsigned i=0;i<480;++i)CHECK(samples[i]==0);
    uint64_t original=480,missing=720;
    for(unsigned epoch=3;epoch<40;++epoch){
        for(unsigned packet=0;packet<25;++packet){
            bool gap=(packet%7)==4 || (packet%7)==5;
            tone(samples,(epoch*25+packet)*240);
            widac_packet_recovery_apply(&r,samples,240,gap,epoch);
            if(gap)missing+=240;else original+=240;
            CHECK(r.unavailable_frames==missing);
            CHECK(r.original_input_frames==original);
            CHECK(r.concealed_frames+r.hard_zero_frames==missing);
            CHECK(r.recovery_modified_frames<=original);
            CHECK(r.signal.mode==WIDAC_PACKET_RECOVERY_TEST_MODE);
        }
    }
    printf("{\"adapter\":\"widac_packet_recovery.h\",\"recovery_mode\":%u,\"assertions\":%u,\"status\":\"PASS-scoped-host\",\"unavailable_frames\":%llu,\"concealed_frames\":%llu,\"hard_zero_frames\":%llu}\n",(unsigned)WIDAC_PACKET_RECOVERY_TEST_MODE,checks,(unsigned long long)r.unavailable_frames,(unsigned long long)r.concealed_frames,(unsigned long long)r.hard_zero_frames);
    return 0;
}
