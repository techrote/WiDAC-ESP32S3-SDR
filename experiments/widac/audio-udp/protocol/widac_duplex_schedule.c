#include "widac_duplex_schedule.h"
#include <string.h>
static bool in_window(uint64_t now,uint64_t start,uint32_t period){
    return now-start<period;
}
bool widac_duplex_schedule_init(widac_duplex_schedule_t *s,uint32_t period,
                                unsigned total,unsigned per_lane){
    if(!s)return false;
    memset(s,0,sizeof(*s));
    if(period<1000u||period>20000u||total<2u||total>4u||per_lane<1u||per_lane>2u||
        total>2u*per_lane)return false;
    s->period_us=period;s->total_limit=(uint8_t)total;s->per_lane_limit=(uint8_t)per_lane;
    return true;
}
void widac_duplex_schedule_epoch(widac_duplex_schedule_t *s,unsigned lane,uint32_t gen){
    if(!s||lane>1u)return;
    if(s->generation[lane]!=gen){s->generation[lane]=gen;++s->ticket;}
}
widac_duplex_plan_t widac_duplex_schedule_plan(widac_duplex_schedule_t *s,uint64_t now,
                                              const unsigned pending[2],const uint64_t deadline[2]){
    widac_duplex_plan_t p={0};
    if(!s||!pending||!deadline||!s->period_us)return p;
    if(!s->have_window||!in_window(now,s->window_start_us,s->period_us)){
        s->window_start_us=now;s->used[0]=s->used[1]=0;s->have_window=true;s->turn^=1u;
    }
    ++s->ticket;p.ticket=s->ticket;p.window_start_us=s->window_start_us;
    p.generation[0]=s->generation[0];p.generation[1]=s->generation[1];
    unsigned budget=s->total_limit-s->used[0]-s->used[1];
    unsigned first=s->turn;
    /* First round gives each nonempty lane one chance, ordered by deadline.
     * Second round uses remaining catch-up capacity, bounded to two per lane.
     * Subtracting deadlines modulo 2^64 assumes differences <2^63 us. */
    if(pending[0]&&pending[1]){
        uint64_t d=deadline[1]-deadline[0];
        if(d&&d<(UINT64_C(1)<<63))first=0;
        else if(d)first=1;
    }
    for(unsigned round=0;round<2&&budget;++round)
        for(unsigned k=0;k<2&&budget;++k){
            unsigned lane=first^k;
            if(p.budget[lane]<pending[lane]&&s->used[lane]+p.budget[lane]<s->per_lane_limit){
                ++p.budget[lane];--budget;
            }
        }
    for(unsigned lane=0;lane<2;++lane){
        s->used[lane]+=p.budget[lane];s->planned[lane]+=p.budget[lane];
    }
    s->turn=(uint8_t)(first^1u);
    return p;
}
bool widac_duplex_schedule_valid(const widac_duplex_schedule_t *s,const widac_duplex_plan_t *p,
                                 unsigned lane,uint64_t now){
    return s&&p&&lane<2u&&p->ticket==s->ticket&&p->budget[lane]&&
        p->generation[lane]==s->generation[lane]&&p->window_start_us==s->window_start_us&&
        in_window(now,s->window_start_us,s->period_us);
}
bool widac_duplex_schedule_complete(widac_duplex_schedule_t *s,const widac_duplex_plan_t *p,
                                    const unsigned attempted[2],uint64_t now){
    if(!s||!p||!attempted)return false;
    if(p->ticket!=s->ticket||p->window_start_us!=s->window_start_us||
        !in_window(now,s->window_start_us,s->period_us)||
        p->generation[0]!=s->generation[0]||p->generation[1]!=s->generation[1]){
        ++s->stale_plans;return false;
    }
    if(attempted[0]>p->budget[0]||attempted[1]>p->budget[1]){
        ++s->invalid_completions;return false;
    }
    s->completed_attempts[0]+=attempted[0];s->completed_attempts[1]+=attempted[1];
    ++s->ticket; /* completion receipt cannot be reused */
    return true;
}
