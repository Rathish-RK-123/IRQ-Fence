/*
 * bench_integration.c - measure the integration path of irqf-svcd with the
 * PUBLIC client API only (include/irqf + libirqf_client). No hardware.
 *
 *   irqf-bench -s SVC [-t threads] [-r rate_hz] [-d seconds] [-q quarantine_cycles]
 *
 * Mode "flow" (always): T threads, each with its OWN connection and its own
 * DRIVER_MANAGED registration, play a driver: irqf_client_event() for every
 * synthetic interrupt and irqf_client_service_done() for every SERVICE grant.
 * -r paces each thread (0 = as fast as possible: throughput / saturation).
 * Every call is timed with ClockCycles() (system-wide, monotonic).
 *
 * Mode "quarantine" (-q N): one registration with asynchronous notification;
 * the bench (root: operator) quarantines it N times and measures
 *   op    : operator request -> reply (decision made, directives queued)
 *   pulse : operator request -> notification pulse received by the driver thread
 *   poll  : pulse -> directives fetched (irqf_client_poll)
 *   recov : operator request -> ARMED again (backoff + probe + trial; timer bound)
 *
 * Reported per series: count, min, p50, p95, p99, max in microseconds.
 * These are USER-SPACE latencies of the message path. They do not include the
 * kernel's interrupt entry (see tools/irqf_kev_latency.c for the kernel-trace
 * measurement on a real interrupt line).
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>
#include "irqf/irqf_client.h"
#include "irqf/irqf_names.h"

#define MAXT 32
#define MAXS 400000u

typedef struct { uint32_t *v; uint32_t n, cap; } series_t;

static const char *SVC;
static int NT = 1, DUR = 5;
static unsigned RATE = 0;
static uint64_t CPS;
static atomic_bool go, stop_all;

static void s_init(series_t *s, uint32_t cap)
{
    s->v = malloc(cap * sizeof *s->v);
    s->n = 0u;
    s->cap = s->v != NULL ? cap : 0u;
}

static void s_add(series_t *s, uint64_t cc)
{
    if (s->n < s->cap) {
        s->v[s->n++] = cc > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)cc;
    }
}

static int cmpu(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static double us(uint32_t cc) { return (double)cc * 1e6 / (double)CPS; }

static void report(const char *what, series_t *s)
{
    if (s->n == 0u) {
        printf("  %-34s n=0\n", what);
        return;
    }
    qsort(s->v, s->n, sizeof *s->v, cmpu);
    uint32_t n = s->n;
    printf("  %-34s n=%-7u min=%8.1f p50=%8.1f p95=%8.1f p99=%8.1f max=%10.1f us\n", what, n, us(s->v[0]),
           us(s->v[(n - 1u) / 2u]), us(s->v[(uint32_t)((uint64_t)(n - 1u) * 95u / 100u)]),
           us(s->v[(uint32_t)((uint64_t)(n - 1u) * 99u / 100u)]), us(s->v[n - 1u]));
}

static irqf_reg_req_t mkreq(const char *name, bool notify)
{
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    snprintf(q.name, sizeof q.name, "%s", name);
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_PROBE | IRQF_DCAP_SVC_REPORT |
              IRQF_DCAP_ADMISSION | (notify ? IRQF_DCAP_NOTIFY : 0u);
    q.want_scaps = IRQF_SCAP_ACCOUNTING | IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE | (notify ? IRQF_SCAP_NOTIFY : 0u);
    return q;
}

typedef struct {
    int id;
    series_t ev, sd;
    uint64_t events, grants, holds, errors;
    int err;
} worker_t;

static void *worker(void *arg)
{
    worker_t *w = arg;
    irqf_client_t *c;
    if ((w->err = irqf_client_open(&c, SVC)) != IRQF_OK) {
        return NULL;
    }
    char nm[32];
    snprintf(nm, sizeof nm, "bench%d-%d", (int)getpid() % 10000, w->id);
    irqf_reg_req_t q = mkreq(nm, false);
    q.tau_ns = 1000u;                 /* 1 us refill: admission never limits the bench */
    q.burst = 64u;
    q.k_defer = 1000000u;
    irqf_reg_rep_t rep;
    if ((w->err = irqf_client_register(c, &q, &rep)) != IRQF_OK) {
        irqf_client_close(c);
        return NULL;
    }
    uint32_t h = rep.handle;
    while (!atomic_load(&go)) {
        sched_yield();
    }
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    uint64_t period = RATE ? 1000000000ull / RATE : 0u;
    while (!atomic_load(&stop_all)) {
        if (period) {
            next.tv_nsec += (long)period;
            while (next.tv_nsec >= 1000000000L) {
                next.tv_nsec -= 1000000000L;
                next.tv_sec++;
            }
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        }
        uint32_t pend = 0u;
        uint64_t t0 = ClockCycles();
        int d = irqf_client_event(c, h, &pend);
        uint64_t t1 = ClockCycles();
        if (d < 0) {
            w->errors++;
            continue;
        }
        w->events++;
        s_add(&w->ev, t1 - t0);
        if (d & IRQF_D_SERVICE) {
            w->grants++;
            t0 = ClockCycles();
            int e = irqf_client_service_done(c, h, IRQF_SVC_RES_PRODUCTIVE, 1000u, &pend);
            t1 = ClockCycles();
            if (e < 0) {
                w->errors++;
            } else {
                s_add(&w->sd, t1 - t0);
            }
        } else {
            w->holds++;
            for (int k = 0; k < 1000 && !atomic_load(&stop_all); k++) {   /* wait for the grant */
                int p = irqf_client_poll(c, h);
                if (p > 0 && (p & IRQF_D_SERVICE)) {
                    (void)irqf_client_service_done(c, h, IRQF_SVC_RES_PRODUCTIVE, 1000u, &pend);
                    break;
                }
            }
        }
    }
    (void)irqf_client_unregister(c, h);
    irqf_client_close(c);
    return NULL;
}

/* ---- quarantine / notification latency ------------------------------------ */
static int qchid = -1;

static void quarantine_bench(unsigned cycles)
{
    irqf_client_t *drv, *op;
    if (irqf_client_open(&drv, SVC) != IRQF_OK || irqf_client_open(&op, SVC) != IRQF_OK) {
        printf("quarantine: cannot connect\n");
        return;
    }
    char nm[32];
    snprintf(nm, sizeof nm, "benchq%d", (int)getpid() % 10000);
    irqf_reg_req_t q = mkreq(nm, true);
    q.backoff_min_ns = 2000000u;      /* 2 ms backoff */
    q.backoff_max_ns = 2000000u;
    q.probe_ns = 2000000u;            /* 2 ms re-enable trial */
    q.max_strikes = 1000000u;
    irqf_reg_rep_t rep;
    int e = irqf_client_register(drv, &q, &rep);
    if (e != IRQF_OK) {
        printf("quarantine: register: %s\n", irqf_strerror(e));
        return;
    }
    uint32_t h = rep.handle;
    qchid = ChannelCreate(_NTO_CHF_PRIVATE);
    int qcoid = ConnectAttach(0, 0, qchid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, qcoid, 21, 1, 0);
    if (irqf_client_notify(drv, h, &ev) != IRQF_OK) {
        printf("quarantine: notify refused\n");
        return;
    }
    series_t s_op, s_pulse, s_poll, s_rec;
    s_init(&s_op, cycles);
    s_init(&s_pulse, cycles);
    s_init(&s_poll, cycles);
    s_init(&s_rec, cycles);
    unsigned failures = 0u;
    for (unsigned k = 0; k < cycles; k++) {
        uint64_t t0 = ClockCycles();
        e = irqf_client_quarantine(op, h, false);
        uint64_t t1 = ClockCycles();
        if (e < 0) {
            failures++;
            continue;
        }
        s_add(&s_op, t1 - t0);
        /* the 'driver': wait for the pulse, fetch directives, carry them out */
        bool armed = false, first = true;
        uint64_t limit = t0 + CPS;    /* 1 s per cycle at most */
        while (!armed && ClockCycles() < limit) {
            struct _pulse p;
            uint64_t to = 20000000ull;
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &to, NULL);
            if (MsgReceivePulse(qchid, &p, sizeof p, NULL) == -1) {
                continue;
            }
            uint64_t tp = ClockCycles();
            int d = irqf_client_poll(drv, h);
            uint64_t tq = ClockCycles();
            if (first) {
                s_add(&s_pulse, tp - t0);
                s_add(&s_poll, tq - tp);
                first = false;
            }
            for (int g = 0; d > 0 && g < 8; g++) {
                uint32_t pend = 0u;
                if (d & IRQF_D_PROBE) {
                    d = irqf_client_probe_done(drv, h, 1, &pend);
                } else if (d & IRQF_D_SERVICE) {
                    d = irqf_client_service_done(drv, h, IRQF_SVC_RES_PRODUCTIVE, 1000u, &pend);
                } else {
                    d = irqf_client_poll(drv, h);
                }
            }
            irqf_reg_tele_t t;
            if (irqf_client_tele(op, h, &t) == IRQF_OK && t.state == 0u) {
                armed = true;
                s_add(&s_rec, ClockCycles() - t0);
            }
        }
        if (!armed) {
            /* the trial ends by timer: poll the state until ARMED */
            for (int g = 0; g < 200 && !armed; g++) {
                irqf_reg_tele_t t;
                struct timespec ts = { 0, 1000000L };
                nanosleep(&ts, NULL);
                if (irqf_client_tele(op, h, &t) == IRQF_OK && t.state == 0u) {
                    armed = true;
                    s_add(&s_rec, ClockCycles() - t0);
                }
            }
            failures += armed ? 0u : 1u;
        }
    }
    printf("quarantine cycles %u (backoff 2 ms, trial 2 ms), failures %u\n", cycles, failures);
    report("operator quarantine -> reply", &s_op);
    report("operator request -> driver pulse", &s_pulse);
    report("pulse -> directives fetched", &s_poll);
    report("operator request -> ARMED again", &s_rec);
    (void)irqf_client_unregister(drv, h);
    irqf_client_close(drv);
    irqf_client_close(op);
}

int main(int argc, char **argv)
{
    unsigned qcycles = 0u;
    int c;
    while ((c = getopt(argc, argv, "s:t:r:d:q:")) != -1) {
        switch (c) {
        case 's': SVC = optarg; break;
        case 't': NT = atoi(optarg); break;
        case 'r': RATE = (unsigned)strtoul(optarg, NULL, 10); break;
        case 'd': DUR = atoi(optarg); break;
        case 'q': qcycles = (unsigned)strtoul(optarg, NULL, 10); break;
        default:
            fprintf(stderr, "usage: irqf-bench -s SVC [-t threads 1..32] [-r rate_hz] [-d seconds] [-q quarantine_cycles]\n");
            return 2;
        }
    }
    if (SVC == NULL || NT < 1 || NT > MAXT || DUR < 1) {
        fprintf(stderr, "irqf-bench: bad arguments\n");
        return 2;
    }
    CPS = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (qcycles > 0u) {
        quarantine_bench(qcycles);
        return 0;
    }
    static worker_t w[MAXT];
    pthread_t tid[MAXT];
    uint32_t cap = RATE ? (uint32_t)(RATE * (unsigned)DUR + 1000u) : MAXS / (uint32_t)NT;
    for (int i = 0; i < NT; i++) {
        w[i].id = i;
        s_init(&w[i].ev, cap);
        s_init(&w[i].sd, cap);
        pthread_create(&tid[i], NULL, worker, &w[i]);
    }
    struct timespec ts = { 0, 300000000L };
    nanosleep(&ts, NULL);             /* registrations done */
    uint64_t t0 = ClockCycles();
    atomic_store(&go, true);
    sleep((unsigned)DUR);
    atomic_store(&stop_all, true);
    uint64_t t1 = ClockCycles();
    series_t ev, sd;
    s_init(&ev, cap * (uint32_t)NT);
    s_init(&sd, cap * (uint32_t)NT);
    uint64_t events = 0, grants = 0, holds = 0, errors = 0;
    int bad = 0;
    for (int i = 0; i < NT; i++) {
        pthread_join(tid[i], NULL);
        if (w[i].err != IRQF_OK) {
            printf("thread %d: %s\n", i, irqf_strerror(w[i].err));
            bad++;
        }
        for (uint32_t k = 0; k < w[i].ev.n; k++) {
            s_add(&ev, w[i].ev.v[k]);
        }
        for (uint32_t k = 0; k < w[i].sd.n; k++) {
            s_add(&sd, w[i].sd.v[k]);
        }
        events += w[i].events;
        grants += w[i].grants;
        holds += w[i].holds;
        errors += w[i].errors;
    }
    double secs = (double)(t1 - t0) / (double)CPS;
    printf("flow: threads %d (one connection + registration each), rate %s, %.2f s\n", NT,
           RATE ? "paced" : "unpaced (saturation)", secs);
    if (RATE) {
        printf("  pacing %u Hz per thread\n", RATE);
    }
    printf("  events %llu (%.0f/s total), SERVICE grants %llu, holds %llu, errors %llu, failed threads %d\n",
           (unsigned long long)events, (double)events / secs, (unsigned long long)grants,
           (unsigned long long)holds, (unsigned long long)errors, bad);
    printf("  messages to the service: %.0f/s (event + service_done)\n", (double)(events + grants) / secs);
    report("irqf_client_event round trip", &ev);
    report("irqf_client_service_done round trip", &sd);
    return bad == 0 && errors == 0 ? 0 : 1;
}
