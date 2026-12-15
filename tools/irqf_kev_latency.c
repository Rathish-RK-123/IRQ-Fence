/*
 * irqf_kev_latency.c - interrupt-path latency from a QNX kernel trace file.
 *
 *   irqf-kev-latency -v VECTOR file.kev
 *
 * Input: a tracelogger file (QNX 8.0: text header, syspage copy, 16-byte
 * events, <sys/trace.h> layout) recorded while a driver built with trace
 * markers ran (irqf-sample-driver -t). Events used:
 *   kernel  _TRACE_INT_C / _TRACE_INT_DELIVER (7): the kernel delivers the
 *           event attached to interrupt VECTOR (data[1] = vector)
 *   user    code 1 TR_IRQ_PULSE  the driver's event thread has the pulse
 *           code 2 TR_DECISION   irqf_client_event() returned (IPC round trip
 *                                to irqf-svcd, decision included)
 *           code 3 TR_DONE       every directive of the decision carried out
 *                                (SERVICE pass, service_done report, unmask)
 * Every timestamp is the low 32 bits of ClockCycles() written by the kernel
 * (TRACE_CYCLES_PER_SEC in the header). The kernel flushes one buffer per CPU,
 * so the file is not in time order across CPUs: events are sorted by time
 * before they are matched (valid for traces shorter than 2^32 cycles).
 *
 * What it does NOT measure: the time from the device raising its interrupt
 * to the kernel's handling (interrupt entry). QNX 8.0 traces no separate
 * interrupt-entry event for this path; that needs an external instrument
 * (e.g. a GPIO toggle and an oscilloscope), which was not available.
 * POSIX file I/O only; builds natively on the target.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CLS(h)  (((h) >> 10) & 0x1fu)
#define EVT(h)  ((h) & 0x3ffu)
#define CLS_INT  3u
#define CLS_USER 6u
#define INT_DELIVER 7u
#define MAXN 200000u

typedef struct { uint32_t *v; uint32_t n; } ser_t;
static double CPS = 0.0;

static void add(ser_t *s, uint32_t x)
{
    if (s->n < MAXN) {
        s->v[s->n++] = x;
    }
}

static int cmpu(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static void rep(const char *what, ser_t *s)
{
    if (s->n == 0u) {
        printf("  %-46s n=0\n", what);
        return;
    }
    qsort(s->v, s->n, sizeof *s->v, cmpu);
    uint32_t n = s->n;
#define U(i) ((double)s->v[i] * 1e6 / CPS)
    printf("  %-46s n=%-6u min=%8.2f p50=%8.2f p95=%8.2f p99=%8.2f max=%9.2f us\n", what, n, U(0), U((n - 1u) / 2u),
           U((uint32_t)((uint64_t)(n - 1u) * 95u / 100u)), U((uint32_t)((uint64_t)(n - 1u) * 99u / 100u)), U(n - 1u));
#undef U
}

typedef struct { uint32_t t, seq; unsigned kind; } ev_t;   /* kind 0 = kernel delivery, 1..3 = markers */

static int cmp_ev(const void *a, const void *b)
{
    const ev_t *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t;
}

static const char *hdr_val(const char *h, size_t n, const char *key)
{
    size_t kl = strlen(key);
    for (size_t i = 0; i + kl < n; i++) {
        if (memcmp(h + i, key, kl) == 0) {
            return h + i + kl;
        }
    }
    return NULL;
}

int main(int argc, char **argv)
{
    unsigned vector = 0u;
    int c;
    while ((c = getopt(argc, argv, "v:")) != -1) {
        if (c == 'v') {
            vector = (unsigned)strtoul(optarg, NULL, 0);
        }
    }
    if (optind >= argc || vector == 0u) {
        fprintf(stderr, "usage: irqf-kev-latency -v VECTOR file.kev\n");
        return 2;
    }
    FILE *f = fopen(argv[optind], "rb");
    if (f == NULL) {
        perror(argv[optind]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)sz + 1u);
    if (b == NULL || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "read failed\n");
        return 1;
    }
    fclose(f);
    size_t n = (size_t)sz;
    size_t hl = n < 4096u ? n : 4096u;
    const char *end = hdr_val((const char *)b, hl, "TRACE_HEADER_END::");
    const char *cps = hdr_val((const char *)b, hl, "TRACE_CYCLES_PER_SEC::");
    const char *spl = hdr_val((const char *)b, hl, "TRACE_SYSPAGE_LEN::");
    const char *enc = hdr_val((const char *)b, hl, "TRACE_ENCODING::");
    const char *le = hdr_val((const char *)b, hl, "TRACE_LITTLE_ENDIAN::");
    if (end == NULL || cps == NULL || enc == NULL || strncmp(enc, "16 byte events", 14) != 0 || le == NULL ||
        strncmp(le, "TRUE", 4) != 0) {
        fprintf(stderr, "not a QNX trace file with 16-byte little-endian events\n");
        return 1;
    }
    CPS = strtod(cps, NULL);
    size_t off = (size_t)(end - (const char *)b) + (spl != NULL ? (size_t)strtoul(spl, NULL, 10) : 0u);

    ser_t a = { calloc(MAXN, 4), 0 }, d = { calloc(MAXN, 4), 0 }, x = { calloc(MAXN, 4), 0 }, t = { calloc(MAXN, 4), 0 };
    /* The kernel keeps one buffer per CPU and flushes them separately: the
     * file is NOT in time order across CPUs. Collect the relevant events,
     * then sort them by time (32-bit cycle counter relative to the first
     * event: valid for traces shorter than 2^32 cycles, 79 s at 54 MHz). */
    size_t cap = (n - off) / 16u, ne = 0u;
    ev_t *evs = malloc((cap + 1u) * sizeof *evs);
    bool first = true;
    uint32_t t0 = 0u;
    for (size_t i = off; i + 16u <= n && evs != NULL; i += 16u) {
        uint32_t w[4];
        memcpy(w, b + i, sizeof w);
        unsigned cl = CLS(w[0]), ev = EVT(w[0]);
        bool dl = cl == CLS_INT && ev == INT_DELIVER && w[2] == vector;
        bool us = cl == CLS_USER && ev >= 1u && ev <= 3u;
        if (!dl && !us) {
            continue;
        }
        if (first) {
            t0 = w[1] - 0x40000000u;      /* margin for events earlier than the first one read */
            first = false;
        }
        evs[ne].t = w[1] - t0;
        evs[ne].kind = dl ? 0u : ev;
        evs[ne].seq = w[2];
        ne++;
    }
    qsort(evs, ne, sizeof *evs, cmp_ev);
    unsigned long delivers = 0, pulses = 0, unmatched = 0, user_other = 0;
    bool have_dl = false, have_p = false, have_d = false, pend_dl = false;
    uint32_t t_dl = 0, t_p = 0, t_d = 0, seq_p = 0, last_dl = 0;
    uint32_t win = (uint32_t)(CPS / 20.0);          /* 50 ms matching window */
    for (size_t i = 0; i < ne; i++) {
        uint32_t ts = evs[i].t, seq = evs[i].seq;
        unsigned ev = evs[i].kind;
        if (ev == 0u) {
            delivers++;
            pend_dl = true;               /* the line stays masked until the driver unmasks: */
            last_dl = ts;                 /* one delivery per pulse                          */
        } else {
            if (ev == 1u) {
                pulses++;
                have_p = true;
                have_d = false;
                t_p = ts;
                seq_p = seq;
                have_dl = pend_dl && ts - last_dl <= win;
                pend_dl = false;
                t_dl = last_dl;
                if (have_dl) {
                    add(&a, t_p - t_dl);
                } else {
                    unmatched++;
                }
            } else if (ev == 2u && have_p && seq == seq_p) {
                t_d = ts;
                have_d = true;
                add(&d, t_d - t_p);
            } else if (ev == 3u && have_d && seq == seq_p) {
                add(&x, ts - t_d);
                if (have_dl) {
                    add(&t, ts - t_dl);
                }
                have_p = have_d = false;
            } else {
                user_other++;
            }
        }
    }
    printf("trace %s: %.0f cycles/s; vector %u: %lu kernel deliveries, %lu driver pulses with a marker, "
           "%lu pulses without a matching delivery, %lu out-of-sequence markers\n",
           argv[optind], CPS, vector, delivers, pulses, unmatched, user_other);
    rep("kernel delivery -> driver thread has the pulse", &a);
    rep("pulse -> service decision (event IPC round trip)", &d);
    rep("decision -> directives carried out (svc+report)", &x);
    rep("kernel delivery -> directives carried out", &t);
    return a.n > 0u ? 0 : 1;
}
