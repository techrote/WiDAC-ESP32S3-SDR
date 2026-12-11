#include "widac_adaptive_playout.h"
#include "widac_frame_ring.h"
#include <limits.h>
#include <string.h>
#define PACKET_US 5000u
#define RECOVERY_QUIET_US 200000u
static int32_t sequence_delta(uint32_t a,uint32_t b) {
    uint32_t d=a-b;
    return d<=INT32_MAX?(int32_t)d:-(int32_t)(UINT32_MAX-d)-1;
}
static bool elapsed(uint64_t now,uint64_t then,uint64_t interval) {
    uint64_t d=now-then;
    return d<(UINT64_C(1)<<63)&&d>=interval;
}
static uint32_t bounded_age(uint64_t now,uint64_t then) {
    uint64_t d=now-then; return d>UINT32_MAX?UINT32_MAX:(uint32_t)d;
}
static unsigned min_u(unsigned a,unsigned b) {return a<b?a:b;}
static void set_state(widac_adaptive_playout_t *a,widac_adaptive_playout_state_t s) {
    if(a->state!=s){a->state=s;++a->metrics.state_changes;}
}
static void disturb(widac_adaptive_playout_t *a,uint64_t now) {
    a->last_disturbance_us=now;a->recovery_valid_packets=0;
    set_state(a,WIDAC_AP_DISTURBED);
}
static void clear_window(widac_jitter_t *j) {
    for(unsigned k=0;k<WIDAC_JITTER_SLOTS;++k)j->slots[k].valid=false;
    j->queued=0;j->primed=false;
}
static void clear_timing(widac_adaptive_playout_t *a) {
    a->have_arrival=false;a->have_forward_timestamp=false;a->gap_waiting=false;
    a->delay_count=0;a->delay_next=0;a->quantile_countdown=0;
    a->relative_transit_us=0;a->transit_spread_us=0;
    a->estimated_reserve_packets=a->config.min_reserve_packets;
}
static bool config_valid(const widac_adaptive_playout_config_t *c) {
    return c&&c->min_reserve_packets>=1u&&c->max_reserve_packets<=12u&&
        c->min_reserve_packets<=c->max_reserve_packets&&c->gap_wait_us<=40000u&&
        c->stable_decay_us>=1000000u&&c->stable_decay_us<=60000000u&&
        c->outage_us>=20000u&&c->outage_us<=1000000u&&c->margin_us<=10000u;
}
widac_adaptive_playout_config_t widac_adaptive_playout_defaults(bool adaptive,unsigned ms) {
    unsigned p=ms/5u+(ms%5u!=0u);if(p<1u)p=1u;if(p>8u)p=8u;
    widac_adaptive_playout_config_t c={.adaptive=adaptive,.min_reserve_packets=(uint8_t)p,
        .max_reserve_packets=adaptive?8u:(uint8_t)p,.gap_wait_us=10000u,
        .stable_decay_us=5000000u,.outage_us=50000u,.margin_us=1000u};
    return c;
}
bool widac_adaptive_playout_init(widac_adaptive_playout_t *a,
                                 const widac_adaptive_playout_config_t *c) {
    if(!a)return false;
    bool ok=config_valid(c);memset(a,0,sizeof(*a));
    a->config=ok?*c:widac_adaptive_playout_defaults(false,10u);
    a->reserve_packets=a->config.min_reserve_packets;
    a->estimated_reserve_packets=a->reserve_packets;
    a->prime_requirement_packets=(uint8_t)(a->reserve_packets+1u);
    a->metrics.residence_min_us=UINT32_MAX;a->state=WIDAC_AP_STARTUP;
    return ok;
}
void widac_adaptive_playout_reset(widac_adaptive_playout_t *a,widac_jitter_t *j,uint64_t now) {
    if(!a||!j)return;
    a->metrics.discarded_lifecycle_packets+=j->queued;
    clear_window(j);j->have_session=false;clear_timing(a);
    a->reserve_packets=a->config.min_reserve_packets;
    a->prime_requirement_packets=(uint8_t)(a->reserve_packets+1u);
    a->have_decay_time=false;a->last_disturbance_us=now;a->recovery_valid_packets=0;
    set_state(a,WIDAC_AP_STARTUP);
}
static bool retired(const widac_adaptive_playout_t *a,uint32_t id) {
    for(unsigned k=0;k<a->retired_count;++k)if(a->retired_sessions[k]==id)return true;
    return false;
}
static void retire(widac_adaptive_playout_t *a,uint32_t id) {
    if(retired(a,id))return;
    a->retired_sessions[a->retired_next]=id;
    a->retired_next=(uint8_t)((a->retired_next+1u)%WIDAC_AP_RETIRED_SESSIONS);
    if(a->retired_count<WIDAC_AP_RETIRED_SESSIONS)++a->retired_count;
}
static void new_session(widac_adaptive_playout_t *a,widac_jitter_t *j,
                        const widac_packet_view_t *p,uint64_t now) {
    bool old=j->have_session;
    if(old){retire(a,j->session_id);++j->session_resets;
        a->metrics.discarded_session_packets+=j->queued;}
    clear_window(j);clear_timing(a);
    j->have_session=true;j->session_id=p->session_id;
    j->expected_sequence=p->sequence;j->expected_frame=p->first_frame;
    a->last_disturbance_us=now;a->recovery_valid_packets=0;
    a->last_decay_us=now;a->have_decay_time=true;
    set_state(a,old?WIDAC_AP_RECOVERING:WIDAC_AP_PRIMING);
}
static void raise_target(widac_adaptive_playout_t *a,unsigned desired,uint64_t now) {
    if(!a->config.adaptive)return;
    desired=min_u(desired,a->config.max_reserve_packets);
    if(desired>a->reserve_packets){
        a->reserve_packets=(uint8_t)desired;++a->metrics.target_increases;
        ++a->metrics.target_changes;a->last_decay_us=now;a->have_decay_time=true;
        a->last_disturbance_us=now;a->recovery_valid_packets=0;
        if(a->state==WIDAC_AP_ACTIVE)set_state(a,WIDAC_AP_RECOVERING);
    }
}
static void update_quantile(widac_adaptive_playout_t *a,uint64_t now) {
    if(a->delay_count<8u)return;
    int32_t sorted[WIDAC_AP_DELAY_SAMPLES];
    for(unsigned k=0;k<a->delay_count;++k){
        unsigned i=k;int32_t x=a->transit_samples[k];
        while(i&&sorted[i-1u]>x){sorted[i]=sorted[i-1u];--i;}
        sorted[i]=x;
    }
    unsigned rank=(a->delay_count*95u+99u)/100u-1u;
    int64_t spread=(int64_t)sorted[rank]-sorted[0];
    a->transit_spread_us=spread>UINT32_MAX?UINT32_MAX:(uint32_t)spread;
    uint64_t estimate=((uint64_t)a->transit_spread_us+a->config.margin_us+PACKET_US-1u)/PACKET_US;
    unsigned desired=estimate>a->config.max_reserve_packets?a->config.max_reserve_packets:(unsigned)estimate;
    if(desired<a->config.min_reserve_packets)desired=a->config.min_reserve_packets;
    a->estimated_reserve_packets=(uint8_t)desired;
    ++a->metrics.quantile_updates;raise_target(a,desired,now);
}
static void append_transit(widac_adaptive_playout_t *a,int32_t value,uint64_t now) {
    a->transit_samples[a->delay_next]=value;
    a->delay_next=(uint8_t)((a->delay_next+1u)%WIDAC_AP_DELAY_SAMPLES);
    if(a->delay_count<WIDAC_AP_DELAY_SAMPLES)++a->delay_count;
    if(!a->quantile_countdown){update_quantile(a,now);a->quantile_countdown=7;}
    else --a->quantile_countdown;
}
/* Include accepted reordered packets in the delay distribution without moving
 * the forward clock anchor backward. No absolute clock synchronization assumed. */
static void observe_arrival(widac_adaptive_playout_t *a,const widac_packet_view_t *p,uint64_t now) {
    a->have_arrival=true;a->last_arrival_us=now;
    bool forward=!a->have_forward_timestamp||sequence_delta(p->sequence,a->latest_sequence)>0;
    int64_t relative=a->relative_transit_us;
    if(a->have_forward_timestamp){
        uint64_t ad=now-a->forward_arrival_us,raw_sd=p->sender_time_us-a->forward_sender_us;
        int64_t sd=raw_sd<=INT64_MAX?(int64_t)raw_sd:-(int64_t)(UINT64_MAX-raw_sd)-1;
        if(ad>2000000u||sd>2000000||sd< -2000000||(forward&&sd<=0)){
            ++a->metrics.timestamp_resets;
            if(!forward){++a->metrics.accepted_reordered;return;}
            a->delay_count=0;a->delay_next=0;a->relative_transit_us=0;relative=0;
        }else relative+=(int64_t)ad-sd;
    }
    if(relative>INT32_MAX/2||relative<INT32_MIN/2){
        int32_t offset=a->relative_transit_us;
        for(unsigned k=0;k<a->delay_count;++k)a->transit_samples[k]-=offset;
        relative-=offset;a->relative_transit_us=0;
    }
    append_transit(a,(int32_t)relative,now);
    if(!forward){++a->metrics.accepted_reordered;return;}
    a->relative_transit_us=(int32_t)relative;
    a->forward_arrival_us=now;a->forward_sender_us=p->sender_time_us;
    a->latest_sequence=p->sequence;a->have_forward_timestamp=true;
}
bool widac_adaptive_playout_push(widac_adaptive_playout_t *a,widac_jitter_t *j,
                                const widac_packet_view_t *p,uint64_t now) {
    if(!a||!j)return false;
    ++a->metrics.received_packets;
    if(!p||!p->pcm||p->frames!=WIDAC_PACKET_FRAMES||p->pcm_bytes!=WIDAC_PACKET_PCM_BYTES){
        ++a->metrics.rejected_invalid;return false;}
    if((!j->have_session||p->session_id!=j->session_id)&&retired(a,p->session_id)){
        ++a->metrics.rejected_retired_session;return false;}
    if(!j->have_session||p->session_id!=j->session_id)new_session(a,j,p,now);
    int32_t d=sequence_delta(p->sequence,j->expected_sequence);
    uint64_t frame=j->expected_frame+(uint64_t)((int64_t)d*(int64_t)WIDAC_PACKET_FRAMES);
    if(p->first_frame!=frame){++j->frame_discontinuities;++a->metrics.rejected_frame_index;return false;}
    if(!j->primed&&d<0&&d>-(int32_t)WIDAC_JITTER_SLOTS){
        for(unsigned k=0;k<WIDAC_JITTER_SLOTS;++k)
            if(j->slots[k].valid&&sequence_delta(j->slots[k].sequence,p->sequence)>=(int32_t)WIDAC_JITTER_SLOTS){
                ++j->stale_packets;return false;}
        j->expected_sequence=p->sequence;j->expected_frame=p->first_frame;d=0;
    }
    if(d<0){++j->stale_packets;return false;}
    if((uint32_t)d>=WIDAC_JITTER_SLOTS){
        if(j->queued>=a->reserve_packets+1u){++j->future_packets;return false;}
        uint32_t absent=(uint32_t)d-j->queued;
        j->missing_packets+=absent;++j->sequence_resyncs;
        a->metrics.inferred_resync_missing_packets+=absent;
        a->metrics.discarded_resync_packets+=j->queued;
        clear_window(j);j->expected_sequence=p->sequence;j->expected_frame=p->first_frame;
        disturb(a,now);a->gap_waiting=false;
        raise_target(a,a->config.max_reserve_packets,now);
    }
    widac_jitter_slot_t *slot=&j->slots[p->sequence%WIDAC_JITTER_SLOTS];
    if(slot->valid){
        if(slot->sequence==p->sequence){++j->duplicate_packets;return false;}
        ++j->future_packets;return false;
    }
    slot->valid=true;slot->sequence=p->sequence;slot->first_frame=p->first_frame;
    memcpy(slot->pcm,p->pcm,WIDAC_PACKET_PCM_BYTES);
    a->arrival_us[p->sequence%WIDAC_JITTER_SLOTS]=now;
    ++j->queued;++j->accepted_packets;observe_arrival(a,p,now);return true;
}
unsigned widac_adaptive_playout_budget(widac_adaptive_playout_t *a,widac_jitter_t *j,
                                       uint32_t used,uint32_t target,uint64_t now) {
    if(!a||!j||used>WIDAC_FRAME_RING_CAPACITY||target>WIDAC_FRAME_RING_CAPACITY-2u*WIDAC_PACKET_FRAMES)return 0;
    if(a->config.adaptive&&a->reserve_packets>a->estimated_reserve_packets&&
        a->state==WIDAC_AP_ACTIVE&&a->have_decay_time&&
        elapsed(now,a->last_decay_us,a->config.stable_decay_us)&&
        elapsed(now,a->last_disturbance_us,a->config.stable_decay_us)){
        --a->reserve_packets;++a->metrics.target_decreases;++a->metrics.target_changes;
        a->last_decay_us=now;a->last_disturbance_us=now;a->recovery_valid_packets=0;
        set_state(a,WIDAC_AP_RECOVERING);
    }
    if(j->primed&&!j->queued&&a->have_arrival&&elapsed(now,a->last_arrival_us,a->config.outage_us)){
        j->primed=false;++a->metrics.rebuffer_events;disturb(a,now);
        raise_target(a,a->config.max_reserve_packets,now);
    }
    /* target is PRE-read occupancy. The UAC callback consumes two packets
     * (480 frames); chasing target immediately afterward biases the ASRC PI.
     * Keep the nominal one-packet service cadence until the post-read reserve
     * is threatened. This adapter is for the pinned 10 ms / 480-frame profile. */
    uint32_t low_water=target>2u*WIDAC_PACKET_FRAMES?target-2u*WIDAC_PACKET_FRAMES:0u;
    if(low_water<2u*WIDAC_PACKET_FRAMES)low_water=2u*WIDAC_PACKET_FRAMES;
    a->urgent=used<low_water;
    unsigned room=(WIDAC_FRAME_RING_CAPACITY-used)/WIDAC_PACKET_FRAMES,budget=0;
    if(room&&j->have_session){
        if(!j->primed){
            unsigned deficit=target>used?target-used:0u;
            unsigned needed=(deficit+WIDAC_PACKET_FRAMES-1u)/WIDAC_PACKET_FRAMES;
            a->prime_requirement_packets=(uint8_t)min_u(WIDAC_JITTER_SLOTS,a->reserve_packets+(needed?needed:1u));
            if(j->queued>=a->prime_requirement_packets)budget=a->urgent?2u:1u;
        }else if(j->queued>=WIDAC_JITTER_SLOTS-2u)budget=2u;
        else if(a->urgent)budget=2u;
        else if(j->queued>a->reserve_packets+1u)budget=used<=target+480u?2u:1u;
        /* The original opportunistic reserve can drain while the ASRC removes
         * excess ring phase. Guarded mode keeps this queue delay independent:
         * emergency refill above still wins, and ring target is unchanged. */
        else if(j->queued<=a->reserve_packets&&
            (a->config.reserve_guard||used>=target+WIDAC_PACKET_FRAMES))budget=0u;
        else budget=1u;
    }
    budget=min_u(budget,min_u(room,2u));
    if(!budget)++a->metrics.budget_holds;
    if(budget==2u)++a->metrics.extra_budgets;
    return budget;
}
static void observe_residence(widac_adaptive_playout_t *a,uint64_t arrival,uint64_t now){
    uint32_t age=bounded_age(now,arrival);
    ++a->metrics.residence_packets;a->metrics.residence_total_us+=age;
    if(age<a->metrics.residence_min_us)a->metrics.residence_min_us=age;
    if(age>a->metrics.residence_max_us)a->metrics.residence_max_us=age;
    ++a->metrics.residence_hist[min_u(age/PACKET_US,WIDAC_AP_RESIDENCE_BUCKETS-1u)];
}
bool widac_adaptive_playout_pop(widac_adaptive_playout_t *a,widac_jitter_t *j,
                               uint8_t *pcm,widac_playout_info_t *info,uint64_t now){
    if(!a||!j||!pcm||!info)return false;
    if(!j->primed){
        if(j->queued<a->prime_requirement_packets){++a->metrics.pop_waits;return false;}
        j->primed=true;a->recovery_valid_packets=0;a->gap_waiting=false;
        set_state(a,WIDAC_AP_RECOVERING);
    }
    widac_jitter_slot_t *slot=&j->slots[j->expected_sequence%WIDAC_JITTER_SLOTS];
    info->sequence=j->expected_sequence;info->first_frame=j->expected_frame;info->concealed=false;
    if(slot->valid&&slot->sequence==j->expected_sequence){
        memcpy(pcm,slot->pcm,WIDAC_PACKET_PCM_BYTES);
        observe_residence(a,a->arrival_us[j->expected_sequence%WIDAC_JITTER_SLOTS],now);
        slot->valid=false;--j->queued;++j->expected_sequence;
        j->expected_frame+=WIDAC_PACKET_FRAMES;++a->metrics.delivered_original_packets;
        a->gap_waiting=false;
        if(a->state!=WIDAC_AP_ACTIVE){
            if(a->recovery_valid_packets<UINT8_MAX)++a->recovery_valid_packets;
            if(a->recovery_valid_packets>=8u&&elapsed(now,a->last_disturbance_us,RECOVERY_QUIET_US))
                set_state(a,WIDAC_AP_ACTIVE);
            else set_state(a,WIDAC_AP_RECOVERING);
        }
        return true;
    }
    if(!j->queued){++a->metrics.pop_waits;return false;}
    /* Accepted future packet proves a coordinate gap, not its network/source
     * cause. No future packet means unknown interruption: invent no loss. */
    if(!a->gap_waiting){a->gap_since_us=now;a->gap_waiting=true;}
    if(!a->urgent&&!elapsed(now,a->gap_since_us,a->config.gap_wait_us)){++a->metrics.gap_waits;return false;}
    memset(pcm,0,WIDAC_PACKET_PCM_BYTES);++j->expected_sequence;
    j->expected_frame+=WIDAC_PACKET_FRAMES;++j->missing_packets;
    ++a->metrics.generated_gap_packets;info->concealed=true;a->gap_waiting=false;
    disturb(a,now);raise_target(a,a->reserve_packets+1u,now);return true;
}
bool widac_adaptive_playout_healthy(const widac_adaptive_playout_t *a){
    return a&&a->state==WIDAC_AP_ACTIVE;
}
const char *widac_adaptive_playout_state_name(widac_adaptive_playout_state_t s){
    switch(s){
    case WIDAC_AP_STARTUP:return "startup";case WIDAC_AP_PRIMING:return "priming";
    case WIDAC_AP_ACTIVE:return "active";case WIDAC_AP_DISTURBED:return "disturbed";
    case WIDAC_AP_RECOVERING:return "recovering";default:return "invalid";}
}
