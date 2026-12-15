/*
 * irqf_timing.c - read-only timing characterisation of the QNX target (RC1,
 * docs/REAL_TIME_ANALYSIS.md). QNX_TARGET_SOFTWARE_TEST.
 *
 *   irqf-timing [n=2000] [period_us=250]
 *
 * 1. Reads the system clock period with ClockPeriod(..., new=NULL, ...): a
 *    READ, never a change (changing it is a system-wide setting that needs the
 *    owner's approval).
 * 2. Arms n one-shot CLOCK_MONOTONIC timers, each period_us ahead, delivering
 *    a pulse to a private channel, and measures receipt minus deadline:
 *    (a) with TIMER_PRECISE (if the process holds HIGH_RESOLUTION_TIMER),
 *    (b) without it. Also (c) clock_nanosleep(period_us) oversleep.
 * Reports min / mean / p50 / p99 / max in microseconds. Runs at the priority
 * given by -p (default 20, the driver's handler priority) as SCHED_FIFO.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/neutrino.h>

static uint64_t now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

static void report(const char *what, uint64_t *v, size_t n)
{
    qsort(v, n, sizeof v[0], cmp_u64);
    double sum = 0.0;
    for (size_t i = 0u; i < n; i++) {
        sum += (double)v[i];
    }
    printf("%-34s n=%zu min=%.1f mean=%.1f p50=%.1f p99=%.1f max=%.1f us\n", what, n,
           (double)v[0] / 1e3, sum / (double)n / 1e3, (double)v[n / 2u] / 1e3,
           (double)v[(n * 99u) / 100u] / 1e3, (double)v[n - 1u] / 1e3);
}

int main(int argc, char **argv)
{
    size_t n = argc > 1 ? (size_t)strtoul(argv[1], NULL, 10) : 2000u;
    uint64_t period = (argc > 2 ? strtoull(argv[2], NULL, 10) : 250u) * 1000ull;
    if (n < 10u || n > 100000u || period == 0u) {
        fprintf(stderr, "usage: irqf-timing [n 10..100000] [period_us]\n");
        return 2;
    }
    struct sched_param sp = { .sched_priority = 20 };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
        printf("note: could not set SCHED_FIFO 20 (running unprivileged?)\n");
    }

    struct _clockperiod cp;
    memset(&cp, 0, sizeof cp);
    if (ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0) == 0) {
        printf("ClockPeriod (read only): %lu ns, fract %ld\n", (unsigned long)cp.nsec, (long)cp.fract);
    } else {
        printf("ClockPeriod read failed: %s\n", strerror(errno));
    }
    struct timespec res;
    if (clock_getres(CLOCK_MONOTONIC, &res) == 0) {
        printf("clock_getres(CLOCK_MONOTONIC): %ld ns\n", res.tv_nsec);
    }

    uint64_t *v = calloc(n, sizeof *v);
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (v == NULL || chid == -1 || coid == -1) {
        perror("setup");
        free(v);
        return 1;
    }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, 20, _PULSE_CODE_MINAVAIL, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("timer_create");
        free(v);
        return 1;
    }
    for (int precise = 1; precise >= 0; precise--) {
        int flags = TIMER_ABSTIME | (precise ? (int)TIMER_PRECISE : 0);
        int refused = 0;
        for (size_t i = 0u; i < n; i++) {
            uint64_t dl = now_ns() + period;
            struct itimerspec it;
            memset(&it, 0, sizeof it);
            it.it_value.tv_sec = (time_t)(dl / 1000000000ull);
            it.it_value.tv_nsec = (long)(dl % 1000000000ull);
            if (timer_settime(tid, flags, &it, NULL) != 0) {
                refused = 1;
                break;
            }
            struct _pulse p;
            (void)MsgReceivePulse(chid, &p, sizeof p, NULL);
            uint64_t t = now_ns();
            v[i] = t > dl ? t - dl : 0u;
        }
        if (refused) {
            printf("timer one-shot %s: timer_settime refused: %s\n",
                   precise ? "TIMER_PRECISE" : "tick", strerror(errno));
            continue;
        }
        report(precise ? "one-shot timer, TIMER_PRECISE:" : "one-shot timer, tick (no flag):", v, n);
    }
    for (size_t i = 0u; i < n; i++) {
        struct timespec d = { 0, (long)period };
        uint64_t t0 = now_ns();
        (void)clock_nanosleep(CLOCK_MONOTONIC, 0, &d, NULL);
        uint64_t el = now_ns() - t0;
        v[i] = el > period ? el - period : 0u;
    }
    report("clock_nanosleep oversleep:", v, n);
    (void)timer_delete(tid);
    free(v);
    return 0;
}
