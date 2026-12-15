/*
 * irqf_tele_dump.c - irqf-tele: READ-ONLY viewer for a running devc-irqf
 * (terminal demo addendum; not part of the RC2 build-29 binary set).
 *
 * It maps the driver's own shared-memory objects read-only and decodes them
 * with the project's library code; it prints nothing it did not read:
 *   /irqf.<name>.tele  seqlock telemetry (irqf_tele_read: consistent snapshot)
 *   /irqf.<name>       run phase, heartbeat and the two latch-record copies
 *   <mirror>.rec       the on-disk latch record (irqf_mirror_read, tri-state)
 *
 *   irqf-tele -n /irqf.demo [-c count] [-i ms] [-t tau_us -B burst]
 *   irqf-tele -m /data/IRQ-Fence/var/demo/irqf_demo.rec
 *
 * Token bucket: build 29 does not publish the instantaneous token count. What
 * is shown is what the driver publishes: passes, holds (= a pass was due but
 * no token was available, so the IRQ was deferred), and, given -t/-B, the
 * bound the bucket enforces (burst + elapsed/tau passes).
 * Exit codes: 0 ok, 1 object absent / no consistent snapshot / corrupt record,
 * 2 bad options. Needs read access to the objects (they are root-owned: sudo).
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>

#include "../core/irqf_fsm.h"
#include "../telemetry/irqf_mirror.h"
#include "../telemetry/irqf_record.h"
#include "../telemetry/irqf_tele.h"

static const char *reason_name(uint32_t r)
{
    static const char *n[] = { "none", "defer-limit", "stuck", "hal-error", "probe-failed",
                               "crashes", "record-corrupt", "operator" };
    return r < sizeof n / sizeof n[0] ? n[r] : "?";
}

static const char *phase_name(unsigned p)
{
    static const char *n[] = { "NONE", "START", "IDLE", "SERVICE", "RESET", "STOPPED" };
    return p < sizeof n / sizeof n[0] ? n[p] : "?";
}

static void print_rec(const char *what, const irqf_rec_t *r)
{
    printf("%s: magic ok, seq=%" PRIu32 " latched=%u reason=%u(%s) strikes=%u crashes=%u t=%.3f s (boot-relative)\n",
           what, r->seq, (unsigned)r->latched, (unsigned)r->reason, reason_name(r->reason),
           (unsigned)r->strikes, (unsigned)r->crashes, (double)r->t_ns / 1e9);
}

static int parse_u(const char *s, unsigned long lo, unsigned long hi, unsigned long *v)
{
    char *e = NULL;
    errno = 0;
    unsigned long x = strtoul(s, &e, 10);
    if (errno != 0 || e == s || *e != '\0' || s[0] == '-' || x < lo || x > hi) {
        return -1;
    }
    *v = x;
    return 0;
}

static void *map_ro(const char *name, size_t len)
{
    int fd = shm_open(name, O_RDONLY, 0);
    if (fd < 0) {
        fprintf(stderr, "irqf-tele: %s: %s\n", name, strerror(errno));
        return NULL;
    }
    void *p = mmap(NULL, len, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) {
        fprintf(stderr, "irqf-tele: mmap %s: %s\n", name, strerror(errno));
        return NULL;
    }
    return p;
}

int main(int argc, char **argv)
{
    const char *name = NULL, *mirror = NULL;
    unsigned long count = 1, ivl = 1000, tau_us = 0, burst = 0;
    int c;
    while ((c = getopt(argc, argv, "n:m:c:i:t:B:")) != -1) {
        switch (c) {
        case 'n': name = optarg; break;
        case 'm': mirror = optarg; break;
        case 'c': if (parse_u(optarg, 1, 3600, &count)) { goto usage; } break;
        case 'i': if (parse_u(optarg, 100, 60000, &ivl)) { goto usage; } break;
        case 't': if (parse_u(optarg, 1, 1000000, &tau_us)) { goto usage; } break;
        case 'B': if (parse_u(optarg, 1, 1000, &burst)) { goto usage; } break;
        default: goto usage;
        }
    }
    if ((name == NULL) == (mirror == NULL)) {
        goto usage;
    }

    if (mirror != NULL) {
        irqf_rec_t r;
        irqf_mirror_st_t st = irqf_mirror_read(mirror, &r);
        if (st == IRQF_MIRROR_ABSENT) {
            printf("mirror %s: ABSENT (no fault record has been written)\n", mirror);
            return 1;
        }
        if (st == IRQF_MIRROR_CORRUPT) {
            printf("mirror %s: CORRUPT (unreadable, short, or bad magic/version/CRC; the driver treats this as LATCHED)\n", mirror);
            return 1;
        }
        char what[300];
        snprintf(what, sizeof what, "mirror %s", mirror);
        print_rec(what, &r);
        return 0;
    }

    char tn[256];
    snprintf(tn, sizeof tn, "%s.tele", name);
    const irqf_tele_t *t = map_ro(tn, sizeof(irqf_tele_t));
    const irqf_region_t *g = map_ro(name, sizeof(irqf_region_t));
    if (t == NULL || g == NULL) {
        return 1;
    }
    irqf_tele_data_t prev;
    int have_prev = 0;
    for (unsigned long k = 0; k < count; k++) {
        irqf_tele_data_t d;
        if (!irqf_tele_read(t, &d, 1000u)) {
            printf("telemetry %s: no consistent snapshot in 1000 tries (writer mid-update or died mid-write)\n", tn);
            return 1;
        }
        unsigned ph = atomic_load_explicit(&((irqf_region_t *)g)->phase, memory_order_acquire);
        uint64_t hb = atomic_load_explicit(&((irqf_region_t *)g)->heartbeat, memory_order_relaxed);
        printf("[%.3f s] state=%s strikes=%u reason=%s irqs=%" PRIu64 " passes=%" PRIu64 " holds=%" PRIu64
               " quarantines=%" PRIu64 " probes=%" PRIu64 " sentinel=%" PRIu64 " unproductive=%" PRIu64
               " early=%" PRIu64 " stale=%" PRIu64 " u1_viol=%" PRIu64 " | phase=%s heartbeat=%" PRIu64 "\n",
               (double)d.t_ns / 1e9, irqf_state_name((irqf_state_t)d.state), (unsigned)d.strikes,
               reason_name(d.reason), d.irqs, d.passes, d.holds, d.quarantines, d.probes,
               d.sentinel_passes, d.unproductive, d.early_timers, d.stale_timers, d.u1_violations,
               phase_name(ph), hb);
        if (have_prev && d.t_ns > prev.t_ns) {
            double dt = (double)(d.t_ns - prev.t_ns) / 1e9;
            printf("          rates over %.3f s: irqs/s=%.1f passes/s=%.1f holds/s=%.1f", dt,
                   (double)(d.irqs - prev.irqs) / dt, (double)(d.passes - prev.passes) / dt,
                   (double)(d.holds - prev.holds) / dt);
            if (tau_us != 0 && burst != 0) {
                printf("  | bucket bound: <= %lu + dt/tau = %.0f passes in this interval (tau=%lu us, B=%lu); observed %" PRIu64,
                       burst, (double)burst + dt * 1e6 / (double)tau_us, tau_us, burst, d.passes - prev.passes);
            }
            printf("\n");
        } else if (have_prev) {
            printf("          (snapshot unchanged: the driver publishes on state changes and passes)\n");
        }
        prev = d;
        have_prev = 1;
        if (k + 1 < count) {
            struct timespec ts = { (time_t)(ivl / 1000), (long)(ivl % 1000) * 1000000L };
            nanosleep(&ts, NULL);
        }
    }
    irqf_rec_t r;
    if (irqf_rec_load(g, &r)) {
        print_rec("shm latch record", &r);
    } else {
        printf("shm latch record: %s\n", irqf_rec_blank(g) ? "none written yet" : "no valid copy (corrupt)");
    }
    return 0;

usage:
    fprintf(stderr, "usage: irqf-tele -n /irqf.<name> [-c count 1..3600] [-i ms 100..60000] [-t tau_us -B burst]\n"
                    "       irqf-tele -m <mirror.rec>\n");
    return 2;
}
