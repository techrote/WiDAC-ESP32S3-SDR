#include "widac_jitter.h"

#include <limits.h>
#include <string.h>

static int32_t delta(uint32_t a,uint32_t b) { return (int32_t)(a-b); }

void widac_jitter_init(widac_jitter_t *j) { if(j) memset(j,0,sizeof(*j)); }

static void reset_session(widac_jitter_t *j,uint32_t session,uint32_t seq,uint64_t frame) {
    uint32_t resets=j->session_resets+(j->have_session?1u:0u);
    memset(j->slots,0,sizeof(j->slots));
    j->have_session=true; j->primed=false; j->session_id=session;
    j->expected_sequence=seq; j->expected_frame=frame; j->queued=0; j->session_resets=resets;
}

bool widac_jitter_push(widac_jitter_t *j,const widac_packet_view_t *p) {
    if(!j||!p||!p->pcm||p->frames!=WIDAC_PACKET_FRAMES||
       p->pcm_bytes!=WIDAC_PACKET_PCM_BYTES) return false;
    if(!j->have_session||p->session_id!=j->session_id)
        reset_session(j,p->session_id,p->sequence,p->first_frame);
    int32_t d=delta(p->sequence,j->expected_sequence);
    if(!j->primed&&d<0&&d>-(int32_t)WIDAC_JITTER_SLOTS) {
        j->expected_sequence=p->sequence; j->expected_frame=p->first_frame; d=0;
    }
    if(d<0) { j->stale_packets++; return false; }
    if((uint32_t)d>=WIDAC_JITTER_SLOTS) { j->future_packets++; return false; }
    widac_jitter_slot_t *s=&j->slots[p->sequence%WIDAC_JITTER_SLOTS];
    if(s->valid) {
        if(s->sequence==p->sequence) { j->duplicate_packets++; return false; }
        if(delta(s->sequence,j->expected_sequence)>=0) { j->future_packets++; return false; }
        s->valid=false; if(j->queued) j->queued--;
    }
    s->valid=true; s->sequence=p->sequence; s->first_frame=p->first_frame;
    memcpy(s->pcm,p->pcm,WIDAC_PACKET_PCM_BYTES); j->queued++; j->accepted_packets++;
    return true;
}

static bool select_earliest(widac_jitter_t *j) {
    bool found=false; uint32_t seq=0; uint64_t frame=0;
    for(unsigned n=0;n<WIDAC_JITTER_SLOTS;++n) if(j->slots[n].valid) {
        if(!found||delta(j->slots[n].sequence,seq)<0) {
            seq=j->slots[n].sequence; frame=j->slots[n].first_frame; found=true;
        }
    }
    if(found) { j->expected_sequence=seq; j->expected_frame=frame; }
    return found;
}

bool widac_jitter_pop(widac_jitter_t *j,uint8_t *pcm,widac_playout_info_t *info) {
    if(!j||!pcm||!info) return false;
    if(!j->primed) {
        if(j->queued<WIDAC_JITTER_PRIME_PACKETS||!select_earliest(j)) return false;
        j->primed=true;
    }
    info->sequence=j->expected_sequence; info->first_frame=j->expected_frame; info->concealed=false;
    widac_jitter_slot_t *s=&j->slots[j->expected_sequence%WIDAC_JITTER_SLOTS];
    if(s->valid&&s->sequence==j->expected_sequence) {
        if(s->first_frame!=j->expected_frame) {
            j->frame_discontinuities++; info->first_frame=s->first_frame;
        }
        memcpy(pcm,s->pcm,WIDAC_PACKET_PCM_BYTES);
        j->expected_frame=s->first_frame+WIDAC_PACKET_FRAMES;
        s->valid=false; if(j->queued) j->queued--; j->expected_sequence++;
        return true;
    }
    if(j->queued<WIDAC_JITTER_PRIME_PACKETS) return false;
    bool has_future=false; int32_t nearest=INT32_MAX;
    for(unsigned n=0;n<WIDAC_JITTER_SLOTS;++n) if(j->slots[n].valid) {
        int32_t d=delta(j->slots[n].sequence,j->expected_sequence);
        if(d>0&&d<nearest) { nearest=d; has_future=true; }
    }
    if(!has_future) return false;
    memset(pcm,0,WIDAC_PACKET_PCM_BYTES);
    j->expected_sequence++; j->expected_frame+=WIDAC_PACKET_FRAMES;
    j->missing_packets++; info->concealed=true;
    return true;
}
