/* irqf_stats.c - see irqf_stats.h */
#include <stdlib.h>
#include "irqf_stats.h"

void irqf_stats_init(irqf_stats_t *st)
{
    st->n = st->sum = st->max = 0u;
    st->min = UINT64_MAX;
    st->kept = 0u;
}

void irqf_stats_add(irqf_stats_t *st, uint64_t ns)
{
    st->n++;
    st->sum = (st->sum > UINT64_MAX - ns) ? UINT64_MAX : st->sum + ns;
    if (ns < st->min) {
        st->min = ns;
    }
    if (ns > st->max) {
        st->max = ns;
    }
    if (st->kept < IRQF_STATS_CAP) {
        st->s[st->kept++] = (ns > UINT32_MAX) ? UINT32_MAX : (uint32_t)ns;
    }
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* nearest-rank percentile of k sorted samples: the ceil(p*k/100)-th value */
static double pct(const uint32_t *s, uint32_t k, unsigned p)
{
    uint64_t rank = ((uint64_t)p * k + 99u) / 100u;
    if (rank == 0u) {
        rank = 1u;
    }
    return (double)s[rank - 1u] / 1e3;
}

bool irqf_stats_summary(irqf_stats_t *st, irqf_stats_sum_t *out)
{
    if (st->n == 0u || st->kept == 0u) {
        return false;
    }
    qsort(st->s, st->kept, sizeof st->s[0], cmp_u32);
    out->n = st->n;
    out->kept = st->kept;
    out->min_us = (double)st->min / 1e3;
    out->max_us = (double)st->max / 1e3;
    out->mean_us = (double)st->sum / (double)st->n / 1e3;
    out->p50_us = pct(st->s, st->kept, 50u);
    out->p95_us = pct(st->s, st->kept, 95u);
    out->p99_us = pct(st->s, st->kept, 99u);
    return true;
}
