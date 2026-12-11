#ifndef WIDAC_SPK_SERVICE_H
#define WIDAC_SPK_SERVICE_H
#include <stdbool.h>
#include <stdint.h>
/* Two owned slots share the existing speaker buffer. Callers serialize this
 * bounded state with task/ISR-correct locking. No callbacks occur in the lock.
 * Counters wrap modulo 2^32. Offered bytes are not proof of host/audio delivery. */
enum { WIDAC_SPK_FREE, WIDAC_SPK_READY, WIDAC_SPK_READING };
typedef struct {
    uint32_t generation, next_sequence;
    uint32_t bytes[2], sequence[2], slot_generation[2];
    uint8_t state[2];
    bool active;
    uint32_t drained_bytes, callback_offered_bytes, discarded_epoch_bytes;
    uint32_t backpressure_events, oversize_events, callback_errors;
    uint32_t cross_epoch_callback_bytes, generation_changes;
} widac_spk_service_t;
static inline void widac_spk_service_transition(widac_spk_service_t *s,
                                                bool active, bool force)
{
    if (s->active == active && !force) return;
    ++s->generation; ++s->generation_changes; s->active = active;
    for (unsigned i = 0; i < 2; ++i) if (s->state[i] == WIDAC_SPK_READY) {
        s->discarded_epoch_bytes += s->bytes[i];
        s->bytes[i] = 0; s->state[i] = WIDAC_SPK_FREE;
    }
    /* READING is immutable until its callback returns, even across a reset. */
}
static inline int widac_spk_service_free_slot(widac_spk_service_t *s)
{
    if (!s->active) return -1;
    for (unsigned i = 0; i < 2; ++i) if (s->state[i] == WIDAC_SPK_FREE) return (int)i;
    ++s->backpressure_events;
    return -1;
}
static inline void widac_spk_service_publish(widac_spk_service_t *s,
                                            unsigned slot, uint32_t bytes)
{
    if (!bytes) return;
    s->bytes[slot] = bytes; s->sequence[slot] = s->next_sequence++;
    s->slot_generation[slot] = s->generation; s->state[slot] = WIDAC_SPK_READY;
    s->drained_bytes += bytes;
}
static inline int widac_spk_service_claim(widac_spk_service_t *s)
{
    if (!s->active) return -1;
    int choice = -1;
    for (unsigned i = 0; i < 2; ++i) if (s->state[i] == WIDAC_SPK_READY &&
        (choice < 0 || (int32_t)(s->sequence[i] - s->sequence[choice]) < 0)) choice = (int)i;
    if (choice >= 0) s->state[choice] = WIDAC_SPK_READING;
    return choice;
}
static inline void widac_spk_service_complete(widac_spk_service_t *s,
                                              unsigned slot, bool success)
{
    s->callback_offered_bytes += s->bytes[slot];
    if (!success) ++s->callback_errors;
    if (s->slot_generation[slot] != s->generation)
        s->cross_epoch_callback_bytes += s->bytes[slot];
    s->bytes[slot] = 0; s->state[slot] = WIDAC_SPK_FREE;
}
#endif
