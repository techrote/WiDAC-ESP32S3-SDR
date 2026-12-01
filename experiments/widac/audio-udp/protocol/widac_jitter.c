#include "widac_jitter.h"

#include <limits.h>
#include <string.h>

static int32_t delta(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b);
}

void widac_jitter_init(widac_jitter_t *j)
{
    if (j) memset(j, 0, sizeof(*j));
}

static void clear_window(widac_jitter_t *j)
{
    memset(j->slots, 0, sizeof(j->slots));
    j->queued = 0;
    j->primed = false;
}

static void reset_session(widac_jitter_t *j, uint32_t session, uint32_t sequence, uint64_t frame)
{
    const uint32_t resets = j->session_resets + (j->have_session ? 1u : 0u);
    clear_window(j);
    j->have_session = true;
    j->session_id = session;
    j->expected_sequence = sequence;
    j->expected_frame = frame;
    j->session_resets = resets;
}

static bool frame_index_matches_sequence_gap(const widac_jitter_t *j,
                                             const widac_packet_view_t *p,
                                             int32_t sequence_delta)
{
    if (sequence_delta <= 0 || p->first_frame < j->expected_frame) return false;
    const uint64_t expected_gap = (uint64_t)(uint32_t)sequence_delta * WIDAC_PACKET_FRAMES;
    return p->first_frame - j->expected_frame == expected_gap;
}

bool widac_jitter_push(widac_jitter_t *j, const widac_packet_view_t *p)
{
    if (!j || !p || !p->pcm || p->frames != WIDAC_PACKET_FRAMES ||
        p->pcm_bytes != WIDAC_PACKET_PCM_BYTES) return false;

    if (!j->have_session || p->session_id != j->session_id)
        reset_session(j, p->session_id, p->sequence, p->first_frame);

    int32_t sequence_delta = delta(p->sequence, j->expected_sequence);
    if (!j->primed && sequence_delta < 0 && sequence_delta > -(int32_t)WIDAC_JITTER_SLOTS) {
        j->expected_sequence = p->sequence;
        j->expected_frame = p->first_frame;
        sequence_delta = 0;
    }

    if (sequence_delta < 0) {
        j->stale_packets++;
        return false;
    }

    if ((uint32_t)sequence_delta >= WIDAC_JITTER_SLOTS) {
        const bool starved = j->queued < WIDAC_JITTER_PRIME_PACKETS;
        if (!starved || !frame_index_matches_sequence_gap(j, p, sequence_delta)) {
            j->future_packets++;
            return false;
        }

        /*
         * A sender can skip packets after radio send failures. If the receiver
         * is starved, retaining the old expected sequence can make every later
         * packet look too far ahead. Re-anchor only when sequence and absolute
         * frame indexes agree, account for the skipped interval, then prime a
         * fresh bounded window.
         */
        j->missing_packets += (uint32_t)sequence_delta;
        j->sequence_resyncs++;
        clear_window(j);
        j->expected_sequence = p->sequence;
        j->expected_frame = p->first_frame;
        sequence_delta = 0;
    }

    widac_jitter_slot_t *slot = &j->slots[p->sequence % WIDAC_JITTER_SLOTS];
    if (slot->valid) {
        if (slot->sequence == p->sequence) {
            j->duplicate_packets++;
            return false;
        }
        if (delta(slot->sequence, j->expected_sequence) >= 0) {
            j->future_packets++;
            return false;
        }
        slot->valid = false;
        if (j->queued) j->queued--;
    }

    slot->valid = true;
    slot->sequence = p->sequence;
    slot->first_frame = p->first_frame;
    memcpy(slot->pcm, p->pcm, WIDAC_PACKET_PCM_BYTES);
    j->queued++;
    j->accepted_packets++;
    return true;
}

static bool select_earliest(widac_jitter_t *j)
{
    bool found = false;
    uint32_t sequence = 0;
    uint64_t frame = 0;
    for (unsigned n = 0; n < WIDAC_JITTER_SLOTS; ++n) {
        if (j->slots[n].valid && (!found || delta(j->slots[n].sequence, sequence) < 0)) {
            sequence = j->slots[n].sequence;
            frame = j->slots[n].first_frame;
            found = true;
        }
    }
    if (found) {
        j->expected_sequence = sequence;
        j->expected_frame = frame;
    }
    return found;
}

bool widac_jitter_pop(widac_jitter_t *j, uint8_t *pcm, widac_playout_info_t *info)
{
    if (!j || !pcm || !info) return false;
    if (!j->primed) {
        if (j->queued < WIDAC_JITTER_PRIME_PACKETS || !select_earliest(j)) return false;
        j->primed = true;
    }

    info->sequence = j->expected_sequence;
    info->first_frame = j->expected_frame;
    info->concealed = false;
    widac_jitter_slot_t *slot = &j->slots[j->expected_sequence % WIDAC_JITTER_SLOTS];
    if (slot->valid && slot->sequence == j->expected_sequence) {
        if (slot->first_frame != j->expected_frame) {
            j->frame_discontinuities++;
            info->first_frame = slot->first_frame;
        }
        memcpy(pcm, slot->pcm, WIDAC_PACKET_PCM_BYTES);
        j->expected_frame = slot->first_frame + WIDAC_PACKET_FRAMES;
        slot->valid = false;
        if (j->queued) j->queued--;
        j->expected_sequence++;
        return true;
    }

    if (j->queued < WIDAC_JITTER_PRIME_PACKETS) return false;
    bool has_future = false;
    int32_t nearest = INT32_MAX;
    for (unsigned n = 0; n < WIDAC_JITTER_SLOTS; ++n) {
        if (j->slots[n].valid) {
            const int32_t d = delta(j->slots[n].sequence, j->expected_sequence);
            if (d > 0 && d < nearest) {
                nearest = d;
                has_future = true;
            }
        }
    }
    if (!has_future) return false;

    memset(pcm, 0, WIDAC_PACKET_PCM_BYTES);
    j->expected_sequence++;
    j->expected_frame += WIDAC_PACKET_FRAMES;
    j->missing_packets++;
    info->concealed = true;
    return true;
}
