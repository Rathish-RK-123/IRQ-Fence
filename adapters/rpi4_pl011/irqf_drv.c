/*
 * irqf_drv.c - devc-irqf: IRQ-Fence fenced PL011 driver for QNX OS 8.0 (AArch64).
 *
 * STATUS: built natively on the QNX 8.0 target (QNX clang 22.1.8, -Werror),
 * deployed and verified on the BCM2711 (docs/TEST_RESULTS.md). Every QNX call
 * below is checked against the installed 8.0 headers in docs/API_REFERENCE.md.
 * Hardware tests use the PL011 internal loopback (no pins).
 *
 * Structure (proposal section 2, adapted for the Pi 4, DD-01..DD-03):
 *   - one handler thread (this main thread) owns the registers (I3) and
 *     blocks only in MsgReceivePulse();
 *   - interrupt, token/backoff timer, 50 ms sentinel and stop all arrive as
 *     pulses on one private channel;
 *   - the portable FSM (core/irqf_fsm.c) decides; this file only executes
 *     its actions.
 *
 * Safety (directive section 2 / HARDWARE_ADAPTATION.md):
 *   - base address and interrupt number are mandatory: no defaults;
 *   - only the five BCM2711 PL011 bases are accepted, and UART0 (often the
 *     console/Bluetooth UART) is refused unless -U is given;
 *   - attach is EXCLUSIVE: if the kernel lacks the flag, the build fails
 *     unless IRQF_ALLOW_NONEXCLUSIVE is defined, because masking a shared
 *     line would starve the other driver on it.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/siginfo.h>

#include "../../core/irqf_fsm.h"
#include "../../telemetry/irqf_mirror.h"
#include "../../telemetry/irqf_record.h"
#include "../../telemetry/irqf_tele.h"
#include "pl011.h"
#include "irqf_dev.h"
#include "../../core/irqf_stats.h"

#if !defined(_NTO_INTR_FLAGS_EXCLUSIVE) && !defined(IRQF_ALLOW_NONEXCLUSIVE)
#error "_NTO_INTR_FLAGS_EXCLUSIVE not in headers: refusing to build a driver that could share a line"
#endif

#define CODE_IRQ      (_PULSE_CODE_MINAVAIL + 0)
#define CODE_TIMER    (_PULSE_CODE_MINAVAIL + 1)
#define CODE_SENTINEL (_PULSE_CODE_MINAVAIL + 2)
#define CODE_STOP     (_PULSE_CODE_MINAVAIL + 3)
#define CODE_RESET    (_PULSE_CODE_MINAVAIL + 4)
#define CODE_TX       (_PULSE_CODE_MINAVAIL + 5)   /* a client wrote to the TX ring */
#define CODE_CFG      (_PULSE_CODE_MINAVAIL + 6)   /* RC2: pty bridge requests a new line format */

#define SENTINEL_NS   50000000ull   /* I5: 50 ms */

static const uint64_t k_bases[] = {
    0xFE201000ull, /* UART0 - refused without -U */
    0xFE201400ull, /* UART2 */
    0xFE201600ull, /* UART3 */
    0xFE201800ull, /* UART4 */
    0xFE201A00ull  /* UART5 */
};

typedef struct {
    uint64_t base;
    int      irq;
    int      allow_uart0;
    int      loopback;
    int      gen_bytes;      /* loopback bytes to inject per sentinel tick */
    int      stuck_test;     /* synthetic stuck source (IRQF_TEST builds only) */
    int      duration_s;     /* 0 = run until SIGTERM */
    int      cpu;            /* runmask CPU, -1 = none */
    int      prio;
    int      fifo_only;      /* 1 (default): plain SCHED_FIFO; 0 with -S: sporadic server */
    int      ss_low;         /* -S n: sporadic low priority (11..prio-1) */
    int      crash_at;       /* -K n (IRQF_TEST only): SIGSEGV inside the n-th service pass */
    int      hang_at;        /* -H n (IRQF_TEST only): spin forever inside the n-th service pass */
    int      tick_timers;    /* -T: do not request TIMER_PRECISE (coarse-timer test) */
    const char *ledger;      /* -l path: admit this line in the ledger before attaching (I2) */
    uint64_t cost_ns;        /* -c ns: declared c + c_o per pass for the ledger (default 40000) */
    const char *dev_path;    /* -s path: client data path (e.g. /dev/ser9) */
    const char *pty_file;    /* -P file: RC2 pty bridge; the tty name is written to file ("-" = none) */
    long     drop_uid, drop_gid;   /* -u uid:gid: run as this user after setup (-1 = stay) */
    const char *shm_name;
    const char *mirror;
    uint32_t ibrd, fbrd;
    irqf_cfg_t cfg;
} opts_t;

/* State-transition trace (printed at exit): measured on-target evidence for
 * quarantine latency and the backoff sequence. Handler thread only. */
#define TRACE_MAX 64
static struct { uint64_t t_ns; uint8_t state; uint8_t strikes; } g_trace[TRACE_MAX];
static unsigned g_ntrace;
static uint64_t g_first_irq_ns;   /* first IRQ of the current episode */
static uint64_t g_contained_ns;   /* MASK+SOURCE_OFF completed for this episode */
static uint64_t g_save_n, g_save_sum, g_save_max;   /* latch persistence cost */
static uint64_t g_svc_n, g_svc_ns_sum, g_svc_ns_max;   /* E3: measured c */
/* re-delivery latency: UNMASK -> next IRQ pulse received (diagnostic) */
static uint64_t g_unmask_ns, g_rd_n, g_rd_sum, g_rd_min = UINT64_MAX, g_rd_max;
static uint64_t g_rd_hist[5];      /* <10us <100us <1ms <2ms >=2ms */
/* token/backoff timer lateness: pulse receipt - armed deadline (diagnostic) */
static uint64_t g_tl_n, g_tl_sum, g_tl_max, g_tl_hist[5];
/* first-episode event timeline (diagnostic): kind I=irq T=timer S=service */
#define EVT_MAX 160
static struct { uint64_t t; char kind; uint8_t state; uint16_t holds; uint32_t mis; uint32_t tokens; } g_evt[EVT_MAX];
static unsigned g_nevt; static int g_evt_on = 1;
static uint64_t now_ns(void);
static void evt(char k, const irqf_fsm_t *f, uint32_t mis)
{
    if (g_evt_on && g_nevt < EVT_MAX) {
        g_evt[g_nevt].t = now_ns(); g_evt[g_nevt].kind = k; g_evt[g_nevt].state = (uint8_t)f->state;
        g_evt[g_nevt].holds = (uint16_t)f->hold_count; g_evt[g_nevt].mis = mis; g_evt[g_nevt].tokens = f->bucket.tokens;
        g_nevt++;
    }
}

static int g_coid = -1;

/* Audit L3: if the driver dies (SIGSEGV etc.) with the UART source enabled,
 * nothing turned the source off (measured: IMSC stayed 0x450 after a crash,
 * evidence/hw/L3_crash_leaves_source_baseline.txt). The handler masks the
 * source in the UART itself (one store), then dies by the same signal
 * (SA_RESETHAND), so the guard still sees the signal and the phase byte. */
static volatile uint32_t *volatile g_crash_regs;

static void crash_handler(int sig)
{
    volatile uint32_t *r = g_crash_regs;
    if (r != NULL) {
        pl011_quiesce_regs(r);
    }
    (void)raise(sig);   /* blocked until return, then the default action applies */
}

static void install_crash_handler(void)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    struct sigaction ca;
    memset(&ca, 0, sizeof ca);
    ca.sa_handler = crash_handler;
    ca.sa_flags = SA_RESETHAND;
    (void)sigemptyset(&ca.sa_mask);
    for (size_t i = 0u; i < sizeof sigs / sizeof sigs[0]; i++) {
        (void)sigaction(sigs[i], &ca, NULL);
    }
}
static irqf_region_t *g_region;
#ifdef IRQF_TEST
static volatile sig_atomic_t g_hang_spin = 1;   /* -H: synthetic hung register access */
#endif
static irqf_dev_t g_dev = { .io_coid = -1 };
static int g_dev_on;
/* RC2 timing instrumentation (CLOCK_MONOTONIC; percentiles printed at exit).
 * These are user-space observations: "pulse receipt" is when MsgReceivePulse
 * returned in this thread, NOT the kernel interrupt entry (not measurable
 * without kernel instrumentation; docs/REAL_TIME_PERFORMANCE_RC2.md). */
enum { ST_SVC, ST_WAKE, ST_TURN, ST_TL, ST_RD, ST_QDEC, ST_SAVE, ST_CONTAIN, ST_PERSIST, ST_N };
static const char *const k_st_name[ST_N] = {
    "service pass (registers + FSM work)",
    "pulse receipt -> service start",
    "pulse receipt -> InterruptUnmask done",
    "timer lateness (receipt - deadline)",
    "unmask -> next IRQ pulse (re-delivery)",
    "pulse receipt -> source off (containment pass)",
    "latch record persistence (shm + mirror fsync)",
    "episode: first IRQ -> mask+source off",
    "episode: first IRQ -> record persisted",
};
static irqf_stats_t g_st[ST_N];
static uint64_t g_pulse_t;
static int g_pulse_code = -1;
/* RC2 D14: one byte through the internal loopback with interrupts masked
 * (called right after pl011_setup, IMSC = 0). Proves that the transmitter
 * shifts and the receiver samples, which no register read-back can show.
 * One frame is ~87 us at 115200; the wait is bounded at 5 ms. */
static bool loopback_selftest(pl011_t *u, uint64_t *took_ns)
{
    volatile uint32_t *r = u->regs;
    uint64_t t0 = now_ns();
    r[PL011_DR / 4u] = 0x5Au;
    for (;;) {
        uint64_t t = now_ns() - t0;
        if ((r[PL011_FR / 4u] & PL011_FR_RXFE) == 0u) {
            uint32_t b = r[PL011_DR / 4u];
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            *took_ns = t;
            return (b & 0xFFFu) == 0x5Au;      /* no error bits, right byte */
        }
        if (t > 5000000ull) {
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] & ~PL011_LCRH_FEN;   /* flush the stuck byte */
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] | PL011_LCRH_FEN;
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            *took_ns = t;
            return false;
        }
    }
}
static uint64_t g_selftest_fail;

static uint32_t g_fmt_packed;      /* RC2: line format applied through termios (0 = default) */
static uint64_t g_cfg_ok, g_cfg_fail;

static uint64_t now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void set_phase(uint8_t ph)
{
    if (g_region != NULL) {
        atomic_store_explicit(&g_region->phase, ph, memory_order_release);
    }
}

static void usage(void)
{
    fprintf(stderr,
        "usage: devc-irqf -b <phys_base> -i <intr> [options]\n"
        "  -b hex   PL011 base (BCM2711: fe201400 fe201600 fe201800 fe201a00; fe201000 needs -U)\n"
        "  -i n     interrupt vector as QNX numbers it (check 'pidin irqs')\n"
        "  -U       allow UART0 (0xfe201000)\n"
        "  -L       internal loopback (UARTCR.LBE), no pins driven\n"
        "  -g n     inject n loopback bytes per 50 ms tick (real RX interrupts)\n"
        "  -x       synthetic stuck source (IRQF_TEST build only)\n"
        "  -d s     run for s seconds then stop\n"
        "  -t us    tau in microseconds (default 250)\n"
        "  -B n     burst (default 4)\n"
        "  -C cpu   bind handler thread to cpu\n"
        "  -p prio  handler priority (default 20)\n"
        "  -n name  shared memory name (default /irqf.ser9)\n"
        "  -m path  latch mirror file (default /data/IRQ-Fence/var/irqf.rec)\n"
        "  -F       plain SCHED_FIFO (the default since RC1; kept for compatibility)\n"
        "  -S n     SCHED_SPORADIC 2 ms / 10 ms with low priority n (11..prio-1; see D13)\n"
        "  -K n     SIGSEGV inside the n-th service pass (IRQF_TEST build only; S3)\n"
        "  -l path  admit this line in the ledger (e.g. /dev/irqf/ledger) before attaching (needs -C)\n"
        "  -c ns    declared cost c + c_o per pass for the ledger (default 40000)\n"
        "  -s path  serve RX/TX to clients at path (e.g. /dev/ser9; raw bytes, not io-char)\n"
        "  -P file  serve RX/TX through a pty (genuine io-char tty of devc-pty: termios/stty);\n"
        "           the tty name (/dev/ttypN) is written to file (\"-\": printed only)\n"
        "  -u u:g   after setup run as uid u, gid g, keeping only IO, INTERRUPT and\n"
        "           HIGH_RESOLUTION_TIMER (least privilege)\n"
        "  -T       tick timers only (no TIMER_PRECISE; coarse-timer test)\n"
        "  -H n     spin forever inside the n-th service pass (IRQF_TEST build only; hang test)\n");
}

/* Strict decimal parse in [lo, hi]; returns -1 on any error. */
static int parse_range(const char *s, unsigned long long lo, unsigned long long hi,
                       unsigned long long *out)
{
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || s[0] == '-' || v < lo || v > hi) {
        return -1;
    }
    *out = v;
    return 0;
}

static int parse(int argc, char **argv, opts_t *o)
{
    int c;
    memset(o, 0, sizeof *o);
    o->irq = -1;
    o->cpu = -1;
    o->prio = 20;
    o->shm_name = "/irqf.ser9";
    o->mirror = "/data/IRQ-Fence/var/irqf.rec";
    o->ibrd = 26u;  /* 115200 baud at an assumed 48 MHz UARTCLK (DD-09) */
    o->fbrd = 3u;
    irqf_cfg_defaults(&o->cfg);
    o->cost_ns = 40000u;   /* proposal: c = 30 us + c_o = 10 us (measured c <= 7 us) */
    o->drop_uid = o->drop_gid = -1;
    o->fifo_only = 1;      /* D13: plain FIFO unless -S is given */
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1 || ncpu > 32) {
        ncpu = 1;
    }
    unsigned long long v = 0u;
    /* Audit D-A/D-N: every numeric option is range-checked. Before, -C 40 was a
     * shift past the width of int (undefined behaviour), -t could overflow, and
     * malformed numbers silently became 0. */
#define NUM(lo, hi) do { if (parse_range(optarg, (lo), (hi), &v) != 0) { \
        fprintf(stderr, "devc-irqf: -%c %s: expected an integer in [%llu, %llu]\n", \
                c, optarg, (unsigned long long)(lo), (unsigned long long)(hi)); return -1; } } while (0)
    while ((c = getopt(argc, argv, "b:i:ULg:xd:t:B:C:p:n:m:FS:K:l:c:s:u:TH:P:")) != -1) {
        switch (c) {
        case 'b': o->base = strtoull(optarg, NULL, 16); break;   /* checked against k_bases */
        case 'i': NUM(0u, 4095u); o->irq = (int)v; break;
        case 'U': o->allow_uart0 = 1; break;
        case 'L': o->loopback = 1; break;
        case 'g': NUM(0u, 32u); o->gen_bytes = (int)v; break;
        case 'x': o->stuck_test = 1; break;
        case 'd': NUM(0u, 86400u); o->duration_s = (int)v; break;
        case 't': NUM(1u, 1000000u); o->cfg.tau_ns = v * 1000ull; break;
        case 'B': NUM(1u, 64u); o->cfg.burst = (uint32_t)v; break;
        case 'C': NUM(0u, (unsigned long long)(ncpu - 1)); o->cpu = (int)v; break;
        case 'p': NUM(1u, 254u); o->prio = (int)v; break;
        case 'n': o->shm_name = optarg; break;
        case 'm': o->mirror = optarg; break;
        case 'F': o->fifo_only = 1; break;
        case 'S': NUM(11u, 253u); o->ss_low = (int)v; o->fifo_only = 0; break;
        case 'l': o->ledger = optarg; break;
        case 'c': NUM(1u, 10000000000ull); o->cost_ns = v; break;
        case 's': o->dev_path = optarg; break;
        case 'P': o->pty_file = optarg; break;
        case 'T': o->tick_timers = 1; break;
        case 'u': {
            char *e1 = NULL, *e2 = NULL;
            long u = strtol(optarg, &e1, 10);
            long g = (e1 != NULL && *e1 == ':') ? strtol(e1 + 1, &e2, 10) : -1;
            if (e1 == NULL || e1 == optarg || *e1 != ':' || e2 == NULL || *e2 != '\0' || u <= 0 || g <= 0) {
                fprintf(stderr, "devc-irqf: -u needs uid:gid, both > 0 (never root)\n");
                return -1;
            }
            o->drop_uid = u;
            o->drop_gid = g;
            break;
        }
#ifdef IRQF_TEST
        case 'K': NUM(1u, 1000000u); o->crash_at = (int)v; break;
        case 'H': NUM(1u, 1000000u); o->hang_at = (int)v; break;
#endif
        default: usage(); return -1;
        }
    }
#undef NUM
    if (!o->fifo_only && o->ss_low >= o->prio) {
        fprintf(stderr, "devc-irqf: -S low priority must be below -p (%d)\n", o->prio);
        return -1;
    }
    if (o->pty_file != NULL && (o->dev_path != NULL || !o->loopback)) {
        fprintf(stderr, "devc-irqf: -P needs -L and excludes -s (one consumer per ring)\n");
        return -1;
    }
    if (o->dev_path != NULL && !o->loopback) {
        /* RC1 scope: UART2's pins are not muxed on this board and changing the
         * pin multiplexing needs the owner's approval, so the data path is
         * only offered with the internal loopback. */
        fprintf(stderr, "devc-irqf: -s is only allowed together with -L in this release\n");
        return -1;
    }
    if (o->ledger != NULL && o->cpu < 0) {
        /* audit D-B: the admission names a CPU; without -C the handler could
         * run on any CPU and the ledger would account the wrong one */
        fprintf(stderr, "devc-irqf: -l needs -C cpu (the admission is per CPU)\n");
        return -1;
    }
    int known = 0;
    for (size_t i = 0; i < sizeof k_bases / sizeof k_bases[0]; i++) {
        known |= (o->base == k_bases[i]);
    }
    if (!known || o->irq < 0) {
        fprintf(stderr, "devc-irqf: -b must be a BCM2711 PL011 base and -i is required\n");
        usage();
        return -1;
    }
    if (o->base == k_bases[0] && !o->allow_uart0) {
        fprintf(stderr, "devc-irqf: refusing UART0 (console/BT UART) without -U\n");
        return -1;
    }
#ifndef IRQF_TEST
    if (o->stuck_test) {
        fprintf(stderr, "devc-irqf: -x needs a build with -DIRQF_TEST\n");
        return -1;
    }
#endif
    if (o->stuck_test && !o->loopback) {
        fprintf(stderr, "devc-irqf: -x is only allowed together with -L\n");
        return -1;
    }
    if (o->cfg.tau_ns == 0u || o->cfg.burst == 0u) {
        fprintf(stderr, "devc-irqf: tau and burst must be > 0\n");
        return -1;
    }
    return 0;
}

static irqf_region_t *map_region(const char *name)
{
    int fd = shm_open(name, O_RDWR | O_CREAT, 0600);
    if (fd < 0) {
        perror("shm_open");
        return NULL;
    }
    if (ftruncate(fd, (off_t)sizeof(irqf_region_t)) != 0) {
        perror("ftruncate");
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, sizeof(irqf_region_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? NULL : (irqf_region_t *)p;
}

static irqf_tele_t *map_tele(const char *name)
{
    char tn[128];
    snprintf(tn, sizeof tn, "%s.tele", name);
    int fd = shm_open(tn, O_RDWR | O_CREAT, 0640);
    if (fd < 0) {
        return NULL;
    }
    if (ftruncate(fd, (off_t)sizeof(irqf_tele_t)) != 0) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, sizeof(irqf_tele_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return (p == MAP_FAILED) ? NULL : (irqf_tele_t *)p;
}

static void publish(irqf_tele_t *t, const irqf_fsm_t *f)
{
    if (t == NULL) {
        return;
    }
    irqf_tele_data_t d;
    memset(&d, 0, sizeof d);
    d.state = (uint8_t)f->state;
    d.strikes = (uint8_t)f->strikes;
    d.crashes = (uint16_t)f->crashes;
    d.reason = (uint32_t)f->last_reason;
    d.t_ns = now_ns();
    d.irqs = f->ctr.irqs;
    d.passes = f->ctr.passes;
    d.holds = f->ctr.holds;
    d.quarantines = f->ctr.quarantines;
    d.probes = f->ctr.probes;
    d.stale_timers = f->ctr.stale_timers;
    d.early_timers = f->ctr.early_timers;
    d.unproductive = f->ctr.unproductive;
    d.sentinel_passes = f->ctr.sentinel_passes;
    d.u1_violations = f->ctr.u1_violations;
    irqf_tele_write(t, &d);
}

static void save_record(const opts_t *o, const irqf_fsm_t *f)
{
    irqf_rec_t r;
    (void)irqf_rec_save(g_region, f->state == IRQF_LATCHED, (uint8_t)f->last_reason,
                        (uint16_t)f->strikes, (uint16_t)f->crashes, now_ns());
    if (irqf_rec_load(g_region, &r) && !irqf_mirror_save(o->mirror, &r)) {
        fprintf(stderr, "devc-irqf: warning: mirror save to %s failed: %s\n",
                o->mirror, strerror(errno));
    }
}

/* SIGTERM/SIGINT are blocked in all threads; this thread turns them into a pulse. */
static void *sig_thread(void *arg)
{
    sigset_t *set = arg;
    int sig = 0;
    while (sigwait(set, &sig) == 0) {
        if (sig == SIGHUP) {
            (void)MsgSendPulse(g_coid, -1, CODE_RESET, 0);   /* operator RESET */
        } else {
            (void)MsgSendPulse(g_coid, -1, CODE_STOP, 0);
            break;
        }
    }
    return NULL;
}

/* Token timers want sub-tick precision (tau = 250 us vs a 1 ms system tick,
 * measured on the target). TIMER_PRECISE is in the QNX 8.0 <time.h> and needs
 * PROCMGR_AID_HIGH_RESOLUTION_TIMER; if refused we fall back to tick timers,
 * which the windowed detector (DD-04r) tolerates. */
static int g_precise = 1;

static int arm_oneshot(timer_t tid, uint64_t deadline)
{
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec = (time_t)(deadline / 1000000000ull);
    it.it_value.tv_nsec = (long)(deadline % 1000000000ull);
#ifdef TIMER_PRECISE
    if (g_precise) {
        if (timer_settime(tid, TIMER_ABSTIME | TIMER_PRECISE, &it, NULL) == 0) {
            return 0;
        }
        fprintf(stderr, "devc-irqf: TIMER_PRECISE refused (%s); using tick timers\n",
                strerror(errno));
        g_precise = 0;
    }
#endif
    return timer_settime(tid, TIMER_ABSTIME, &it, NULL);
}

/* Least privilege (RC1, gate E11): keep, for the non-root identity we are
 * about to take, only the abilities the event loop still needs, then drop to
 * uid:gid. InterruptMask/Unmask/Detach -> IO, INTERRUPT; TIMER_PRECISE ->
 * HIGH_RESOLUTION_TIMER. Everything else a root process may do (MEM_PHYS,
 * SPAWN, SETUID, ...) is not granted to non-root by default, so it is gone.
 * Names checked in the installed <sys/procmgr.h> (evidence/rc1/headers_rc1_apis.txt). */
static int drop_privileges(long uid, long gid)
{
    int r = procmgr_ability(0,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_LOCK | PROCMGR_AID_IO,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_LOCK | PROCMGR_AID_INTERRUPT,
        PROCMGR_ADN_NONROOT | PROCMGR_AOP_ALLOW | PROCMGR_AOP_LOCK | PROCMGR_AID_HIGH_RESOLUTION_TIMER,
        PROCMGR_AID_EOL);
    if (r != EOK) {
        fprintf(stderr, "devc-irqf: procmgr_ability (keep for non-root) failed: %s\n",
                strerror(r == -1 ? errno : r));
        return -1;
    }
    if (setgid((gid_t)gid) != 0 || setuid((uid_t)uid) != 0) {
        perror("devc-irqf: setgid/setuid");
        return -1;
    }
    if (getuid() == 0 || geteuid() == 0) {
        fprintf(stderr, "devc-irqf: still root after setuid\n");
        return -1;
    }
    fprintf(stderr, "devc-irqf: now uid %d gid %d; kept IO, INTERRUPT, HIGH_RESOLUTION_TIMER\n",
            (int)getuid(), (int)getgid());
    return 0;
}

/* Handler thread: move client TX bytes to the FIFO while the source is on. */
static void tx_pump(pl011_t *u)
{
    if (g_dev_on && u->imsc != 0u) {
        set_phase(IRQF_PH_SERVICE);     /* touching registers: a crash here is device evidence */
        (void)pl011_tx_pump(u);
        set_phase(IRQF_PH_IDLE);
    }
}

static int disarm_oneshot(timer_t tid)
{
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    return timer_settime(tid, 0, &it, NULL);
}

int main(int argc, char **argv)
{
    opts_t o;
    if (parse(argc, argv, &o) != 0) {
        return 2;
    }
    if (o.tick_timers) {
        g_precise = 0;
        fprintf(stderr, "devc-irqf: -T: tick timers only (TIMER_PRECISE not requested)\n");
    }

    /* Start-up budget check (proposal: (B + T_s/tau + 2)(c + c_o) <= C_s). */
    uint64_t demand = 0;
    if (!irqf_budget_check(&o.cfg, 10000000ull, 30000ull, 10000ull, 2000000ull, &demand)) {
        fprintf(stderr, "devc-irqf: budget check failed: demand %" PRIu64 " ns > 2 ms\n", demand);
        return 2;
    }

    /* Signals: block in every thread, handle in sig_thread. */
    static sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGHUP);
    pthread_sigmask(SIG_BLOCK, &set, NULL);

    /* I/O privilege for InterruptMask/Unmask (verify at Q1, API_REFERENCE.md). */
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) {
        perror("ThreadCtl(_NTO_TCTL_IO)");
        return 1;
    }

    if (o.cpu >= 0) {
        if (ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << o.cpu)) == -1) {
            perror("ThreadCtl(_NTO_TCTL_RUNMASK)");
            return 1;
        }
    }

    /* Handler priority. RC1 defect D13 (evidence/rc1/T_load_defect_full_output.txt):
     * with the proposal's SCHED_SPORADIC 2 ms / 10 ms at low priority 8, a storm
     * exhausts the budget, the handler drops below ordinary priority-10 work and
     * under CPU load the storm was NEVER contained (0 quarantines in 3 s; timer
     * pulses 10.75 ms late). The token bucket already bounds the handler's CPU
     * (measured c <= 7.7 us), so the default is now plain SCHED_FIFO; sporadic is
     * opt-in with -S, and its low priority may not be below 11 (above the default
     * application priority 10). */
    {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = o.prio;
#if defined(SCHED_SPORADIC)
        if (!o.fifo_only) {
        sp.sched_ss_low_priority = o.ss_low;
        sp.sched_ss_max_repl = 1;
        sp.sched_ss_repl_period.tv_sec = 0;
        sp.sched_ss_repl_period.tv_nsec = 10000000;
        sp.sched_ss_init_budget.tv_sec = 0;
        sp.sched_ss_init_budget.tv_nsec = 2000000;
        if (pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp) == 0) {
            fprintf(stderr, "devc-irqf: SCHED_SPORADIC prio %d/%d, 2 ms per 10 ms (-S)\n", o.prio, o.ss_low);
        } else {
            o.fifo_only = 1;
        }
        }
#else
        o.fifo_only = 1;
#endif
        if (o.fifo_only) {
            fprintf(stderr, "devc-irqf: SCHED_FIFO prio %d\n", o.prio);
            if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) {
                fprintf(stderr, "devc-irqf: warning: could not set priority %d\n", o.prio);
            }
        }
    }

    int chflags = 0;
#ifdef _NTO_CHF_PRIVATE
    chflags |= _NTO_CHF_PRIVATE;
#endif
#ifdef _NTO_CHF_FIXED_PRIORITY
    chflags |= _NTO_CHF_FIXED_PRIORITY;
#endif
    int chid = ChannelCreate(chflags);
    if (chid == -1) {
        perror("ChannelCreate");
        return 1;
    }
    g_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (g_coid == -1) {
        perror("ConnectAttach");
        return 1;
    }

    pthread_t st;
    if (pthread_create(&st, NULL, sig_thread, &set) != 0) {
        fprintf(stderr, "devc-irqf: cannot start signal thread\n");
        return 1;
    }

    g_region = map_region(o.shm_name);
    irqf_tele_t *tele = map_tele(o.shm_name);
    if (g_region == NULL) {
        return 1;
    }
    if (tele != NULL) {
        irqf_tele_init(tele);
    }

    /* Map the PL011 (needs PROCMGR_AID_MEM_PHYS: DD-02). The BCM2711 blocks
     * are 0x200 apart and not page aligned: map the containing page. */
    const uint64_t page = o.base & ~0xFFFull;
    void *map = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, page);
    if (map == MAP_FAILED) {
        perror("mmap_device_memory");
        return 1;
    }
    volatile uint32_t *regs = (volatile uint32_t *)((uintptr_t)map + (uintptr_t)(o.base - page));
    pl011_t uart;
    pl011_bind(&uart, regs);
    if (!pl011_probe(&uart)) {
        fprintf(stderr, "devc-irqf: no plausible PL011 at 0x%" PRIx64 "\n", o.base);
        return 1;
    }
    g_crash_regs = regs;
    install_crash_handler();

    /* I2: admission before the line can generate any load. The descriptor stays
     * open for the life of the process; the ledger releases the budget when it
     * closes (orderly exit or death). Refused -> do not start. */
    if (o.ledger != NULL) {
        int lfd = open(o.ledger, O_RDWR);
        char lcmd[96];
        int ln = snprintf(lcmd, sizeof lcmd, "admit %d A %" PRIu64 " %" PRIu64 " %" PRIu64,
                          o.cpu >= 0 ? o.cpu : 0, o.cost_ns, o.cfg.tau_ns, o.cfg.tau_ns);
        if (lfd < 0 || ln <= 0 || write(lfd, lcmd, (size_t)ln) != (ssize_t)ln) {
            fprintf(stderr, "devc-irqf: ledger %s refused or unavailable (%s): not starting\n",
                    o.ledger, strerror(errno));
            return 1;
        }
        char lres[96];
        ssize_t rn = read(lfd, lres, sizeof lres - 1u);
        lres[rn > 0 ? (size_t)rn : 0u] = '\0';
        char *nl = strchr(lres, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        fprintf(stderr, "devc-irqf: ledger: %s (cpu %d, %" PRIu64 " ns per %" PRIu64 " ns)\n",
                lres, o.cpu >= 0 ? o.cpu : 0, o.cost_ns, o.cfg.tau_ns);
    }

    /* G4 order: source off -> attach masked -> read record -> mark run. */
    set_phase(IRQF_PH_START);
    pl011_source_off(&uart);

    struct sigevent irq_ev;
    SIGEV_PULSE_INIT(&irq_ev, g_coid, o.prio, CODE_IRQ, 0);
    unsigned aflags = _NTO_INTR_FLAGS_TRK_MSK;
#ifdef _NTO_INTR_FLAGS_EXCLUSIVE
    aflags |= _NTO_INTR_FLAGS_EXCLUSIVE;
#endif
#ifdef _NTO_INTR_FLAGS_NO_UNMASK
    aflags |= _NTO_INTR_FLAGS_NO_UNMASK;
#endif
    int iid = InterruptAttachEvent(o.irq, &irq_ev, aflags);
    if (iid == -1) {
        fprintf(stderr, "devc-irqf: InterruptAttachEvent(%d) failed: %s "
                        "(line owned by another driver?)\n", o.irq, strerror(errno));
        return 1;
    }
#ifndef _NTO_INTR_FLAGS_NO_UNMASK
    (void)InterruptMask(o.irq, iid);   /* emulate NO_UNMASK so the FSM's kmask=1 holds */
#endif

    /* Client data path (needs PATHSPACE, so before the abilities are dropped). */
    if (o.dev_path != NULL) {
        g_dev.handler_coid = g_coid;
        g_dev.tx_code = CODE_TX;
        g_dev.prio = o.prio;
        atomic_init(&g_dev.state, (int)IRQF_ARMED);
        if (irqf_dev_start(&g_dev, o.dev_path, 0600, o.prio > 11 ? o.prio - 10 : 1) != 0) {
            fprintf(stderr, "devc-irqf: cannot serve %s: %s\n", o.dev_path, strerror(errno));
            pl011_source_off(&uart);
            (void)InterruptDetach(iid);
            return 1;
        }
        uart.rx = &g_dev.rx;
        uart.tx = &g_dev.tx;
        g_dev_on = 1;
        fprintf(stderr, "devc-irqf: serving %s (raw byte device, not io-char)\n", o.dev_path);
    }
    if (o.pty_file != NULL) {
        char tty[64];
        g_dev.handler_coid = g_coid;
        g_dev.tx_code = CODE_TX;
        g_dev.cfg_code = CODE_CFG;
        g_dev.prio = o.prio;
        atomic_init(&g_dev.state, (int)IRQF_ARMED);
        if (irqf_pty_start(&g_dev, o.prio > 11 ? o.prio - 10 : 1, tty, sizeof tty) != 0) {
            fprintf(stderr, "devc-irqf: cannot start the pty bridge: %s\n", strerror(errno));
            pl011_source_off(&uart);
            (void)InterruptDetach(iid);
            return 1;
        }
        uart.rx = &g_dev.rx;
        uart.tx = &g_dev.tx;
        g_dev_on = 1;
        fprintf(stderr, "devc-irqf: pty bridge: %s (io-char tty of devc-pty; termios -> PL011)\n", tty);
        if (strcmp(o.pty_file, "-") != 0) {
            FILE *nf = fopen(o.pty_file, "w");
            if (nf == NULL || fprintf(nf, "%s\n", tty) < 0 || fclose(nf) != 0) {
                fprintf(stderr, "devc-irqf: cannot write %s: %s\n", o.pty_file, strerror(errno));
            }
        }
    }

    /* Drop abilities we no longer need (least privilege, gate E11). */
    int ab = procmgr_ability(0,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_SPAWN,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_FORK,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AOP_LOCK | PROCMGR_AID_PATHSPACE,
        PROCMGR_AID_EOL);
    if (ab != EOK) {
        fprintf(stderr, "devc-irqf: warning: procmgr_ability deny failed: %s\n",
                strerror(ab == -1 ? errno : ab));   /* EOK or an error number; -1/errno tolerated */
    } else {
        fprintf(stderr, "devc-irqf: abilities SPAWN, FORK, PATHSPACE denied and locked\n");
    }

    /* Timers: one-shot token/backoff timer and the 50 ms sentinel. */
    struct sigevent tev, sev;
    SIGEV_PULSE_INIT(&tev, g_coid, o.prio, CODE_TIMER, 0);
    SIGEV_PULSE_INIT(&sev, g_coid, o.prio, CODE_SENTINEL, 0);
    timer_t tid, sid;
    if (timer_create(CLOCK_MONOTONIC, &tev, &tid) == -1 ||
        timer_create(CLOCK_MONOTONIC, &sev, &sid) == -1) {
        perror("timer_create");     /* a timer-setup fault latches per the proposal */
        pl011_source_off(&uart);        /* audit L1: release the line explicitly */
        (void)InterruptDetach(iid);
        return 1;
    }
    struct itimerspec per;
    memset(&per, 0, sizeof per);
    per.it_value.tv_nsec = (long)SENTINEL_NS;
    per.it_interval.tv_nsec = (long)SENTINEL_NS;
    (void)timer_settime(sid, 0, &per, NULL);

    /* Read the persistent record: shm first, then the disk mirror. */
    irqf_rec_t rec;
    memset(&rec, 0, sizeof rec);
    bool have = irqf_rec_load(g_region, &rec);
    bool shm_corrupt = !have && !irqf_rec_blank(g_region);
    irqf_mirror_st_t mst = IRQF_MIRROR_ABSENT;
    if (!have) {
        mst = irqf_mirror_read(o.mirror, &rec);
        have = (mst == IRQF_MIRROR_OK);
    }
    /* Fail safe: a corrupt record in EITHER store (and no valid copy anywhere)
     * starts the line LATCHED. Before this fix a corrupt mirror after a reboot
     * (blank shm) was read as 'no record' and the line started ARMED. */
    bool corrupt = !have && (shm_corrupt || mst == IRQF_MIRROR_CORRUPT);
    if (corrupt) {
        fprintf(stderr, "devc-irqf: latch record CORRUPT (%s); starting LATCHED\n",
                shm_corrupt ? "shm" : o.mirror);
    }

    /* Everything that needs root is done (mappings, attach, path, timers, the
     * record read). Drop to the requested identity before touching hardware
     * state again; failing to drop is fatal (fail closed). */
    if (o.drop_uid > 0 && drop_privileges(o.drop_uid, o.drop_gid) != 0) {
        pl011_source_off(&uart);
        (void)InterruptDetach(iid);
        return 1;
    }

    /* Hardware programming (still masked). */
    uint64_t st_ns = 0u;
    if (!pl011_setup(&uart, o.ibrd, o.fbrd, o.loopback != 0)) {
        fprintf(stderr, "devc-irqf: PL011 stayed BUSY; not enabling\n");
        pl011_source_off(&uart);
        (void)InterruptDetach(iid);
        return 1;
    }
    if (o.loopback && !loopback_selftest(&uart, &st_ns)) {
        fprintf(stderr, "devc-irqf: PL011 loopback self-test FAILED after %.1f us: the transmitter "
                        "does not shift (UARTCLK not running?); not enabling (D14)\n", st_ns / 1e3);
        pl011_source_off(&uart);
        (void)InterruptDetach(iid);
        return 1;
    }
    if (o.loopback) {
        fprintf(stderr, "devc-irqf: PL011 loopback self-test ok: 1 byte in %.1f us\n", st_ns / 1e3);
    }

    irqf_fsm_t fsm;
    uint64_t t0 = now_ns();
    irqf_act_t a = irqf_fsm_start(&fsm, &o.cfg, t0,
                                  have ? rec.strikes : 0u, have ? rec.crashes : 0u,
                                  (have && rec.latched) || corrupt);
    if (corrupt) {
        fsm.last_reason = IRQF_R_RECORD_CORRUPT;
    } else if (have && rec.latched && rec.reason > (uint8_t)IRQF_R_NONE &&
               rec.reason <= (uint8_t)IRQF_R_OPERATOR) {
        fsm.last_reason = (irqf_reason_t)rec.reason;   /* keep the diagnosis across restarts */
    }
    uint32_t src_mask = PL011_INT_RX | PL011_INT_RT | PL011_INT_OE;
#ifdef IRQF_TEST
    if (o.stuck_test) {
        uart.test_no_clear = true;      /* SYNTHETIC: causes are never cleared */
        src_mask |= PL011_INT_TX;
    }
#endif
    fprintf(stderr, "devc-irqf: base=0x%" PRIx64 " irq=%d tau=%" PRIu64 "us B=%u state=%s%s\n",
            o.base, o.irq, o.cfg.tau_ns / 1000u, o.cfg.burst, irqf_state_name(fsm.state),
            o.stuck_test ? " [SYNTHETIC STUCK SOURCE]" : "");

    for (int i = 0; i < ST_N; i++) {
        irqf_stats_init(&g_st[i]);
    }
    uint64_t stop_at = o.duration_s > 0 ? t0 + (uint64_t)o.duration_s * 1000000000ull : 0u;
    int running = 1;

    for (;;) {
        /* ---- execute actions in flag order ---------------------------- */
        while (a.flags != 0u) {
            irqf_act_t next = {0u, 0u};
            if (a.flags & IRQF_A_MASK) {
                (void)InterruptMask(o.irq, iid);
            }
            if (a.flags & IRQF_A_SOURCE_OFF) {
                pl011_source_off(&uart);
                if ((fsm.state == IRQF_QUARANTINED || fsm.state == IRQF_LATCHED) && g_pulse_code == CODE_IRQ) {
                    irqf_stats_add(&g_st[ST_QDEC], now_ns() - g_pulse_t);
                }
            }
            /* Containment instant: SOURCE_OFF entering QUARANTINED/LATCHED. The
             * line is already masked by the kernel on delivery (kmask, U1), so the
             * FSM issues no separate MASK on this path. */
            if ((a.flags & (IRQF_A_MASK | IRQF_A_SOURCE_OFF)) && g_contained_ns == 0u &&
                (fsm.state == IRQF_QUARANTINED || fsm.state == IRQF_LATCHED)) {
                g_contained_ns = now_ns();
            }
            if (a.flags & IRQF_A_PROBE) {
                set_phase(IRQF_PH_RESET);
                bool ok = pl011_probe(&uart) &&
                          pl011_setup(&uart, o.ibrd, o.fbrd, o.loopback != 0);
                /* RC2: a probe re-programs the default 8N1; restore the format
                 * the user set through termios, or stty would silently revert */
                if (ok && g_fmt_packed != 0u) {
                    ok = pl011_set_format(&uart, g_fmt_packed);
                }
                if (ok && o.loopback) {          /* D14: a probe must prove the line moves */
                    uint64_t pt = 0u;
                    ok = loopback_selftest(&uart, &pt);
                    if (!ok) {
                        g_selftest_fail++;
                    }
                }
                set_phase(IRQF_PH_IDLE);
                next = irqf_fsm_on_probe(&fsm, now_ns(), ok);
            }
            if (a.flags & IRQF_A_SERVICE) {
                set_phase(IRQF_PH_SERVICE);
#ifdef IRQF_TEST
                if (o.crash_at > 0 && g_svc_n + 1u == (uint64_t)o.crash_at) {
                    fprintf(stderr, "devc-irqf: [TEST] raising SIGSEGV in phase SERVICE\n");
                    (void)raise(SIGSEGV);   /* synthetic device-evidence death (S3) */
                }
                if (o.hang_at > 0 && g_svc_n + 1u == (uint64_t)o.hang_at) {
                    fprintf(stderr, "devc-irqf: [TEST] spinning forever in phase SERVICE\n");
                    while (g_hang_spin) {
                        /* synthetic hung register access (guard -w test) */
                    }
                }
#endif
                uint64_t s0 = now_ns();
                if (g_pulse_code == CODE_IRQ || g_pulse_code == CODE_TIMER) {
                    irqf_stats_add(&g_st[ST_WAKE], s0 - g_pulse_t);
                }
                uint64_t rx0 = uart.rx_bytes;
                irqf_svc_t r = pl011_service(&uart);
                if (g_dev_on && uart.rx_bytes != rx0) {
                    irqf_dev_notify(&g_dev);    /* wake blocked readers */
                }
                if (g_dev_on) {
                    (void)pl011_tx_pump(&uart); /* still phase SERVICE; refills after a TX interrupt */
                }
                evt('S', &fsm, uart.regs[PL011_RIS / 4u] & uart.imsc);
                uint64_t sd = now_ns() - s0;
                irqf_stats_add(&g_st[ST_SVC], sd);
                g_svc_n++;
                g_svc_ns_sum += sd;
                if (sd > g_svc_ns_max) {
                    g_svc_ns_max = sd;
                }
                set_phase(IRQF_PH_IDLE);
                next = irqf_fsm_on_serviced(&fsm, now_ns(), r);
            }
            if (a.flags & IRQF_A_SOURCE_ON) {
                pl011_source_on(&uart, src_mask);
#ifdef IRQF_TEST
                if (o.stuck_test) {
                    /* The PL011 TX interrupt fires on the FIFO level passing
                     * DOWN through the 1/2 (16-entry) trigger: fill above it. */
                    for (int k = 0; k < 24; k++) {
                        (void)pl011_put(&uart, 0x55u);
                    }
                }
#endif
            }
            if (a.flags & IRQF_A_UNMASK) {
                (void)InterruptUnmask(o.irq, iid);
                g_unmask_ns = now_ns();
                if (g_pulse_code == CODE_IRQ || g_pulse_code == CODE_TIMER) {
                    irqf_stats_add(&g_st[ST_TURN], g_unmask_ns - g_pulse_t);
                }
            }
            if (a.flags & IRQF_A_ARM_TIMER) {
                if (arm_oneshot(tid, a.deadline_ns) != 0) {
                    perror("timer_settime");
                }
            } else if (a.flags & IRQF_A_DISARM) {
                (void)disarm_oneshot(tid);
            }
            if (a.flags & (IRQF_A_LATCH_SAVE | IRQF_A_LATCH_CLR)) {
                uint64_t p0 = now_ns();
                save_record(&o, &fsm);
                uint64_t pd = now_ns() - p0;
                irqf_stats_add(&g_st[ST_SAVE], pd);
                g_save_n++;
                g_save_sum += pd;
                g_save_max = pd > g_save_max ? pd : g_save_max;
            }
            if (a.flags & IRQF_A_DETACH) {
                pl011_source_off(&uart);
                (void)InterruptDetach(iid);
                running = 0;
            }
            /* merge follow-up actions produced by SERVICE/PROBE results */
            a = next;
        }
        if (g_dev_on) {
            int prev = atomic_load_explicit(&g_dev.state, memory_order_relaxed);
            atomic_store_explicit(&g_dev.state, (int)fsm.state, memory_order_relaxed);
            if (prev != (int)fsm.state && fsm.state == IRQF_LATCHED) {
                irqf_dev_notify(&g_dev);        /* blocked readers get EIO */
            }
            if (irqf_ring_count(&g_dev.tx) != 0u) {
                tx_pump(&uart);                 /* e.g. after a probe turned the source back on */
            }
        }
        publish(tele, &fsm);
        if (fsm.state != IRQF_DEFERRED &&   /* ARMED<->DEFERRED flapping is not traced */
            (g_ntrace == 0u || g_trace[g_ntrace - 1u].state != (uint8_t)fsm.state)) {
            if (g_ntrace < TRACE_MAX) {
                g_trace[g_ntrace].t_ns = now_ns();
                g_trace[g_ntrace].state = (uint8_t)fsm.state;
                g_trace[g_ntrace].strikes = (uint8_t)fsm.strikes;
                g_ntrace++;
            }
            if (fsm.state == IRQF_QUARANTINED || fsm.state == IRQF_LATCHED) {
                g_evt_on = 0;
                if (g_first_irq_ns != 0u && g_contained_ns >= g_first_irq_ns) {
                    irqf_stats_add(&g_st[ST_CONTAIN], g_contained_ns - g_first_irq_ns);
                    irqf_stats_add(&g_st[ST_PERSIST], now_ns() - g_first_irq_ns);
                    printf("devc-irqf: trace: %s: contained (mask+source off) %.3f ms after first IRQ; "
                           "persisted %.3f ms after first IRQ (irqs=%" PRIu64 " passes=%" PRIu64 " holds=%" PRIu64 ")\n",
                           irqf_state_name(fsm.state),
                           (double)(g_contained_ns - g_first_irq_ns) / 1e6,
                           (double)(now_ns() - g_first_irq_ns) / 1e6,
                           fsm.ctr.irqs, fsm.ctr.passes, fsm.ctr.holds);
                }
                g_first_irq_ns = 0u;
                g_contained_ns = 0u;
            }
        }
        if (!running) {
            break;
        }

        /* ---- wait for the next pulse ---------------------------------- */
        set_phase(IRQF_PH_IDLE);
        struct _pulse pulse;
        if (MsgReceivePulse(chid, &pulse, sizeof pulse, NULL) == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("MsgReceivePulse");
            a = irqf_fsm_on_stop(&fsm, now_ns());
            continue;
        }
        uint64_t t = now_ns();
        g_pulse_t = t;
        g_pulse_code = pulse.code;
        /* health monitoring: the guard watches this advance (>= every 50 ms) */
        atomic_fetch_add_explicit(&g_region->heartbeat, 1u, memory_order_relaxed);
        switch (pulse.code) {
        case CODE_TX:
            tx_pump(&uart);
            break;
        case CODE_CFG: {
            uint64_t w = atomic_load_explicit(&g_dev.cfg_req, memory_order_acquire);
            uint32_t packed = (uint32_t)w;
            set_phase(IRQF_PH_SERVICE);          /* register access: device evidence if it dies here */
            bool ok = pl011_set_format(&uart, packed);
            set_phase(IRQF_PH_IDLE);
            uint32_t ib, fb, lc, fl;
            pl011_format_unpack(packed, &ib, &fb, &lc, &fl);
            if (ok) {
                g_fmt_packed = packed;
                g_cfg_ok++;
            } else {
                g_cfg_fail++;
            }
            fprintf(stderr, "devc-irqf: termios -> PL011 (request %u): IBRD=%u FBRD=%u LCRH=0x%02x CR flow=0x%04x "
                            "readback IBRD=%u FBRD=%u LCRH=0x%02x CR=0x%04x %s\n",
                    (unsigned)(w >> 32), ib, fb, lc, fl,
                    (unsigned)(uart.regs[PL011_IBRD / 4u] & 0xFFFFu), (unsigned)(uart.regs[PL011_FBRD / 4u] & 0x3Fu),
                    (unsigned)(uart.regs[PL011_LCRH / 4u] & 0xFFu), (unsigned)(uart.regs[PL011_CR / 4u] & 0xFFFFu),
                    ok ? "APPLIED" : "FAILED");
            break;
        }
        case CODE_IRQ:
            if (g_first_irq_ns == 0u) {
                g_first_irq_ns = t;
            }
            if (g_unmask_ns != 0u) {
                uint64_t d = t - g_unmask_ns;
                irqf_stats_add(&g_st[ST_RD], d);
                g_rd_n++;
                g_rd_sum += d;
                g_rd_min = d < g_rd_min ? d : g_rd_min;
                g_rd_max = d > g_rd_max ? d : g_rd_max;
                g_rd_hist[d < 10000u ? 0 : d < 100000u ? 1 : d < 1000000u ? 2 : d < 2000000u ? 3 : 4]++;
                g_unmask_ns = 0u;
            }
            a = irqf_fsm_on_irq(&fsm, t);
            evt('I', &fsm, 0u);
            break;
        case CODE_TIMER:
            if (fsm.deadline_ns != 0u && t >= fsm.deadline_ns) {
                uint64_t d = t - fsm.deadline_ns;
                irqf_stats_add(&g_st[ST_TL], d);
                g_tl_n++;
                g_tl_sum += d;
                g_tl_max = d > g_tl_max ? d : g_tl_max;
                g_tl_hist[d < 10000u ? 0 : d < 100000u ? 1 : d < 1000000u ? 2 : d < 2000000u ? 3 : 4]++;
            }
            a = irqf_fsm_on_timer(&fsm, t);
            evt('T', &fsm, 0u);
            break;
        case CODE_SENTINEL:
            if (o.gen_bytes > 0 && o.loopback && fsm.state != IRQF_LATCHED) {
                for (int i = 0; i < o.gen_bytes; i++) {
                    if (!pl011_put(&uart, (uint8_t)('A' + (i % 26)))) {
                        break;
                    }
                }
            }
            a = irqf_fsm_on_sentinel(&fsm, t);
            if (stop_at != 0u && t >= stop_at) {
                irqf_act_t s = irqf_fsm_on_stop(&fsm, t);
                a.flags |= s.flags;
            }
            break;
        case CODE_RESET:
            a = irqf_fsm_on_reset(&fsm, t);
            break;
        case CODE_STOP:
            a = irqf_fsm_on_stop(&fsm, t);
            break;
        default:
            break;
        }
    }

    set_phase(IRQF_PH_STOPPED);
    printf("devc-irqf: final state=%s strikes=%u irqs=%" PRIu64 " passes=%" PRIu64
           " holds=%" PRIu64 " quarantines=%" PRIu64 " probes=%" PRIu64
           " stale=%" PRIu64 " early=%" PRIu64 " unproductive=%" PRIu64
           " sentinel=%" PRIu64 " u1_viol=%" PRIu64 " rx_bytes=%" PRIu64 " tx_bytes=%" PRIu64 "\n",
           irqf_state_name(fsm.state), fsm.strikes, fsm.ctr.irqs, fsm.ctr.passes,
           fsm.ctr.holds, fsm.ctr.quarantines, fsm.ctr.probes, fsm.ctr.stale_timers,
           fsm.ctr.early_timers, fsm.ctr.unproductive, fsm.ctr.sentinel_passes,
           fsm.ctr.u1_violations, uart.rx_bytes, uart.tx_bytes);
    printf("devc-irqf: last_reason=%d crashes=%u precise_timer=%d\n",
           (int)fsm.last_reason, fsm.crashes, g_precise);
    if (g_selftest_fail != 0u) {
        printf("devc-irqf: probe loopback self-tests failed: %" PRIu64 "\n", g_selftest_fail);
    }
    if (o.loopback && uart.tx_bytes > 0u && uart.rx_bytes == 0u && !uart.test_no_clear) {
        printf("devc-irqf: WARNING: %" PRIu64 " bytes sent in internal loopback, none received: "
               "the transmitter stopped shifting (D14)\n", uart.tx_bytes);
    }
    if (g_dev_on) {
        printf("devc-irqf: data path: rx_drops=%" PRIu64 " rx_errors=%" PRIu64 " reads=%" PRIu64
               " writes=%" PRIu64 " wakeups=%" PRIu64 " unblocks=%" PRIu64 " tx_pending=%zu rx_pending=%zu\n",
               uart.rx_drops, uart.rx_errors,
               atomic_load(&g_dev.n_read), atomic_load(&g_dev.n_write),
               atomic_load(&g_dev.n_wake), atomic_load(&g_dev.n_unblock),
               irqf_ring_count(&g_dev.tx), irqf_ring_count(&g_dev.rx));
        if (g_dev.pty_on) {
            printf("devc-irqf: pty bridge: in=%" PRIu64 " out=%" PRIu64 " held=%" PRIu64 " dropped_latched=%" PRIu64
                   " cfg_requests=%" PRIu64 " cfg_rejected=%" PRIu64 " cfg_applied=%" PRIu64 " cfg_failed=%" PRIu64 "\n",
                   atomic_load(&g_dev.n_pty_in), atomic_load(&g_dev.n_pty_out), atomic_load(&g_dev.n_pty_held),
                   atomic_load(&g_dev.n_pty_drop),
                   atomic_load(&g_dev.n_cfg_req), atomic_load(&g_dev.n_cfg_reject), g_cfg_ok, g_cfg_fail);
        }
    }
    if (g_svc_n != 0u) {
        printf("devc-irqf: service pass cost (E3, measured): n=%" PRIu64 " mean=%.2f us max=%.2f us\n",
               g_svc_n, (double)g_svc_ns_sum / (double)g_svc_n / 1e3, (double)g_svc_ns_max / 1e3);
    }
    if (g_rd_n != 0u) {
        printf("devc-irqf: unmask->IRQ re-delivery: n=%" PRIu64 " mean=%.1f us min=%.1f us max=%.1f us "
               "hist[<10us,<100us,<1ms,<2ms,>=2ms]=%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
               g_rd_n, (double)g_rd_sum / (double)g_rd_n / 1e3, (double)g_rd_min / 1e3,
               (double)g_rd_max / 1e3, g_rd_hist[0], g_rd_hist[1], g_rd_hist[2], g_rd_hist[3], g_rd_hist[4]);
    }
    if (g_tl_n != 0u) {
        printf("devc-irqf: timer lateness: n=%" PRIu64 " mean=%.1f us max=%.1f us "
               "hist[<10us,<100us,<1ms,<2ms,>=2ms]=%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
               g_tl_n, (double)g_tl_sum / (double)g_tl_n / 1e3, (double)g_tl_max / 1e3,
               g_tl_hist[0], g_tl_hist[1], g_tl_hist[2], g_tl_hist[3], g_tl_hist[4]);
    }
    if (g_save_n != 0u) {
        printf("devc-irqf: latch record persistence (shm + mirror fsync): n=%" PRIu64 " mean=%.2f ms max=%.2f ms\n",
               g_save_n, (double)g_save_sum / (double)g_save_n / 1e6, (double)g_save_max / 1e6);
    }
    for (int i = 0; i < ST_N; i++) {
        irqf_stats_sum_t s;
        if (irqf_stats_summary(&g_st[i], &s)) {
            printf("devc-irqf: stat %-46s n=%" PRIu64 " min=%.1f mean=%.1f p50=%.1f p95=%.1f p99=%.1f max=%.1f us%s\n",
                   k_st_name[i], s.n, s.min_us, s.mean_us, s.p50_us, s.p95_us, s.p99_us, s.max_us,
                   s.kept < s.n ? " (percentiles over the first 4096)" : "");
        }
    }
    printf("devc-irqf: PL011 MIS bits seen (OR) = 0x%03x\n", (unsigned)uart.mis_or);
    /* the first-episode timeline is only of interest when a quarantine happened */
    for (unsigned i = 0u; fsm.ctr.quarantines != 0u && i < g_nevt; i++) {
        printf("devc-irqf: evt %3u t=+%9.3f ms %c state=%-11s holds=%u tokens=%u mis_after=0x%03x\n", i,
               (double)(g_evt[i].t - t0) / 1e6, g_evt[i].kind, irqf_state_name((irqf_state_t)g_evt[i].state),
               g_evt[i].holds, g_evt[i].tokens, g_evt[i].mis);
    }
    for (unsigned i = 0u; i < g_ntrace; i++) {
        printf("devc-irqf: transition t=+%9.3f ms -> %-11s strikes=%u\n",
               (double)(g_trace[i].t_ns - t0) / 1e6,
               irqf_state_name((irqf_state_t)g_trace[i].state), g_trace[i].strikes);
    }
    (void)timer_delete(tid);
    (void)timer_delete(sid);
    g_crash_regs = NULL;            /* the handler must never touch an unmapped page */
    (void)munmap_device_memory(map, 0x1000);
    return 0;
}
