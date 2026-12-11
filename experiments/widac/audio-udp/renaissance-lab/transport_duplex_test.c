#include "widac_duplex_schedule.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
int main(void){
    widac_duplex_schedule_t s;
    assert(widac_duplex_schedule_init(&s,5000,4,2));
    widac_duplex_schedule_epoch(&s,0,1);widac_duplex_schedule_epoch(&s,1,9);
    unsigned pending[2]={2,2};uint64_t deadlines[2]={5000,5000};
    widac_duplex_plan_t p=widac_duplex_schedule_plan(&s,0,pending,deadlines);
    assert(p.budget[0]==2&&p.budget[1]==2);
    unsigned attempted[2]={1,2};
    assert(widac_duplex_schedule_complete(&s,&p,attempted,1000));
    assert(!widac_duplex_schedule_complete(&s,&p,attempted,1000));
    p=widac_duplex_schedule_plan(&s,2000,pending,deadlines);
    assert(p.budget[0]==0&&p.budget[1]==0); /* reservations are not refunded */
    p=widac_duplex_schedule_plan(&s,5000,pending,deadlines);
    widac_duplex_schedule_epoch(&s,1,10);
    assert(!widac_duplex_schedule_valid(&s,&p,1,5100));
    assert(!widac_duplex_schedule_complete(&s,&p,attempted,5100));
    assert(widac_duplex_schedule_init(&s,5000,2,1));
    unsigned backlog[2]={0,0},max_backlog[2]={0,0};
    uint64_t accepted[2]={0,0},produced[2]={0,0};
    /* Both lanes continuously generate 200 packets/s. Each retains independent
     * ownership, while the shared per-window work budget prevents starvation. */
    for(unsigned tick=0;tick<720000;++tick){
        uint64_t now=(uint64_t)tick*5000;
        for(unsigned lane=0;lane<2;++lane){
            ++produced[lane];++backlog[lane];
            deadlines[lane]=now+5000;
            if(backlog[lane]>max_backlog[lane])max_backlog[lane]=backlog[lane];
        }
        p=widac_duplex_schedule_plan(&s,now,backlog,deadlines);
        for(unsigned lane=0;lane<2;++lane){
            assert(p.budget[lane]<=1&&p.budget[lane]<=backlog[lane]);
            attempted[lane]=p.budget[lane];backlog[lane]-=attempted[lane];
            accepted[lane]+=attempted[lane];
        }
        assert(p.budget[0]+p.budget[1]<=2);
        assert(widac_duplex_schedule_complete(&s,&p,attempted,now+100));
        for(unsigned lane=0;lane<2;++lane)assert(produced[lane]==accepted[lane]+backlog[lane]);
    }
    assert(accepted[0]==720000&&accepted[1]==720000);
    /* Full-width local clock wrap. */
    assert(widac_duplex_schedule_init(&s,5000,2,1));
    p=widac_duplex_schedule_plan(&s,UINT64_MAX-1000,pending,deadlines);
    assert(widac_duplex_schedule_valid(&s,&p,0,999));
    assert(!widac_duplex_schedule_valid(&s,&p,0,5000));
    printf("{\"test\":\"experimental_duplex_schedule\",\"virtual_seconds\":3600,"
           "\"lane0_attempts\":%"PRIu64",\"lane1_attempts\":%"PRIu64","
           "\"max_lane0_queue\":%u,\"max_lane1_queue\":%u,\"state_bytes\":%zu,"
           "\"status\":\"PASS\",\"physical_full_duplex\":\"NOT RUN\"}\n",
           accepted[0],accepted[1],max_backlog[0],max_backlog[1],sizeof(s));
    return 0;
}
