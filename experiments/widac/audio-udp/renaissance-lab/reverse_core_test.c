/* Actual reverse core, real v1 packets and two interleaved independent lanes.
 * This is a host ownership/fault experiment, not a radio/full-duplex pass. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../firmware/main/widac_reverse_core.h"
static uint64_t checks;
#define CHECK(x) do {++checks;if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);abort();}} while(0)
typedef struct {
    widac_reverse_core_t tx,rx;
    widac_frame_ring_t txring,rxring;
    widac_jitter_t jitter;
    uint8_t held[WIDAC_PACKET_BYTES];
    bool have_held;
    uint64_t losses,duplicates,reordered;
    double next_input,next_output,next_wire;
} lane_t;
static lane_t lanes[2];
static void samples(int16_t *out,unsigned n,uint32_t seed) {
    for(unsigned i=0;i<n;i++){int16_t v=(int16_t)(((seed+i)*37u)%22001u-11000);out[2*i]=v;out[2*i+1]=(int16_t)-v;}
}
static void deliver(lane_t *l,const uint8_t *wire,uint64_t now) {
    widac_packet_view_t packet;CHECK(widac_packet_decode(wire,WIDAC_PACKET_BYTES,&packet));
    (void)widac_reverse_core_accept(&l->rx,&packet,now);
}
static void check_lane(lane_t *l) {
    CHECK(widac_reverse_core_accounting(&l->tx));
    CHECK(widac_reverse_core_accounting(&l->rx));
    CHECK(widac_frame_ring_used(&l->txring)<=4096);
    CHECK(widac_frame_ring_used(&l->rxring)<=4096);
    CHECK(l->jitter.queued<=WIDAC_JITTER_SLOTS);
}
static void campaign(unsigned scenario,unsigned seconds) {
    memset(lanes,0,sizeof(lanes));
    uint64_t origin=scenario==2?UINT64_MAX-UINT64_C(2000000):0;
    for(unsigned d=0;d<2;d++){
        lane_t *l=&lanes[d];
        CHECK(widac_reverse_core_init(&l->tx,true,&l->txring,NULL));
        CHECK(widac_reverse_core_init(&l->rx,false,&l->rxring,&l->jitter));
        widac_reverse_core_reset(&l->tx,1,100+d,true,origin);
        widac_reverse_core_reset(&l->rx,1,0,scenario==3,origin);
        l->next_output=250000; /* Source-only prewarm; actual capture activation resets its epoch. */
        if(scenario==2){l->tx.sequence=UINT32_MAX-3u;l->tx.first_frame=UINT64_MAX-1439u;}
    }
    for(uint64_t elapsed=0;elapsed<(uint64_t)seconds*1000000u;elapsed+=1000u){
        uint64_t now=origin+elapsed;
        for(unsigned d=0;d<2;d++){
            lane_t *l=&lanes[d];int16_t pcm[960];uint8_t wire[WIDAC_PACKET_BYTES];
            if(elapsed==250000u&&scenario!=3)widac_reverse_core_reset(&l->rx,2,0,true,now);
            double rate=scenario==2?(d?0.9997:1.0003):1.0;
            if((double)elapsed>=l->next_input){
                l->next_input+=10000.0/rate;samples(pcm,480,(uint32_t)elapsed+d*71u);
                /* A deliberate source service interruption retains input-missing evidence. */
                if(!(scenario==1&&elapsed>=8000000&&elapsed<8030000))
                    (void)widac_reverse_core_write(&l->tx,pcm,480);
            }
            if((double)elapsed>=l->next_wire){
                l->next_wire+=5000.0;
                size_t n=widac_reverse_core_packet(&l->tx,wire,sizeof(wire),now);CHECK(n==sizeof(wire));
                uint32_t sequence=l->tx.sequence-1u;
                if(scenario==1&&sequence%137u==80u)l->losses++;
                else if(scenario==1&&sequence%113u==40u&&!l->have_held){
                    memcpy(l->held,wire,sizeof(wire));l->have_held=true;l->reordered++;
                }else{
                    deliver(l,wire,now);
                    if(scenario==1&&sequence%67u==32u){deliver(l,wire,now);l->duplicates++;}
                    if(l->have_held){deliver(l,l->held,now);l->have_held=false;}
                }
            }
            if(!(scenario==1&&elapsed>=12000000&&elapsed<12020000))
                CHECK(widac_reverse_core_service(&l->rx,now)<=2u);
            if((double)elapsed>=l->next_output){
                l->next_output+=10000.0/(scenario==2?(d?1.0002:0.9998):1.0);
                uint32_t supported=widac_reverse_core_capture(&l->rx,pcm,480);CHECK(supported<=480);
                for(unsigned i=0;i<480;i++)CHECK(abs((int)pcm[2*i]+pcm[2*i+1])<=2);
            }
            if(scenario==1&&elapsed==16000000){
                widac_reverse_core_reset(&l->tx,2,900+d,true,now); /* Sender restart. */
            }
            if(scenario==1&&elapsed==20000000){
                widac_reverse_core_reset(&l->rx,3,0,false,now);
            }
            if(scenario==1&&elapsed==20020000){
                widac_reverse_core_reset(&l->rx,4,0,true,now);
            }
            check_lane(l);
        }
    }
    for(unsigned d=0;d<2;d++){
        lane_t *l=&lanes[d];check_lane(l);
        printf("REVERSE_CASE {\"scenario\":%u,\"lane\":%u,\"seconds\":%u,\"capture_frames\":%llu,\"hard_zero_frames\":%llu,\"priming_zero_frames\":%llu,\"inactive_zero_frames\":%llu,\"generated_gap_packets\":%llu,\"resync_missing_packets\":%llu,\"injected_loss\":%llu,\"injected_duplicates\":%llu,\"injected_reordering\":%llu,\"ring_drop_frames\":%llu,\"source_underflow_frames\":%llu,\"ownership\":\"PASS\",\"physical_execution\":false}\n",
            scenario,d,seconds,(unsigned long long)l->rx.stats.capture_frames,
            (unsigned long long)l->rx.stats.capture_hard_zero_frames,
            (unsigned long long)l->rx.stats.capture_priming_zero_frames,
            (unsigned long long)l->rx.stats.capture_inactive_zero_frames,
            (unsigned long long)l->rx.stats.rx_generated_gap_packets,
            (unsigned long long)l->rx.playout.metrics.inferred_resync_missing_packets,
            (unsigned long long)l->losses,(unsigned long long)l->duplicates,
            (unsigned long long)l->reordered,(unsigned long long)l->rx.stats.rx_ring_drop_frames,
            (unsigned long long)l->tx.stats.tx_source_underflow_frames);
    }
}

static void boundaries(void) {
    lane_t *l=&lanes[0];memset(l,0,sizeof(*l));
    CHECK(!widac_reverse_core_init(NULL,true,&l->txring,NULL));
    CHECK(!widac_reverse_core_init(&l->rx,false,&l->rxring,NULL));
    CHECK(widac_reverse_core_init(&l->tx,true,&l->txring,NULL));
    CHECK(widac_reverse_core_init(&l->rx,false,&l->rxring,&l->jitter));
    uint64_t start=UINT64_MAX-2000u;
    widac_reverse_core_reset(&l->tx,1,123,false,start);
    widac_reverse_core_reset(&l->rx,1,0,true,start);
    int16_t pcm[2048];samples(pcm,1024,33);
    CHECK(widac_reverse_core_write(&l->tx,pcm,480)==0);
    CHECK(l->tx.stats.usb_input_rejected_frames==480);
    CHECK(widac_reverse_core_capture(&l->rx,pcm,480)==0);
    CHECK(l->rx.stats.capture_priming_zero_frames==480);
    CHECK(widac_reverse_core_capture(&l->rx,pcm,1025)==0);
    CHECK(l->rx.stats.capture_frames==480);
    uint64_t deadline=l->rx.next_service_us;
    CHECK(widac_reverse_core_service(&l->rx,start+1000u)==0);
    CHECK(l->rx.next_service_us==deadline);
    CHECK(widac_reverse_core_service(&l->rx,start+5000u)==0);
    CHECK(l->rx.next_service_us==deadline+5000u);
    widac_reverse_core_reset(&l->tx,2,124,true,start+6000u);
    samples(pcm,1024,44);CHECK(widac_reverse_core_write(&l->tx,pcm,1024)==1024);
    uint8_t wire[WIDAC_PACKET_BYTES];widac_packet_view_t packet;
    CHECK(widac_reverse_core_packet(&l->tx,wire,sizeof(wire)-1u,start)==0);
    CHECK(widac_reverse_core_packet(&l->tx,wire,sizeof(wire),start)==sizeof(wire));
    CHECK(widac_packet_decode(wire,sizeof(wire),&packet));
    CHECK(widac_reverse_core_accept(&l->rx,&packet,start)==1);
    CHECK(widac_reverse_core_accept(&l->rx,&packet,start)==0);
    uint8_t old[WIDAC_PACKET_BYTES];memcpy(old,wire,sizeof(old));
    widac_reverse_core_reset(&l->tx,3,125,true,start+7000u);
    CHECK(widac_reverse_core_packet(&l->tx,wire,sizeof(wire),start+7000u)==sizeof(wire));
    CHECK(widac_packet_decode(wire,sizeof(wire),&packet));
    CHECK(widac_reverse_core_accept(&l->rx,&packet,start+7000u)==2);
    CHECK(widac_packet_decode(old,sizeof(old),&packet));
    CHECK(widac_reverse_core_accept(&l->rx,&packet,start+8000u)==0);
    wire[WIDAC_PACKET_BYTES-1u]^=1u;CHECK(!widac_packet_decode(wire,sizeof(wire),&packet));
    check_lane(l);
    widac_reverse_core_reset(&l->rx,9,0,false,start+9000u);
    CHECK(widac_reverse_core_capture(&l->rx,pcm,480)==0);
    CHECK(l->rx.stats.capture_inactive_zero_frames==480);
    check_lane(l);
}
int main(void) {
    boundaries();
    for(unsigned scenario=0;scenario<4;scenario++)campaign(scenario,30);
    printf("REVERSE_BOUNDARY {\"assertions\":%llu,\"status\":\"PASS-scoped-host\",\"lanes\":2,\"physical_execution\":false,\"full_duplex_qualified\":false}\n",(unsigned long long)checks);
    return 0;
}
