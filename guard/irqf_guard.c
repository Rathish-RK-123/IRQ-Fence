/*
 * irqf_guard.c - irqf-guard: respawn supervisor with evidence-gated crash
 * counting (I1, T4) and heartbeat hang detection (RC1).
 *
 * Built natively on the QNX 8.0 target (see docs/BUILD_GUIDE.md). POSIX calls only.
 *
 *   irqf-guard [-n /irqf.ser9] [-m mirror] [-r max_restarts] [-w hang_ms]
 *              -- /data/IRQ-Fence/bin/devc-irqf <args>
 *
 * After each driver death the guard reads the phase byte in the shared
 * region. Only a death in phase SERVICE or RESET counts as device evidence
 * (I1): crashes++ is written to the record. crash_limit such deaths latch the
 * line; the driver then starts LATCHED and keeps the line masked. Deaths in
 * any other phase are the driver's own fault and are only restarted, with
 * exponential back-off so a crash loop cannot become a restart storm.
 *
 * Health monitoring (-w, default 1000 ms, 0 = off): the driver increments a
 * heartbeat in the shared region on every event-loop pass (at least every
 * 50 ms). If it stops advancing for hang_ms while the driver is past start-up,
 * the guard sends SIGABRT (catchable: the driver's fatal-signal handler masks
 * the UART source, DD-26) and, if the driver is still alive 200 ms later,
 * SIGKILL. The death is then classified by phase like any other: a hang in
 * SERVICE/RESET (a register access that never completes) is device evidence,
 * a hang anywhere else (e.g. the driver was stopped) is not.
 *
 * RC2 (-S name): status region of irqf-supervisor. The guard publishes its pid,
 * the current driver pid and a heartbeat (every 20 ms, also while backing
 * off), so the supervisor can detect a dead or hung guard and stop an orphaned
 * driver before restarting the guard (supervisor/irqf_sup.h).
 *
 * HAM: not available on this image (no ham, libham or <ha/ham.h>; see
 * docs/SUPERVISION_AND_RECOVERY.md). This guard is the supervision mechanism.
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

#include "../core/irqf_fsm.h"
#include "../telemetry/irqf_record.h"
#include "../telemetry/irqf_mirror.h"
#include "../supervisor/irqf_sup.h"

extern char **environ;

static volatile sig_atomic_t g_stop;
static irqf_sup_region_t *g_sup;     /* -S: supervisor status region, NULL = none */

static void sup_beat(void)
{
    if (g_sup != NULL) {
        atomic_fetch_add_explicit(&g_sup->guard_hb, 1u, memory_order_relaxed);
    }
}

static void sup_driver(pid_t pid)
{
    if (g_sup != NULL) {
        atomic_store_explicit(&g_sup->driver_pid, (int32_t)pid, memory_order_release);
    }
}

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

/* Back-off sleep that keeps the supervisor heartbeat going (RC2). */
static void sleep_beating(unsigned ms)
{
    for (unsigned left = ms; left != 0u && !g_stop;) {
        unsigned step = left < 20u ? left : 20u;
        sleep_ms(step);
        sup_beat();
        left -= step;
    }
}

/* Wait for the child, polling every 20 ms so the heartbeat can be checked.
 * Returns 0 with *status set when the child is reaped, -1 on a waitpid error. */
static int supervise(pid_t pid, irqf_region_t *g, unsigned hang_ms, int *status)
{
    uint64_t last_hb = atomic_load_explicit(&g->heartbeat, memory_order_relaxed);
    uint64_t last_change = mono_ns();
    int stage = 0;            /* 0 watching, 1 SIGABRT sent, 2 SIGKILL sent */
    uint64_t stage_t = 0u;
    int stop_sent = 0;
    for (;;) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid) {
            return 0;
        }
        if (r == -1 && errno != EINTR) {
            perror("irqf-guard: waitpid");
            return -1;
        }
        if (g_stop && !stop_sent) {
            (void)kill(pid, SIGTERM);       /* orderly stop: the driver exits 0 */
            stop_sent = 1;
        }
        uint64_t now = mono_ns();
        uint64_t hb = atomic_load_explicit(&g->heartbeat, memory_order_relaxed);
        if (hb != last_hb) {
            last_hb = hb;
            last_change = now;
        }
        uint8_t ph = atomic_load_explicit(&g->phase, memory_order_acquire);
        bool running_phase = ph == IRQF_PH_IDLE || ph == IRQF_PH_SERVICE || ph == IRQF_PH_RESET;
        if (hang_ms != 0u && running_phase && stage == 0 &&
            now - last_change > (uint64_t)hang_ms * 1000000ull) {
            printf("irqf-guard: HANG: no heartbeat for %llu ms in phase %u; sending SIGABRT\n",
                   (unsigned long long)((now - last_change) / 1000000ull), ph);
            fflush(stdout);
            (void)kill(pid, SIGABRT);
            stage = 1;
            stage_t = now;
        } else if (stage == 1 && now - stage_t > 200000000ull) {
            printf("irqf-guard: HANG: driver ignored SIGABRT; sending SIGKILL "
                   "(UART source may stay enabled, KNOWN_LIMITATIONS L-25)\n");
            fflush(stdout);
            (void)kill(pid, SIGKILL);
            stage = 2;
        }
        sup_beat();
        sleep_ms(20u);
    }
}

int main(int argc, char **argv)
{
    const char *name = "/irqf.ser9";
    const char *mirror = "/data/IRQ-Fence/var/irqf.rec";
    int max_restarts = 20;
    unsigned hang_ms = 1000u;
    int c;
    const char *supname = NULL;
    while ((c = getopt(argc, argv, "n:m:r:w:S:")) != -1) {
        char *e = NULL;
        unsigned long v;
        switch (c) {
        case 'n': name = optarg; break;
        case 'm': mirror = optarg; break;
        case 'S': supname = optarg; break;
        case 'r':                       /* RC2: strict (was atoi) */
            errno = 0;
            v = strtoul(optarg, &e, 10);
            if (errno != 0 || e == optarg || *e != '\0' || optarg[0] == '-' || v > 1000ul) {
                fprintf(stderr, "irqf-guard: -r must be 0..1000\n");
                return 2;
            }
            max_restarts = (int)v;
            break;
        case 'w':
            errno = 0;
            v = strtoul(optarg, &e, 10);
            if (errno != 0 || e == optarg || *e != '\0' || optarg[0] == '-' || v > 600000ul) {
                fprintf(stderr, "irqf-guard: -w must be 0 or 200..600000 ms\n");
                return 2;
            }
            hang_ms = (unsigned)v;
            break;
        default:
            fprintf(stderr, "usage: irqf-guard [-n shm] [-m mirror] [-r n] [-w hang_ms] [-S sup_shm] -- driver args...\n");
            return 2;
        }
    }
    if (optind >= argc || max_restarts < 0) {
        fprintf(stderr, "irqf-guard: no driver command given (or -r < 0)\n");
        return 2;
    }
    if (hang_ms != 0u && hang_ms < 200u) {
        fprintf(stderr, "irqf-guard: -w must be 0 or >= 200 ms (heartbeat period is 50 ms)\n");
        return 2;
    }
    char **child_argv = &argv[optind];

    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);        /* crash_limit comes from the same defaults as the FSM */

    int fd = shm_open(name, O_RDWR | O_CREAT, 0600);
    if (fd < 0 || ftruncate(fd, (off_t)sizeof(irqf_region_t)) != 0) {
        perror("irqf-guard: shm");
        return 1;
    }
    irqf_region_t *g = mmap(NULL, sizeof *g, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (g == MAP_FAILED) {
        perror("irqf-guard: mmap");
        return 1;
    }

    if (supname != NULL) {
        int sfd = shm_open(supname, O_RDWR, 0);
        void *sp = (sfd < 0) ? MAP_FAILED
                             : mmap(NULL, sizeof(irqf_sup_region_t), PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
        if (sfd >= 0) {
            close(sfd);
        }
        if (sp == MAP_FAILED || ((irqf_sup_region_t *)sp)->magic != IRQF_SUP_MAGIC) {
            fprintf(stderr, "irqf-guard: -S %s: no supervisor status region\n", supname);
            return 1;
        }
        g_sup = sp;
        atomic_store(&g_sup->guard_pid, (int32_t)getpid());
        sup_beat();
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    unsigned delay_ms = 100u;
    int restarts = 0;
    int rc_final = 0;
    for (;;) {
        atomic_store_explicit(&g->phase, (uint8_t)IRQF_PH_NONE, memory_order_release);
        pid_t pid;
        int rc = posix_spawn(&pid, child_argv[0], NULL, NULL, child_argv, environ);
        if (rc != 0) {
            fprintf(stderr, "irqf-guard: spawn %s: %s\n", child_argv[0], strerror(rc));
            rc_final = 1;
            break;
        }
        sup_driver(pid);
        printf("irqf-guard: spawned pid %d\n", (int)pid);
        fflush(stdout);
        uint64_t started = mono_ns();
        int status = 0;
        if (supervise(pid, g, hang_ms, &status) != 0) {
            rc_final = 1;
            break;
        }
        sup_driver(0);
        uint8_t ph = atomic_load_explicit(&g->phase, memory_order_acquire);
        if (WIFEXITED(status) && (WEXITSTATUS(status) == 0 || WEXITSTATUS(status) == 2)) {
            printf("irqf-guard: driver exited (status %d), not restarting\n", WEXITSTATUS(status));
            break;
        }
        bool evidence = irqf_phase_is_device_evidence(ph);
        printf("irqf-guard: driver died (%s %d) in phase %u -> %s\n",
               WIFSIGNALED(status) ? "signal" : "exit",
               WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status),
               ph, evidence ? "DEVICE EVIDENCE" : "driver fault");
        if (evidence) {
            irqf_rec_t r;
            memset(&r, 0, sizeof r);
            (void)irqf_rec_load(g, &r);
            uint16_t crashes = (uint16_t)(r.crashes + 1u);
            bool latch = crashes >= cfg.crash_limit;
            (void)irqf_rec_save(g, latch ? 1u : r.latched,
                                latch ? (uint8_t)IRQF_R_CRASHES : r.reason,
                                r.strikes, crashes, mono_ns());
            printf("irqf-guard: device-evidence crashes = %u%s\n", crashes,
                   latch ? " -> LATCHED" : "");
            /* L-09 fix: the mirror must carry the crash count too, or a reboot
             * (which clears shm) would forget a crash-latched line. */
            irqf_rec_t w;
            if (irqf_rec_load(g, &w) && !irqf_mirror_save(mirror, &w)) {
                fprintf(stderr, "irqf-guard: warning: mirror save to %s failed: %s\n",
                        mirror, strerror(errno));
            }
        }
        fflush(stdout);
        if (g_stop) {
            break;
        }
        if (restarts >= max_restarts) {
            /* audit R10: say so and fail, instead of silently returning 0 */
            printf("irqf-guard: restart limit (%d) reached; giving up, line left as recorded\n",
                   max_restarts);
            rc_final = 3;
            break;
        }
        restarts++;
        /* a long clean run resets the back-off */
        if (mono_ns() - started > 60000000000ull) {
            delay_ms = 100u;
        }
        sleep_beating(delay_ms);
        if (delay_ms < 5000u) {
            delay_ms *= 2u;
        }
    }
    fflush(stdout);
    munmap(g, sizeof *g);
    return rc_final;
}
