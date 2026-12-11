#include "widac_audio_recovery.h"
#include <stddef.h>
#include <string.h>
static int32_t abs32(int32_t x) { return x < 0 ? -x : x; }
static int16_t pcm16(int32_t x) {
    return x > 32767 ? 32767 : x < -32768 ? -32768 : (int16_t)x;
}
void widac_audio_recovery_init(widac_audio_recovery_t *s) {
    if (s) memset(s, 0, sizeof(*s));
}
/* Stereo-coherent AR(2): x[n]+x[n-2]=a*x[n-1]. A residual gate avoids
 * applying a narrow-band predictor to uncorrelated/broadband transients.
 * A shared coefficient preserves stereo phase; prediction is amplitude
 * bounded and fades to silence within five milliseconds regardless of fit. */
static void begin_gap(widac_audio_recovery_t *s) {
    int64_t numerator=0, denominator=0, energy=0;
    int32_t peak=0;
    for (uint32_t i=0;i<s->history_count;++i) {
        uint32_t at=(s->history_pos+WIDAC_RECOVERY_HISTORY-s->history_count+i)%WIDAC_RECOVERY_HISTORY;
        for (unsigned c=0;c<2;++c) {
            int32_t x=s->history[at][c];
            if (abs32(x)>peak) peak=abs32(x);
            energy+=(int64_t)x*x;
        }
        if (i<2) continue;
        uint32_t p=(at+WIDAC_RECOVERY_HISTORY-1u)%WIDAC_RECOVERY_HISTORY;
        uint32_t pp=(at+WIDAC_RECOVERY_HISTORY-2u)%WIDAC_RECOVERY_HISTORY;
        for (unsigned c=0;c<2;++c) {
            int32_t middle=s->history[p][c];
            numerator+=(int64_t)(s->history[at][c]+s->history[pp][c])*middle;
            denominator+=(int64_t)middle*middle;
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
    s->predictor_valid=s->history_count>=8u && energy>1024 && residual<energy/8;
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
            s->fade_remaining=WIDAC_RECOVERY_FADE_FRAMES;
            s->fade_origin[0]=s->last_output[0];s->fade_origin[1]=s->last_output[1];
            s->gap_frames=0;
        }
        for (unsigned c=0;c<2;++c) {
            if (s->fade_remaining) {
                uint32_t remain=s->fade_remaining-1u;
                output[c]=pcm16((int32_t)(((int64_t)s->fade_origin[c]*remain+
                    (int64_t)original[c]*(WIDAC_RECOVERY_FADE_FRAMES-remain))/WIDAC_RECOVERY_FADE_FRAMES));
            } else output[c]=original[c];
            s->history[s->history_pos][c]=original[c];
        }
        s->history_pos=(s->history_pos+1u)%WIDAC_RECOVERY_HISTORY;
        if (s->history_count<WIDAC_RECOVERY_HISTORY) ++s->history_count;
        if (s->fade_remaining) { --s->fade_remaining; ++s->recovery_modified_frames; }
    }
    s->last_output[0]=output[0];s->last_output[1]=output[1];
}
