/*
 * irqf_stats.h - fixed-memory latency statistics (RC2 timing instrumentation).
 *
 * irqf_stats_add() is O(1), never allocates and never blocks, so it can be
 * called from the handler thread. All samples count towards n/min/max/mean;
 * the first IRQF_STATS_CAP samples are kept for percentiles (nearest rank).
 * irqf_stats_summary() sorts the kept samples in place: call it at exit only.
 * Samples are nanoseconds, clipped to UINT32_MAX (4.29 s) for the kept array.
 */
#ifndef IRQF_STATS_H
#define IRQF_STATS_H

#include <stdbool.h>
#include <stdint.h>

#define IRQF_STATS_CAP 4096u

typedef struct {
    uint64_t n, sum, min, max;
    uint32_t kept;
    uint32_t s[IRQF_STATS_CAP];
} irqf_stats_t;

typedef struct {
    uint64_t n;
    uint32_t kept;
    double min_us, mean_us, p50_us, p95_us, p99_us, max_us;
} irqf_stats_sum_t;

void irqf_stats_init(irqf_stats_t *st);
void irqf_stats_add(irqf_stats_t *st, uint64_t ns);
/* false if there are no samples. Percentiles are over the kept samples. */
bool irqf_stats_summary(irqf_stats_t *st, irqf_stats_sum_t *out);

#endif
