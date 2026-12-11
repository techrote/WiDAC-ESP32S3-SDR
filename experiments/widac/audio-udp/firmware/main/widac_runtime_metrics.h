#ifndef WIDAC_RUNTIME_METRICS_H
#define WIDAC_RUNTIME_METRICS_H
#include <stdatomic.h>
#include <stdint.h>
/* Fixed memory and fixed work: seven threshold comparisons, one increment.
 * Counts wrap modulo 2^32. Independent atomic snapshots may straddle samples.
 * Wall time includes preemption and interrupt service; these are not cycles. */
typedef struct {
    _Atomic uint32_t bins[8];
    _Atomic uint32_t last_us;
} widac_runtime_histogram_t;
static inline void widac_runtime_histogram_record(widac_runtime_histogram_t *h,
                                                  uint32_t us)
{
    const uint32_t limits[7] = {10, 25, 50, 100, 250, 500, 1000};
    unsigned bin = 0;
    while (bin < 7 && us > limits[bin]) ++bin;
    atomic_fetch_add_explicit(&h->bins[bin], 1, memory_order_relaxed);
    atomic_store_explicit(&h->last_us, us, memory_order_relaxed);
}
#endif
