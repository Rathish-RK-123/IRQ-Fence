/*
 * irqf_supervisor.c - irqf-supervisor (RC2): starts and supervises irqf-guard.
 *
 *   irqf-supervisor [-n /irqf.sup] [-r max_failures] [-W window_s] [-w hang_ms]
 *                   -- /data/IRQ-Fence/bin/irqf-guard <guard args> -- <driver...>
 *   irqf-supervisor -q [-n /irqf.sup]      print the status region and exit
 *
 * The supervisor inserts "-S <name>" after the guard path, so the guard
 * publishes its pid, its driver's pid and a heartbeat in the status region.
 * Policy: supervisor/irqf_sup.h (explicit state machine, bounded budget).
 *
 * On a guard FAILURE (signal, unexpected exit code, or heartbeat lost for
 * hang_ms -> SIGKILL) the driver the guard had started is orphaned and still
 * owns the interrupt line (EXCLUSIVE attach), so a new guard could not start a
 * new driver. RECOVERING therefore stops that driver first: SIGTERM (the
 * driver's orderly path: source off, record saved, line detached, exit 0) and
 * SIGKILL only if it is still alive 2 s later (KNOWN_LIMITATIONS L-25). The
 * latch record is never touched here: a guard failure is process evidence,
 * not device evidence, and the next driver reads the record it left.
 *
 * Not protected: the supervisor itself (nothing restarts it; HAM is absent
 * and the boot scripts are not modified), and a guard death at the exact
 * moment a driver dies in SERVICE (that device evidence is lost).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/wait.h>

#include "irqf_sup.h"

extern char **environ;

static volatile sig_atomic_t g_stop;

static void on_term(int s)
{
    (void)s;
    g_stop = 1;
}

static uint64_t mono_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void sleep_ms(unsigned ms)
{
    struct timespec d = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L };
    (void)nanosleep(&d, NULL);
}

static int alive(pid_t pid)
{
    return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM);
}

static int parse_u(const char *s, unsigned long long lo, unsigned long long hi,
                   unsigned long long *out)
{
    char *e = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &e, 10);
    if (errno != 0 || e == s || *e != '\0' || s[0] == '-' || v < lo || v > hi) {
        return -1;
    }
    *out = v;
    return 0;
}

static irqf_sup_region_t *map_status(const char *name, int create)
{
    int fd = shm_open(name, create ? (O_RDWR | O_CREAT) : O_RDONLY, 0600);
    if (fd < 0) {
        return NULL;
    }
    if (create && ftruncate(fd, (off_t)sizeof(irqf_sup_region_t)) != 0) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, sizeof(irqf_sup_region_t), create ? (PROT_READ | PROT_WRITE) : PROT_READ,
                   MAP_SHARED, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? NULL : (irqf_sup_region_t *)p;
}

static void say(irqf_sup_region_t *r, irqf_sup_fsm_t *f, const char *msg)
{
    atomic_store_explicit(&r->state, (uint32_t)f->state, memory_order_relaxed);
    printf("irqf-supervisor: [%s] %s\n", irqf_sup_state_name(f->state), msg);
    fflush(stdout);
}

static int query(const char *name)
{
    irqf_sup_region_t *r = map_status(name, 0);
    if (r == NULL || r->magic != IRQF_SUP_MAGIC) {
        fprintf(stderr, "irqf-supervisor: no status region %s\n", name);
        return 1;
    }
    printf("state=%s guard_pid=%d driver_pid=%d guard_hb=%llu guard_starts=%u guard_failures=%u "
           "guard_hangs=%u orphan_stops=%u orphan_kills=%u last_end=%s\n",
           irqf_sup_state_name((irqf_sup_state_t)atomic_load(&r->state)),
           (int)atomic_load(&r->guard_pid), (int)atomic_load(&r->driver_pid),
           (unsigned long long)atomic_load(&r->guard_hb),
           atomic_load(&r->guard_starts), atomic_load(&r->guard_failures),
           atomic_load(&r->guard_hangs), atomic_load(&r->orphan_stops),
           atomic_load(&r->orphan_kills),
           irqf_sup_end_name((irqf_sup_end_t)atomic_load(&r->last_end)));
    return 0;
}

/* Stop the driver a failed guard left behind (not our child: poll kill(0)). */
static void stop_orphan(irqf_sup_region_t *r)
{
    pid_t d = (pid_t)atomic_load_explicit(&r->driver_pid, memory_order_acquire);
    if (!alive(d)) {
        atomic_store(&r->driver_pid, 0);
        return;
    }
    printf("irqf-supervisor: stopping orphaned driver pid %d (SIGTERM, orderly)\n", (int)d);
    fflush(stdout);
    (void)kill(d, SIGTERM);
    atomic_fetch_add(&r->orphan_stops, 1u);
    for (int i = 0; i < 100 && alive(d); i++) {
        sleep_ms(20u);
    }
    if (alive(d)) {
        printf("irqf-supervisor: driver %d ignored SIGTERM; SIGKILL "
               "(UART source may stay enabled until the next start, L-25)\n", (int)d);
        (void)kill(d, SIGKILL);
        atomic_fetch_add(&r->orphan_kills, 1u);
        for (int i = 0; i < 100 && alive(d); i++) {
            sleep_ms(20u);
        }
    }
    printf("irqf-supervisor: orphaned driver %d %s\n", (int)d, alive(d) ? "STILL ALIVE" : "gone");
    atomic_store(&r->driver_pid, 0);
}

int main(int argc, char **argv)
{
    const char *name = "/irqf.sup";
    unsigned hang_ms = 1000u;
    int do_query = 0;
    irqf_sup_policy_t pol;
    irqf_sup_policy_defaults(&pol);
    int c;
    while ((c = getopt(argc, argv, "n:r:W:w:q")) != -1) {
        unsigned long long v = 0u;
        switch (c) {
        case 'n': name = optarg; break;
        case 'q': do_query = 1; break;
        case 'r':
            if (parse_u(optarg, 0u, 1000u, &v) != 0) { fprintf(stderr, "irqf-supervisor: -r 0..1000\n"); return 2; }
            pol.max_failures = (unsigned)v; break;
        case 'W':
            if (parse_u(optarg, 1u, 86400u, &v) != 0) { fprintf(stderr, "irqf-supervisor: -W 1..86400 s\n"); return 2; }
            pol.window_ns = v * 1000000000ull; break;
        case 'w':
            if (parse_u(optarg, 200u, 600000u, &v) != 0) { fprintf(stderr, "irqf-supervisor: -w 200..600000 ms\n"); return 2; }
            hang_ms = (unsigned)v; break;
        default:
            fprintf(stderr, "usage: irqf-supervisor [-n shm] [-r max_failures] [-W window_s] [-w hang_ms] -- guard args...\n"
                            "       irqf-supervisor -q [-n shm]\n");
            return 2;
        }
    }
    if (do_query) {
        return query(name);
    }
    if (optind >= argc) {
        fprintf(stderr, "irqf-supervisor: no guard command given\n");
        return 2;
    }

    /* guard argv = guard_path -S name <rest> */
    int gargc = argc - optind;
    char **gargv = calloc((size_t)gargc + 3u, sizeof *gargv);
    if (gargv == NULL) {
        return 1;
    }
    gargv[0] = argv[optind];
    gargv[1] = "-S";
    gargv[2] = (char *)name;
    for (int i = 1; i < gargc; i++) {
        gargv[i + 2] = argv[optind + i];
    }

    irqf_sup_region_t *r = map_status(name, 1);
    if (r == NULL) {
        perror("irqf-supervisor: status shm");
        free(gargv);
        return 1;
    }
    memset(r, 0, sizeof *r);
    r->version = IRQF_SUP_VERSION;
    r->magic = IRQF_SUP_MAGIC;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    irqf_sup_fsm_t f;
    irqf_sup_init(&f, &pol, mono_ns());
    printf("irqf-supervisor: policy: max %u guard failures per %llu s, back-off %llu..%llu ms, "
           "guard heartbeat timeout %u ms\n", pol.max_failures,
           (unsigned long long)(pol.window_ns / 1000000000ull),
           (unsigned long long)(pol.backoff_min_ns / 1000000ull),
           (unsigned long long)(pol.backoff_max_ns / 1000000ull), hang_ms);
    int rc_final = 0;

    while (f.state != IRQF_SUP_STOPPED && f.state != IRQF_SUP_GAVE_UP) {
        if (f.state == IRQF_SUP_BACKOFF) {
            if (g_stop) {
                irqf_sup_on_stop(&f);
                break;
            }
            if (!irqf_sup_restart_due(&f, mono_ns())) {
                sleep_ms(20u);
                continue;
            }
        }
        /* STARTING */
        atomic_store(&r->guard_pid, 0);
        atomic_store(&r->driver_pid, 0);
        pid_t gpid;
        int sr = posix_spawn(&gpid, gargv[0], NULL, NULL, gargv, environ);
        if (sr != 0) {
            fprintf(stderr, "irqf-supervisor: spawn %s: %s\n", gargv[0], strerror(sr));
            atomic_store(&r->last_end, (int32_t)IRQF_SUP_END_FAILURE);
            irqf_sup_on_end(&f, IRQF_SUP_END_FAILURE, mono_ns());
            atomic_fetch_add(&r->guard_failures, 1u);
            irqf_sup_on_recovered(&f, mono_ns());
            say(r, &f, "guard could not be spawned");
            continue;
        }
        irqf_sup_on_started(&f, mono_ns());
        atomic_fetch_add(&r->guard_starts, 1u);
        char msg[128];
        snprintf(msg, sizeof msg, "guard started, pid %d (start #%u)", (int)gpid,
                 atomic_load(&r->guard_starts));
        say(r, &f, msg);

        /* RUNNING: watch exit and heartbeat */
        uint64_t last_hb = atomic_load_explicit(&r->guard_hb, memory_order_relaxed);
        uint64_t last_change = mono_ns();   /* start-up grace = hang_ms */
        int hang_killed = 0, stop_sent = 0, status = 0;
        for (;;) {
            pid_t w = waitpid(gpid, &status, WNOHANG);
            if (w == gpid) {
                break;
            }
            if (w == -1 && errno != EINTR) {
                perror("irqf-supervisor: waitpid");
                status = 0;
                break;
            }
            if (g_stop && !stop_sent) {
                say(r, &f, "SIGTERM: stopping the guard (it stops the driver)");
                (void)kill(gpid, SIGTERM);
                stop_sent = 1;
            }
            uint64_t now = mono_ns();
            uint64_t hb = atomic_load_explicit(&r->guard_hb, memory_order_relaxed);
            if (hb != last_hb) {
                last_hb = hb;
                last_change = now;
            } else if (!hang_killed && !stop_sent &&
                       now - last_change > (uint64_t)hang_ms * 1000000ull) {
                printf("irqf-supervisor: GUARD HANG: no heartbeat for %llu ms; SIGKILL guard %d\n",
                       (unsigned long long)((now - last_change) / 1000000ull), (int)gpid);
                fflush(stdout);
                (void)kill(gpid, SIGKILL);   /* a hung guard cannot be asked politely */
                atomic_fetch_add(&r->guard_hangs, 1u);
                hang_killed = 1;
            }
            sleep_ms(20u);
        }
        irqf_sup_end_t end = irqf_sup_classify(WIFEXITED(status), WIFEXITED(status) ? WEXITSTATUS(status) : 0,
                                               WIFSIGNALED(status), hang_killed != 0);
        atomic_store(&r->last_end, (int32_t)end);
        if (stop_sent) {
            irqf_sup_on_stop(&f);
            stop_orphan(r);                  /* in case the guard died before its driver */
            say(r, &f, "stopped by operator");
            break;
        }
        irqf_sup_on_end(&f, end, mono_ns());
        snprintf(msg, sizeof msg, "guard pid %d ended: %s%s", (int)gpid, irqf_sup_end_name(end),
                 irqf_sup_is_failure(end) ? " -> PROCESS evidence (latch record untouched)" : "");
        say(r, &f, msg);
        if (f.state == IRQF_SUP_RECOVERING) {
            atomic_fetch_add(&r->guard_failures, 1u);
            stop_orphan(r);
            irqf_sup_on_recovered(&f, mono_ns());
            if (f.state == IRQF_SUP_BACKOFF) {
                snprintf(msg, sizeof msg, "guard failure %u of %u in this window; restart in %llu ms",
                         f.failures, pol.max_failures,
                         (unsigned long long)((f.restart_at_ns - mono_ns()) / 1000000ull));
                say(r, &f, msg);
            }
        }
        if (f.state == IRQF_SUP_STOPPED) {
            rc_final = (end == IRQF_SUP_END_GUARD_GAVE_UP) ? 3 : (end == IRQF_SUP_END_CONFIG) ? 2 : 0;
        }
    }
    if (f.state == IRQF_SUP_GAVE_UP) {
        say(r, &f, "guard failure budget exhausted: giving up (line left as the record says; "
                   "operator action needed)");
        rc_final = 4;
    }
    atomic_store(&r->state, (uint32_t)f.state);
    printf("irqf-supervisor: final state=%s guard_starts=%u guard_failures=%u guard_hangs=%u "
           "orphan_stops=%u orphan_kills=%u rc=%d\n", irqf_sup_state_name(f.state),
           atomic_load(&r->guard_starts), atomic_load(&r->guard_failures),
           atomic_load(&r->guard_hangs), atomic_load(&r->orphan_stops),
           atomic_load(&r->orphan_kills), rc_final);
    fflush(stdout);
    free(gargv);
    return rc_final;
}
