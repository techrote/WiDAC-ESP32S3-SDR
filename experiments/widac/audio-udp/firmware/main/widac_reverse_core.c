#include "widac_reverse_core.h"
#include "widac_clock_candidate.h"
#include <string.h>
static void observe(widac_reverse_core_t *c) {
    uint32_t n=widac_frame_ring_used(c->ring);
    if(n>c->stats.ring_max_frames)c->stats.ring_max_frames=n;
    if(c->jitter&&c->jitter->queued>c->stats.jitter_max_packets)c->stats.jitter_max_packets=c->jitter->queued;
    c->stats.correction_ppm=c->asrc.correction_ppm;
}
static void discard(widac_reverse_core_t *c) {
    c->stats.ring_discarded_frames+=widac_frame_ring_used(c->ring);
    widac_frame_ring_keep_latest(c->ring,0);
    memset(&c->asrc,0,sizeof(c->asrc));
}
bool widac_reverse_core_init(widac_reverse_core_t *c,bool sender,widac_frame_ring_t *r,widac_jitter_t *j) {
    if(!c||!r||(!sender&&!j))return false;
    memset(c,0,sizeof(*c));c->sender=sender;c->ring=r;c->jitter=sender?NULL:j;
    widac_frame_ring_init(r);
    if(!sender) {
        widac_jitter_init(j);
        widac_adaptive_playout_config_t cfg=widac_adaptive_playout_defaults(false,10);
        cfg.reserve_guard=true; /* Preserve the finite reverse queue reserve above safety floor. */
        if(!widac_adaptive_playout_init(&c->playout,&cfg))return false;
    }
    return true;
}
void widac_reverse_core_reset(widac_reverse_core_t *c,uint32_t epoch,uint32_t session,bool active,uint64_t now) {
    if(!c||!c->ring)return;
    discard(c);
    if(c->jitter)widac_adaptive_playout_reset(&c->playout,c->jitter,now);
    c->epoch=epoch;c->session=session;c->sequence=0;c->first_frame=0;
    c->active=active;c->next_service_us=now+5000u;c->stats.epoch_resets++;
    observe(c);
}
uint32_t widac_reverse_core_write(widac_reverse_core_t *c,const int16_t *pcm,uint32_t n) {
    if(!c||!c->sender||!pcm||n>WIDAC_REVERSE_MAX_CALLBACK_FRAMES)return 0;
    c->stats.usb_input_frames+=n;
    uint32_t accepted=c->active?widac_frame_ring_write(c->ring,pcm,n):0;
    c->stats.usb_input_rejected_frames+=n-accepted;
    c->stats.ring_written_frames+=accepted;observe(c);return accepted;
}
size_t widac_reverse_core_packet(widac_reverse_core_t *c,uint8_t *wire,size_t capacity,uint64_t now) {
    if(!c||!c->sender||!c->active||!wire||capacity<WIDAC_PACKET_BYTES)return 0;
    int16_t samples[WIDAC_PACKET_FRAMES*2u];
    uint8_t pcm[WIDAC_PACKET_PCM_BYTES];
    uint32_t missing=0,before=widac_frame_ring_used(c->ring);
    bool primed=c->asrc.primed;
    widac_frame_ring_read_asrc_v2(c->ring,&c->asrc,samples,WIDAC_PACKET_FRAMES,WIDAC_REVERSE_SOURCE_TARGET,&missing);
    c->stats.ring_consumed_frames+=before-widac_frame_ring_used(c->ring);
    if(primed)c->stats.tx_source_underflow_frames+=missing;
    else c->stats.tx_priming_zero_frames+=missing;
    for(unsigned i=0;i<WIDAC_PACKET_FRAMES*2u;i++) {
        uint16_t v=(uint16_t)samples[i];pcm[2u*i]=(uint8_t)v;pcm[2u*i+1u]=(uint8_t)(v>>8);
    }
    size_t written=widac_packet_encode(wire,capacity,c->session,c->sequence,c->first_frame,now,pcm,WIDAC_PACKET_FRAMES);
    if(written) {c->sequence++;c->first_frame+=WIDAC_PACKET_FRAMES;c->stats.tx_packets_built++;}
    observe(c);return written;
}
unsigned widac_reverse_core_accept(widac_reverse_core_t *c,const widac_packet_view_t *p,uint64_t now) {
    if(!c||c->sender||!p)return 0;
    c->stats.rx_packets_seen++;
    bool had=c->jitter->have_session;uint32_t old=c->jitter->session_id;
    bool ok=widac_adaptive_playout_push(&c->playout,c->jitter,p,now);
    if(!ok){c->stats.rx_packets_rejected++;observe(c);return 0;}
    c->stats.rx_packets_accepted++;
    if(had&&old!=c->jitter->session_id) {
        discard(c);c->stats.source_session_resets++;
        c->next_service_us=now+5000u;observe(c);return 2;
    }
    observe(c);return 1;
}
unsigned widac_reverse_core_service(widac_reverse_core_t *c,uint64_t now) {
    if(!c||c->sender||(now-c->next_service_us)>=UINT64_C(0x8000000000000000))return 0;
    if(now-c->next_service_us>10000u){c->stats.service_deadline_misses++;c->next_service_us=now;}
    c->next_service_us+=5000u;
    unsigned budget=widac_adaptive_playout_budget(&c->playout,c->jitter,widac_frame_ring_used(c->ring),WIDAC_REVERSE_RING_TARGET,now);
    if(budget>2u)budget=2u;
    unsigned done=0;
    for(unsigned k=0;k<budget;k++) {
        uint8_t pcm[WIDAC_PACKET_PCM_BYTES];int16_t samples[WIDAC_PACKET_FRAMES*2u];
        widac_playout_info_t info;
        if(!widac_adaptive_playout_pop(&c->playout,c->jitter,pcm,&info,now))break;
        for(unsigned i=0;i<WIDAC_PACKET_FRAMES*2u;i++)samples[i]=(int16_t)((uint16_t)pcm[2u*i]|((uint16_t)pcm[2u*i+1u]<<8));
        if(info.concealed)c->stats.rx_generated_gap_packets++;else c->stats.rx_original_packets_played++;
        uint32_t n=widac_frame_ring_write(c->ring,samples,WIDAC_PACKET_FRAMES);
        c->stats.ring_written_frames+=n;c->stats.rx_ring_drop_frames+=WIDAC_PACKET_FRAMES-n;done++;
        if(!c->active) {
            uint32_t used=widac_frame_ring_used(c->ring),keep=WIDAC_REVERSE_RING_TARGET+480u;
            if(used>keep){widac_frame_ring_keep_latest(c->ring,keep);c->stats.ring_discarded_frames+=used-keep;}
        }
    }
    observe(c);return done;
}
uint32_t widac_reverse_core_capture(widac_reverse_core_t *c,int16_t *pcm,uint32_t n) {
    if(!c||c->sender||!pcm||n>WIDAC_REVERSE_MAX_CALLBACK_FRAMES)return 0;
    c->stats.capture_frames+=n;
    if(!c->active) {
        memset(pcm,0,(size_t)n*4u);c->stats.capture_inactive_zero_frames+=n;return 0;
    }
    uint32_t missing=0,before=widac_frame_ring_used(c->ring);bool primed=c->asrc.primed;
    uint32_t supported=widac_frame_ring_read_asrc_v2(c->ring,&c->asrc,pcm,n,WIDAC_REVERSE_RING_TARGET,&missing);
    c->stats.ring_consumed_frames+=before-widac_frame_ring_used(c->ring);
    c->stats.capture_ring_supported_frames+=supported;
    if(primed)c->stats.capture_hard_zero_frames+=missing;else c->stats.capture_priming_zero_frames+=missing;
    observe(c);return supported;
}
bool widac_reverse_core_accounting(const widac_reverse_core_t *c) {
    if(!c||!c->ring)return false;
    if(c->stats.ring_written_frames!=c->stats.ring_consumed_frames+c->stats.ring_discarded_frames+widac_frame_ring_used(c->ring))return false;
    if(c->sender)return c->stats.usb_input_frames==c->stats.ring_written_frames+c->stats.usb_input_rejected_frames;
    const widac_adaptive_playout_metrics_t *m=&c->playout.metrics;
    if(c->stats.rx_packets_accepted!=c->stats.rx_original_packets_played+c->jitter->queued+
        m->discarded_session_packets+m->discarded_resync_packets+m->discarded_lifecycle_packets)return false;
    if(c->stats.rx_original_packets_played!=m->delivered_original_packets||
        c->stats.rx_generated_gap_packets!=m->generated_gap_packets)return false;
    if((uint32_t)(m->generated_gap_packets+m->inferred_resync_missing_packets)!=c->jitter->missing_packets)return false;
    return c->stats.capture_frames==c->stats.capture_ring_supported_frames+c->stats.capture_priming_zero_frames+c->stats.capture_hard_zero_frames+c->stats.capture_inactive_zero_frames
        &&c->stats.rx_packets_seen==c->stats.rx_packets_accepted+c->stats.rx_packets_rejected
        &&(c->stats.rx_original_packets_played+c->stats.rx_generated_gap_packets)*WIDAC_PACKET_FRAMES==c->stats.ring_written_frames+c->stats.rx_ring_drop_frames;
}
