/* Independent ownership and boundary fixtures for production transport. */
#include "widac_adaptive_playout.h"
#include "widac_frame_ring.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
static unsigned checks;
#define CHECK(x) do { ++checks; assert(x); } while(0)
static uint8_t pcm[WIDAC_PACKET_PCM_BYTES],out[WIDAC_PACKET_PCM_BYTES];
static widac_packet_view_t packet(uint32_t session,uint32_t seq,uint64_t frame,uint64_t stamp){
    widac_packet_view_t p={.session_id=session,.sequence=seq,.first_frame=frame,
        .sender_time_us=stamp,.frames=WIDAC_PACKET_FRAMES,.pcm=pcm,.pcm_bytes=WIDAC_PACKET_PCM_BYTES};
    return p;
}
static void invariant(const widac_adaptive_playout_t *a,const widac_jitter_t *j){
    unsigned count=0;
    for(unsigned k=0;k<WIDAC_JITTER_SLOTS;++k)if(j->slots[k].valid){
        ++count;uint32_t d=j->slots[k].sequence-j->expected_sequence;
        CHECK(d<WIDAC_JITTER_SLOTS);
        CHECK(j->slots[k].first_frame==j->expected_frame+(uint64_t)d*WIDAC_PACKET_FRAMES);
    }
    CHECK(count==j->queued);
    CHECK(j->accepted_packets==a->metrics.delivered_original_packets+j->queued+
        a->metrics.discarded_session_packets+a->metrics.discarded_resync_packets+
        a->metrics.discarded_lifecycle_packets);
    CHECK(j->missing_packets==a->metrics.generated_gap_packets+a->metrics.inferred_resync_missing_packets);
    CHECK(a->metrics.received_packets==j->accepted_packets+j->duplicate_packets+
        j->stale_packets+j->future_packets+a->metrics.rejected_invalid+
        a->metrics.rejected_frame_index+a->metrics.rejected_retired_session);
    CHECK(a->reserve_packets>=a->config.min_reserve_packets);
    CHECK(a->reserve_packets<=a->config.max_reserve_packets);
}
static void init(widac_adaptive_playout_t *a,widac_jitter_t *j,bool adaptive,unsigned ms){
    widac_jitter_init(j);
    widac_adaptive_playout_config_t c=widac_adaptive_playout_defaults(adaptive,ms);
    CHECK(widac_adaptive_playout_init(a,&c));
}
static bool push(widac_adaptive_playout_t *a,widac_jitter_t *j,uint32_t session,
                 uint32_t seq,uint64_t frame,uint64_t stamp,uint64_t now){
    widac_packet_view_t p=packet(session,seq,frame,stamp);
    bool ok=widac_adaptive_playout_push(a,j,&p,now);invariant(a,j);return ok;
}
static void basics(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,false,5);CHECK(!widac_adaptive_playout_healthy(&a));
    CHECK(push(&a,&j,1,100,24000,1,2000));
    CHECK(!push(&a,&j,1,100,24000,1,2001));
    CHECK(!push(&a,&j,1,101,24241,5001,7000));
    CHECK(push(&a,&j,1,102,24480,10001,12000));
    a.urgent=true;
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,13000));
    CHECK(info.sequence==100&&!info.concealed);CHECK(memcmp(out,pcm,sizeof(out))==0);
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,18000));
    CHECK(info.sequence==101&&info.concealed);
    for(unsigned k=0;k<sizeof(out);++k)CHECK(out[k]==0);
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,23000));
    CHECK(info.sequence==102&&!info.concealed);
    CHECK(!widac_adaptive_playout_pop(&a,&j,out,&info,28000));
    CHECK(j.missing_packets==1);invariant(&a,&j);
    CHECK(push(&a,&j,2,0,0,100,30000));
    CHECK(!push(&a,&j,1,103,24720,15001,31000));
    CHECK(j.session_id==2&&j.session_resets==1);CHECK(a.metrics.rejected_retired_session==1);
    widac_adaptive_playout_reset(&a,&j,32000);CHECK(a.metrics.discarded_lifecycle_packets==1);
    CHECK(push(&a,&j,2,1,240,5100,33000));invariant(&a,&j);
}
static void reorder_and_wrap(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,false,5);
    CHECK(push(&a,&j,1,UINT32_MAX,UINT64_MAX-239,UINT64_MAX-5000,UINT64_MAX-3000));
    CHECK(push(&a,&j,1,UINT32_MAX-1,UINT64_MAX-479,UINT64_MAX-10000,UINT64_MAX-2000));
    CHECK(push(&a,&j,1,0,0,UINT64_MAX,1000));
    CHECK(push(&a,&j,1,1,240,4999,7000));CHECK(a.metrics.accepted_reordered==1);
    uint32_t wanted=UINT32_MAX-1;
    for(unsigned k=0;k<4;++k){
        CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,10000+5000*k));
        CHECK(info.sequence==wanted++&&!info.concealed);invariant(&a,&j);
    }
    CHECK(j.missing_packets==0);
    init(&a,&j,false,40);
    for(unsigned k=0;k<16;++k)CHECK(push(&a,&j,1,100+k,24000+240*k,1+5000*k,2000+5000*k));
    CHECK(!push(&a,&j,1,99,23760,0,80000));
    CHECK(j.expected_sequence==100);invariant(&a,&j);
}
static void resync_and_reprime(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,false,5);
    CHECK(push(&a,&j,1,0,0,0,2000));CHECK(push(&a,&j,1,1,240,5000,7000));
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,8000));
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,13000));
    CHECK(widac_adaptive_playout_budget(&a,&j,0,1200,100000)==0);
    CHECK(!j.primed&&a.metrics.rebuffer_events==1);
    CHECK(push(&a,&j,1,3,720,15000,102000));
    for(unsigned k=4;k<9;++k)CHECK(push(&a,&j,1,k,k*240,k*5000,102000+(k-3)*5000));
    CHECK(widac_adaptive_playout_budget(&a,&j,0,1200,130000)==2);
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,130000));
    CHECK(info.sequence==2&&info.concealed);invariant(&a,&j);
    init(&a,&j,true,10);
    CHECK(push(&a,&j,1,0,0,0,1000));CHECK(push(&a,&j,1,1,240,5000,6000));
    CHECK(push(&a,&j,1,100,24000,500000,501000));
    CHECK(a.metrics.discarded_resync_packets==2);
    CHECK(a.metrics.inferred_resync_missing_packets==98);
    CHECK(a.metrics.generated_gap_packets==0);
    CHECK(j.expected_sequence==100&&j.queued==1);invariant(&a,&j);
}
static void gap_repair(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,false,5);
    CHECK(push(&a,&j,1,0,0,0,2000));CHECK(push(&a,&j,1,2,480,10000,12000));
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,13000));a.urgent=false;
    CHECK(!widac_adaptive_playout_pop(&a,&j,out,&info,14000));
    CHECK(push(&a,&j,1,1,240,5000,16000));
    CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,18000));
    CHECK(!info.concealed&&j.missing_packets==0);invariant(&a,&j);
}
static void quantile_reordering(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,true,5);
    /* Hold one packet while newer packets arrive. The accepted delayed packet
     * must be included, even though it cannot advance the rate clock anchor. */
    for(unsigned cycle=0;cycle<10;++cycle){
        uint32_t b=cycle*8;
        for(unsigned k=0;k<8;++k){
            unsigned offset=k==6?7:k==7?6:k;
            uint32_t seq=b+offset;uint64_t now=(uint64_t)(b+k)*5000+2000;
            CHECK(push(&a,&j,1,seq,(uint64_t)seq*240,(uint64_t)seq*5000,now));
        }
        a.urgent=true;
        for(unsigned k=0;k<8;++k)CHECK(widac_adaptive_playout_pop(&a,&j,out,&info,(uint64_t)(b+8)*5000+2000));
    }
    CHECK(a.metrics.accepted_reordered==10);
    CHECK(a.transit_spread_us>=10000u);
    CHECK(a.reserve_packets>=3u);invariant(&a,&j);
}
static uint32_t rng=0x64a2bd91u;
static uint32_t random32(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static void fault_fuzz(void){
    widac_adaptive_playout_t a;widac_jitter_t j;widac_playout_info_t info;
    init(&a,&j,true,5);
    uint32_t seq=UINT32_MAX-4000,session=1;uint64_t source=UINT64_MAX-960239;
    uint64_t now=UINT64_MAX-50000000u;
    for(unsigned n=0;n<200000;++n){
        unsigned r=random32()%100;now+=1000+random32()%5000;
        if(r<60){
            uint32_t back=random32()%12,s=seq-(r<12?back:0);
            uint64_t f=source-(r<12?(uint64_t)back*240:0);
            push(&a,&j,session,s,f,now-2000,now);
            if(r>=12){++seq;source+=240;}
        }else if(r<97){
            unsigned b=widac_adaptive_playout_budget(&a,&j,random32()%4097,1200,now);
            CHECK(b<=2);
            for(unsigned k=0;k<b;++k)widac_adaptive_playout_pop(&a,&j,out,&info,now);
        }else if(r==97){++session;seq=0;source=0;}
        else if(r==98){seq+=20;source+=4800;}
        else widac_adaptive_playout_reset(&a,&j,now);
        invariant(&a,&j);
    }
}
static void budgets(void){
    widac_adaptive_playout_t a;widac_jitter_t j;
    init(&a,&j,true,5);j.have_session=true;j.primed=true;
    for(unsigned q=0;q<=16;++q)for(unsigned used=0;used<=4096;++used){
        j.queued=(uint8_t)q;
        unsigned b=widac_adaptive_playout_budget(&a,&j,used,1200,1000000);
        CHECK(b<=2);CHECK(b*240u<=4096u-used);if(used<1200u)CHECK(b>0);
    }
    CHECK(widac_adaptive_playout_budget(&a,&j,4097,1200,1000000)==0);
    CHECK(widac_adaptive_playout_budget(&a,&j,0,4096,1000000)==0);
}

static void guarded_budgets(void){
    widac_adaptive_playout_t a;widac_jitter_t j;
    for(unsigned reserve=1;reserve<=8;reserve*=2){
        init(&a,&j,false,reserve*5u);
        a.config.reserve_guard=true;j.have_session=true;j.primed=true;
        for(unsigned q=0;q<=16;++q)for(unsigned used=0;used<=4096;++used){
            j.queued=(uint8_t)q;
            unsigned b=widac_adaptive_playout_budget(&a,&j,used,1200,1000000);
            CHECK(b<=2);CHECK(b*240u<=4096u-used);
            if(used<720u)CHECK(b==2u);
            if(q<=reserve&&used>=720u)CHECK(b==0u);
        }
    }
}
int main(void){
    for(unsigned k=0;k<sizeof(pcm);++k)pcm[k]=(uint8_t)(k*73+11);
    basics();reorder_and_wrap();resync_and_reprime();gap_repair();
    quantile_reordering();fault_fuzz();budgets();guarded_budgets();
    printf("{\"test\":\"adaptive_transport_boundaries\",\"checks\":%u,\"controller_bytes\":%zu,\"jitter_bytes\":%zu,\"status\":\"PASS\"}\n",
        checks,sizeof(widac_adaptive_playout_t),sizeof(widac_jitter_t));
    return 0;
}
