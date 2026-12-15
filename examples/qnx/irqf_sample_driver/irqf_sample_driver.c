/*
 * irqf_sample_driver.c - irqf-sample-driver: an INDEPENDENT QNX driver that is
 * governed by IRQ-Fence through the PUBLIC integration API only
 * (include/irqf/irqf_client.h + libirqf_client). It does not include or link
 * anything of the framework's internals and shares no code with the mock
 * driver (fw/qnx/irqf_mock_driver.c).
 *
 * What it demonstrates (docs/REAL_DRIVER_INTEGRATION.md):
 *   - a QNX resource manager (/dev/irqf-sample/NAME): read = status, write =
 *     commands - the usual shape of a QNX driver;
 *   - the driver OWNS its interrupt (backend: synthetic line, or a real
 *     InterruptAttachEvent() line in the PL011 reference backend); IRQ-Fence
 *     never touches it;
 *   - DRIVER_MANAGED registration with capability negotiation (notification
 *     is dropped and polling used if the service does not offer it);
 *   - every interrupt is reported (irqf_client_event) and executed through
 *     the driver's own operations (irqf_client_execute): mask, source off,
 *     probe, service (with its measured duration), source on, unmask;
 *   - a liveness lease (heartbeat) and a service timeout;
 *   - failed operations are reported (irqf_client_directive_failed);
 *   - service loss: the driver masks its line and switches its source off
 *     (its own fail-safe choice), reconnects and registers again; the fault
 *     record makes a LATCHED registration stay LATCHED across the restart;
 *   - clean unregistration on SIGTERM/SIGINT.
 * Fault injection commands exist so that the integration tests can exercise
 * every fault path; they are refused to non-root users by the 0644 mode.
 *
 *   irqf-sample-driver -n NAME [-s svc] [-p path] [-B backend_args]
 *        [-m managed|observed] [-H heartbeat_ms] [-T svc_timeout_ms]
 *        [-W hold_window_ms] [-S max_strikes] [-K k_defer] [-b backoff_min_ms]
 *        [-N] [-P prio] [-v]
 */
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/trace.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include "irqf/irqf_client.h"
#include "irqf/irqf_names.h"
#include "sample_backend.h"

#define C_IRQ    (_PULSE_CODE_MINAVAIL + 0)
#define C_NOTIFY (_PULSE_CODE_MINAVAIL + 1)
#define C_TICK   (_PULSE_CODE_MINAVAIL + 2)
#define C_CMD    (_PULSE_CODE_MINAVAIL + 3)
#define C_STOP   (_PULSE_CODE_MINAVAIL + 4)
#define TICK_NS          10000000L   /* 10 ms housekeeping tick */
#define RECONNECT_TICKS  20u         /* retry the service every 200 ms */

typedef struct {
    const char *name, *svc, *path, *bargs;
    uint32_t mode;
    uint64_t hb_ns, svc_to_ns, hold_ns, backoff_ns;
    uint32_t max_strikes, k_defer;
    bool want_notify, verbose;
    bool ungoverned;     /* -F ungoverned: keep the device working without the service */
    uint32_t ug_budget;  /* -L: services per 10 ms tick allowed while ungoverned */
    bool trace;          /* -t: kernel-trace user events for latency measurement */
    int prio;
} opts_t;

/* Kernel trace user events (only with -t; tracelogger records them with the
 * same ClockCycles timebase as the kernel's interrupt-delivery events). */
#define TR_IRQ_PULSE   1   /* interrupt pulse received by the driver's event thread */
#define TR_DECISION    2   /* irqf_client_event() returned the service's decision */
#define TR_DONE        3   /* every directive of that decision carried out */

static opts_t O;
static const sample_backend_t *B = &sample_backend;
static void *bctx;
static irqf_client_t *C;
static int chid = -1, coid = -1;
static sem_t started;
static int start_rc;

/* status, protected by mu (written by the event thread, read by the resmgr thread) */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
typedef struct {
    bool registered, notify;
    uint32_t handle, mode, dcaps, scaps, state0, instance;
    uint64_t events, events_reported, holds, services, svc_ns_total, svc_ns_max, probes, masks,
             unmasks, src_off, src_on, directive_sets, notifies, heartbeats, failures_reported,
             errors, registrations, reconnects, svc_lost, ungoverned_events, advisories, refused,
             commands, ug_serviced, ug_throttled;
    int last_err;
} drv_status_t;
static drv_status_t G;

static void bump(uint64_t *p, uint64_t v)
{
    pthread_mutex_lock(&mu);
    *p += v;
    pthread_mutex_unlock(&mu);
}

/* fault injection */
static atomic_uint inj_fail_mask, inj_fail_unmask, inj_fail_srcoff, inj_fail_probe_run, inj_slow_ms;
static atomic_bool inj_crash_in_service, inj_crash_in_probe, inj_hang, inj_hb_off;

/* ungoverned operation (-F ungoverned, only while the service is unavailable) */
static uint32_t ug_tick_n;
static bool ug_held;
static uint32_t tr_seq;

static void trace_ev(int code)
{
    if (O.trace) {
        (void)TraceEvent(_NTO_TRACE_INSERTSUSEREVENT, code, (int)tr_seq, 0);
    }
}

/* mailbox: resource manager thread -> event thread */
#define MBOX 16u
static char mbox[MBOX][96];
static unsigned mb_head, mb_n;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "irqf-sample-driver[%s]: ", O.name);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static bool take(atomic_uint *a)
{
    unsigned v = atomic_load(a);
    while (v > 0u && !atomic_compare_exchange_weak(a, &v, v - 1u)) {
    }
    return v > 0u;
}

/* ---- hardware access (the backend reports line_masked / source_enabled) --- */
static int hw_mask(void) { return B->mask(bctx); }
static int hw_unmask(void) { return B->unmask(bctx); }
static int hw_source(bool on) { return on ? B->source_on(bctx) : B->source_off(bctx); }

/* ---- the driver's own operations (irqf_drv_ops_t) ------------------------ */
static int op_mask(void *x)
{
    (void)x;
    if (take(&inj_fail_mask)) {
        errno = EIO;
        return -1;
    }
    bump(&G.masks, 1u);
    return hw_mask();
}

static int op_unmask(void *x)
{
    (void)x;
    if (take(&inj_fail_unmask)) {
        errno = EIO;
        return -1;
    }
    bump(&G.unmasks, 1u);
    return hw_unmask();
}

static int op_source_off(void *x)
{
    (void)x;
    if (take(&inj_fail_srcoff)) {
        errno = EIO;
        return -1;
    }
    bump(&G.src_off, 1u);
    return hw_source(false);
}

static int op_source_on(void *x)
{
    (void)x;
    bump(&G.src_on, 1u);
    return hw_source(true);
}

static int op_probe(void *x)
{
    (void)x;
    if (atomic_load(&inj_crash_in_probe)) {
        say("[INJECTED] process dies (SIGKILL) with a PROBE directive outstanding");
        kill(getpid(), SIGKILL);
        for (;;) {
            pause();
        }
    }
    if (take(&inj_fail_probe_run)) {
        errno = EIO;
        return -1;
    }
    bump(&G.probes, 1u);
    return B->probe(bctx);
}

static int op_service(void *x)
{
    (void)x;
    if (atomic_load(&inj_crash_in_service)) {
        /* Abrupt death with no cleanup (SIGKILL: no core file is written). */
        say("[INJECTED] process dies (SIGKILL) with a SERVICE directive outstanding");
        kill(getpid(), SIGKILL);
        for (;;) {                           /* delivery is asynchronous: never report this pass */
            pause();
        }
    }
    unsigned ms = atomic_load(&inj_slow_ms);
    if (ms > 0u) {
        struct timespec ts = { (time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L };
        nanosleep(&ts, NULL);
    }
    uint64_t t0 = mono_ns();
    int r = B->service(bctx);
    uint64_t dt = mono_ns() - t0;
    pthread_mutex_lock(&mu);
    G.services++;
    G.svc_ns_total += dt;
    if (dt > G.svc_ns_max) {
        G.svc_ns_max = dt;
    }
    pthread_mutex_unlock(&mu);
    return r;
}

static const irqf_drv_ops_t OPS = { op_mask, op_unmask, op_source_off, op_source_on, op_probe, op_service };

/* ---- integration ---------------------------------------------------------- */
/* What the driver does while IRQ-Fence is unavailable is ITS policy (-F):
 *   safe        the line is masked and the device source is off until the
 *               service is back (no device operation, no storm possible)
 *   ungoverned  the device keeps working; the driver applies its own local
 *               budget of ug_budget services per 10 ms tick and holds the line
 *               masked for the rest of a tick in which the budget ran out
 *               (bounded interrupt load without the service; no quarantine). */
static void go_safe(const char *why)
{
    if (!G.registered) {
        return;
    }
    pthread_mutex_lock(&mu);
    G.registered = false;
    G.svc_lost++;
    pthread_mutex_unlock(&mu);
    if (O.ungoverned) {
        ug_tick_n = 0u;
        ug_held = false;
        (void)hw_source(true);
        (void)hw_unmask();
        say("%s: UNGOVERNED operation (driver policy): device on, local budget %u services per 10 ms",
            why, O.ug_budget);
        return;
    }
    (void)hw_mask();                         /* the driver's own fail-safe state */
    (void)hw_source(false);
    say("%s: line masked, device source off until the service is back", why);
}

static void on_err(int e)
{
    if (e == IRQF_E_UNAVAIL) {
        go_safe("integration service unavailable");
        return;
    }
    pthread_mutex_lock(&mu);
    G.errors++;
    G.last_err = e;
    pthread_mutex_unlock(&mu);
    if (O.verbose) {
        say("integration error: %s", irqf_strerror(e));
    }
}

static void exec(int d)
{
    irqf_exec_stats_t st;
    memset(&st, 0, sizeof st);
    int e = irqf_client_execute(C, G.handle, d, &OPS, NULL, &st);
    pthread_mutex_lock(&mu);
    G.directive_sets += st.sets;
    G.failures_reported += st.failures;
    G.advisories += st.advisories;
    pthread_mutex_unlock(&mu);
    if (st.failures != 0u) {
        say("could not carry out directive bits 0x%x: reported to the service", st.failed_bits);
    }
    if (e < 0) {
        on_err(e);
    }
}

static void drain(void)
{
    int d = 0;
    for (int k = 0; k < 16 && G.registered && (d = irqf_client_poll(C, G.handle)) > 0; k++) {
        exec(d);
    }
    if (d < 0) {
        on_err(d);
    }
}

static int do_register(void)
{
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    snprintf(q.name, sizeof q.name, "%s", O.name);
    q.mode = O.mode;
    if (O.mode == IRQF_MODE_DRIVER_MANAGED) {
        q.dcaps = IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_PROBE |
                  IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION;
        q.want_scaps = IRQF_SCAP_ACCOUNTING | IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE;
    } else {
        q.dcaps = IRQF_DCAP_SVC_REPORT;
        q.want_scaps = IRQF_SCAP_ACCOUNTING;
    }
    if (O.hb_ns != 0u) {
        q.dcaps |= IRQF_DCAP_HEARTBEAT;
        q.heartbeat_ns = O.hb_ns;
    }
    q.svc_timeout_ns = O.svc_to_ns;
    if (O.hb_ns != 0u || O.svc_to_ns != 0u) {
        q.want_scaps |= IRQF_SCAP_HEALTH;
    }
    q.hold_window_ns = O.hold_ns;
    q.max_strikes = O.max_strikes;
    q.k_defer = O.k_defer;
    q.backoff_min_ns = O.backoff_ns;
    if (O.backoff_ns != 0u) {
        q.backoff_max_ns = O.backoff_ns * 8u;
    }
    bool notify = O.want_notify;
    irqf_reg_rep_t rep;
    int e = IRQF_E_UNAVAIL;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (notify) {
            q.dcaps |= IRQF_DCAP_NOTIFY;
            q.want_scaps |= IRQF_SCAP_NOTIFY;
        } else {
            q.dcaps &= ~(uint32_t)IRQF_DCAP_NOTIFY;
            q.want_scaps &= ~(uint32_t)IRQF_SCAP_NOTIFY;
            if (O.hold_ns == 0u) {
                /* Integration contract (KNOWN_LIMITATIONS L-51): a driver that
                 * polls for its SERVICE grants needs hold_window >= k_defer x
                 * poll period, or a storm could never reach k_defer holds. */
                uint64_t k = O.k_defer != 0u ? O.k_defer : 8u;
                q.hold_window_ns = 2u * k * (uint64_t)TICK_NS;
            }
        }
        e = irqf_client_register(C, &q, &rep);
        if (e == IRQF_E_NOTSUP && notify) {
            say("the service does not offer asynchronous notification: polling instead");
            notify = false;
            continue;
        }
        break;
    }
    if (e != IRQF_OK) {
        pthread_mutex_lock(&mu);
        G.refused++;
        G.last_err = e;
        pthread_mutex_unlock(&mu);
        say("registration refused: %s", irqf_strerror(e));
        return e;
    }
    irqf_svc_info_t inf;
    uint32_t inst = irqf_client_info(C, &inf) == IRQF_OK ? inf.instance : 0u;
    pthread_mutex_lock(&mu);
    G.registered = true;
    G.handle = rep.handle;
    G.mode = rep.mode;
    G.dcaps = rep.dcaps;
    G.scaps = rep.scaps;
    G.state0 = rep.state;
    G.notify = notify && (rep.scaps & IRQF_SCAP_NOTIFY) != 0u;
    G.registrations++;
    G.instance = inst;
    pthread_mutex_unlock(&mu);
    if (G.notify) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, coid, O.prio, C_NOTIFY, 0);
        int n = irqf_client_notify(C, rep.handle, &ev);
        if (n != IRQF_OK) {
            say("notification refused (%s): polling instead", irqf_strerror(n));
            pthread_mutex_lock(&mu);
            G.notify = false;
            pthread_mutex_unlock(&mu);
        }
    }
    say("registered handle 0x%x mode %s dcaps 0x%x scaps 0x%x state %s (%s) directives 0x%x notify %d service instance 0x%x",
        rep.handle, irqf_mode_str(rep.mode), rep.dcaps, rep.scaps, irqf_state_str(rep.state),
        irqf_reason_str(rep.reason), rep.directives, (int)G.notify, inst);
    if (rep.mode == IRQF_MODE_OBSERVED) {
        (void)op_source_on(NULL);            /* the driver's own start-up: nothing is directed */
        (void)op_unmask(NULL);
    } else {
        exec((int)rep.directives);           /* SOURCE_ON | UNMASK when ARMED, nothing when LATCHED */
    }
    return IRQF_OK;
}

static void try_reconnect(void)
{
    if (C == NULL ? irqf_client_open(&C, O.svc) != IRQF_OK : irqf_client_reconnect(C) != IRQF_OK) {
        return;
    }
    if (O.ungoverned) {
        /* Hand the line back in the safe state: the service's answer (ARMED
         * -> SOURCE_ON|UNMASK, LATCHED -> nothing) decides what comes next. */
        (void)hw_mask();
        (void)hw_source(false);
    }
    if (do_register() == IRQF_OK) {
        bump(&G.reconnects, 1u);
        say("service is back: registered again");
    } else if (O.ungoverned) {
        (void)hw_source(true);               /* refused: back to ungoverned operation */
        (void)hw_unmask();
    }
}

static void on_irq(void)
{
    B->delivered(bctx);
    bump(&G.events, 1u);
    if (!G.registered) {
        bump(&G.ungoverned_events, 1u);
        if (!O.ungoverned) {
            return;                          /* fail-safe: the line stays masked */
        }
        if (ug_tick_n < O.ug_budget) {       /* local budget, no service involved */
            ug_tick_n++;
            (void)op_service(NULL);
            bump(&G.ug_serviced, 1u);
            (void)hw_unmask();
        } else {
            ug_held = true;                  /* stays masked until the next tick */
            bump(&G.ug_throttled, 1u);
        }
        return;
    }
    tr_seq++;
    trace_ev(TR_IRQ_PULSE);
    uint32_t pend = 0u;
    int d = irqf_client_event(C, G.handle, &pend);
    trace_ev(TR_DECISION);
    if (d < 0) {
        on_err(d);
        return;
    }
    bump(&G.events_reported, 1u);
    if (G.mode == IRQF_MODE_OBSERVED) {
        /* OBSERVED: the driver services on its own authority and reports;
         * IRQ-Fence accounts and advises, nothing is enforced. */
        if (d & IRQF_D_ADVISORY) {
            bump(&G.advisories, 1u);
        }
        uint64_t t0 = mono_ns();
        int r = op_service(NULL);
        uint64_t dt = mono_ns() - t0;
        if (r >= 0) {
            int e = irqf_client_service_done(C, G.handle, (uint32_t)r, dt, &pend);
            if (e < 0) {
                on_err(e);
            }
        }
        (void)op_unmask(NULL);
        trace_ev(TR_DONE);
        return;
    }
    if (d == 0) {
        bump(&G.holds, 1u);                  /* no token: stays masked until a SERVICE directive */
    }
    exec(d);
    trace_ev(TR_DONE);
}

static void run_cmd(const char *cmd)
{
    unsigned v;
    int e = 0;
    bump(&G.commands, 1u);
    bool integration = strcmp(cmd, "report-storm") == 0 || strcmp(cmd, "device-fault") == 0 ||
                       strcmp(cmd, "device-timeout") == 0 || strncmp(cmd, "health ", 7) == 0 ||
                       strcmp(cmd, "self-recover") == 0 || strncmp(cmd, "bogus-report", 12) == 0;
    if (integration && !G.registered) {
        say("'%s' needs a registration (the service is unavailable)", cmd);
        return;
    }
    if (strcmp(cmd, "report-storm") == 0) {
        e = irqf_client_fault(C, G.handle, IRQF_FAULT_STORM, 0);
    } else if (strcmp(cmd, "device-fault") == 0) {
        e = irqf_client_fault(C, G.handle, IRQF_FAULT_HAL, 0);
    } else if (strcmp(cmd, "device-timeout") == 0) {
        e = irqf_client_fault(C, G.handle, IRQF_FAULT_TIMEOUT, 0);
    } else if (strcmp(cmd, "health ok") == 0) {
        e = irqf_client_health(C, G.handle, IRQF_HEALTH_OK, 0u);
    } else if (strcmp(cmd, "health degraded") == 0) {
        e = irqf_client_health(C, G.handle, IRQF_HEALTH_DEGRADED, 1u);
    } else if (strcmp(cmd, "self-recover") == 0) {
        e = irqf_client_recover(C, G.handle);
    } else if (sscanf(cmd, "bogus-report %u", &v) == 1) {
        for (unsigned k = 0; k < v && k < 64u; k++) {   /* SERVICE reports nobody asked for */
            int r = irqf_client_service_done(C, G.handle, IRQF_SVC_RES_PRODUCTIVE, 1000u, NULL);
            if (r < 0 && r != IRQF_E_PROTO) {
                e = r;
                break;
            }
        }
        if (e == 0) {
            drain();
        }
    } else if (strcmp(cmd, "hang") == 0) {
        say("[INJECTED] event thread hangs (no reports, no heartbeats) until 'resume'");
        atomic_store(&inj_hang, true);
    } else if (strcmp(cmd, "crash-in-service") == 0) {
        atomic_store(&inj_crash_in_service, true);
    } else if (strcmp(cmd, "crash-in-probe") == 0) {
        atomic_store(&inj_crash_in_probe, true);
    } else if (sscanf(cmd, "fail-mask %u", &v) == 1) {
        atomic_store(&inj_fail_mask, v);
    } else if (sscanf(cmd, "fail-unmask %u", &v) == 1) {
        atomic_store(&inj_fail_unmask, v);
    } else if (sscanf(cmd, "fail-source-off %u", &v) == 1) {
        atomic_store(&inj_fail_srcoff, v);
    } else if (sscanf(cmd, "fail-probe-run %u", &v) == 1) {
        atomic_store(&inj_fail_probe_run, v);
    } else if (sscanf(cmd, "slow-service %u", &v) == 1) {
        atomic_store(&inj_slow_ms, v);
    } else if (strcmp(cmd, "heartbeat off") == 0) {
        atomic_store(&inj_hb_off, true);
    } else if (strcmp(cmd, "heartbeat on") == 0) {
        atomic_store(&inj_hb_off, false);
    } else if (strcmp(cmd, "drain") == 0) {
        drain();
    } else {
        int r = B->command(bctx, cmd);
        if (r != 0) {
            say("unknown command '%s'", cmd);
        }
        return;
    }
    if (e < 0) {
        on_err(e);
    } else if (e > 0 && G.registered) {
        exec(e);
    }
}

static void shutdown_driver(void)
{
    if (G.registered) {
        (void)op_mask(NULL);
        (void)op_source_off(NULL);
        int e = irqf_client_unregister(C, G.handle);
        say("unregistered: %s", irqf_strerror(e < 0 ? e : IRQF_OK));
        pthread_mutex_lock(&mu);
        G.registered = false;
        pthread_mutex_unlock(&mu);
    } else {
        (void)hw_mask();                     /* e.g. stopping while ungoverned */
        (void)hw_source(false);
    }
    B->close(bctx);
    irqf_client_close(C);
    say("stopped: events=%llu services=%llu probes=%llu", (unsigned long long)G.events,
        (unsigned long long)G.services, (unsigned long long)G.probes);
}

static void *event_main(void *arg)
{
    (void)arg;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = O.prio;
    (void)pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    char err[160] = "";
    /* The backend (and its interrupt) is opened by the thread that will mask/unmask it. */
    if (B->open(&bctx, O.bargs, coid, O.prio, C_IRQ, err, sizeof err) != 0) {
        say("backend %s: %s", B->name, err);
        start_rc = 3;
        sem_post(&started);
        return NULL;
    }
    int e = irqf_client_open(&C, O.svc);
    if (e == IRQF_OK) {
        e = do_register();
    }
    if (e == IRQF_E_UNAVAIL && O.ungoverned) {
        /* Driver policy: the device starts without IRQ-Fence and joins it
         * when the service appears (checked every 200 ms). */
        (void)hw_source(true);
        (void)hw_unmask();
        say("integration service unavailable at start: UNGOVERNED operation (driver policy), local budget %u "
            "services per 10 ms; registering when it appears", O.ug_budget);
        e = IRQF_OK;
    }
    if (e != IRQF_OK) {
        say("cannot start: %s", irqf_strerror(e));
        B->close(bctx);
        if (C != NULL) {
            irqf_client_close(C);
        }
        start_rc = 3;
        sem_post(&started);
        return NULL;
    }
    timer_t tick;
    struct sigevent tev;
    SIGEV_PULSE_INIT(&tev, coid, O.prio, C_TICK, 0);
    struct itimerspec it = { { 0, TICK_NS }, { 0, TICK_NS } };
    if (timer_create(CLOCK_MONOTONIC, &tev, &tick) != 0 || timer_settime(tick, 0, &it, NULL) != 0) {
        say("tick timer: %s", strerror(errno));
    }
    start_rc = 0;
    sem_post(&started);

    uint64_t last_hb = mono_ns();
    unsigned rc_ticks = 0u, chk_ticks = 0u;
    for (;;) {
        struct _pulse p;
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR) {
                continue;
            }
            say("MsgReceivePulse: %s", strerror(errno));
            break;
        }
        while (atomic_load(&inj_hang)) {      /* injected hang: nothing is processed */
            struct timespec ts = { 0, 5000000L };
            nanosleep(&ts, NULL);
        }
        switch (p.code) {
        case C_IRQ:
            on_irq();
            break;
        case C_NOTIFY:
            bump(&G.notifies, 1u);
            drain();
            break;
        case C_TICK:
            if (!G.registered && O.ungoverned) {
                ug_tick_n = 0u;              /* new local budget period */
                if (ug_held) {
                    ug_held = false;
                    (void)hw_unmask();
                }
            }
            if (!G.registered) {
                if (++rc_ticks >= RECONNECT_TICKS) {
                    rc_ticks = 0u;
                    try_reconnect();
                }
                break;
            }
            if (O.hb_ns != 0u && !atomic_load(&inj_hb_off) && mono_ns() - last_hb >= O.hb_ns / 4u) {
                uint32_t pend = 0u;
                last_hb = mono_ns();
                e = irqf_client_heartbeat(C, G.handle, &pend);
                if (e < 0) {
                    on_err(e);
                    break;
                }
                bump(&G.heartbeats, 1u);
            }
            if (!G.notify || ++chk_ticks >= RECONNECT_TICKS) {
                /* No notification: poll every tick. With notification: still
                 * check the service every 200 ms, so that an idle driver also
                 * notices a service restart (a dead server sends nothing). */
                chk_ticks = 0u;
                drain();
            }
            break;
        case C_CMD:
            for (;;) {
                char cmd[96];
                pthread_mutex_lock(&mu);
                bool have = mb_n > 0u;
                if (have) {
                    memcpy(cmd, mbox[mb_head], sizeof cmd);
                    mb_head = (mb_head + 1u) % MBOX;
                    mb_n--;
                }
                pthread_mutex_unlock(&mu);
                if (!have) {
                    break;
                }
                if (strcmp(cmd, "exit") == 0) {
                    shutdown_driver();
                    exit(0);
                }
                run_cmd(cmd);
            }
            break;
        case C_STOP:
            shutdown_driver();
            exit(0);
        default:
            break;
        }
    }
    shutdown_driver();
    exit(1);
}

/* ---- resource manager: /dev/irqf-sample/NAME --------------------------------- */
static size_t status_text(char *buf, size_t n)
{
    pthread_mutex_lock(&mu);
    drv_status_t g = G;
    pthread_mutex_unlock(&mu);
    size_t k = 0u;
#define ADD(...) do { int w_ = snprintf(buf + k, n - k, __VA_ARGS__); if (w_ > 0) k += (size_t)w_ < n - k ? (size_t)w_ : n - k - 1u; } while (0)
    ADD("name=%s\nbackend=%s\nsource=%s\npid=%d\nregistered=%d\nhandle=0x%x\nmode=%s\ndcaps=0x%x\nscaps=0x%x\n"
        "notify=%d\nservice_instance=0x%x\n",
        O.name, B->name, B->source, (int)getpid(), (int)g.registered, g.handle, irqf_mode_str(g.mode),
        g.dcaps, g.scaps, (int)g.notify, g.instance);
    ADD("events=%llu\nevents_reported=%llu\nholds=%llu\nservices=%llu\nsvc_ns_total=%llu\nsvc_ns_max=%llu\n"
        "probes=%llu\nmasks=%llu\nunmasks=%llu\nsource_offs=%llu\nsource_ons=%llu\ndirective_sets=%llu\n"
        "notifies=%llu\nheartbeats=%llu\nfailures_reported=%llu\nerrors=%llu\nlast_err=%d\nregistrations=%llu\n"
        "reconnects=%llu\nsvc_lost=%llu\nungoverned_events=%llu\nadvisories=%llu\nrefused=%llu\ncommands=%llu\n",
        (unsigned long long)g.events, (unsigned long long)g.events_reported, (unsigned long long)g.holds,
        (unsigned long long)g.services, (unsigned long long)g.svc_ns_total, (unsigned long long)g.svc_ns_max,
        (unsigned long long)g.probes, (unsigned long long)g.masks, (unsigned long long)g.unmasks,
        (unsigned long long)g.src_off, (unsigned long long)g.src_on, (unsigned long long)g.directive_sets,
        (unsigned long long)g.notifies, (unsigned long long)g.heartbeats,
        (unsigned long long)g.failures_reported, (unsigned long long)g.errors, g.last_err,
        (unsigned long long)g.registrations, (unsigned long long)g.reconnects, (unsigned long long)g.svc_lost,
        (unsigned long long)g.ungoverned_events, (unsigned long long)g.advisories,
        (unsigned long long)g.refused, (unsigned long long)g.commands);
    ADD("fail_policy=%s\nug_budget=%u\nug_serviced=%llu\nug_throttled=%llu\n",
        O.ungoverned ? "ungoverned" : "safe", O.ug_budget, (unsigned long long)g.ug_serviced,
        (unsigned long long)g.ug_throttled);
    irqf_reg_tele_t t;
    if (g.registered && irqf_client_tele(C, g.handle, &t) == IRQF_OK) {
        ADD("svc_state=%s\nsvc_reason=%s\nsvc_strikes=%u\nsvc_events=%llu\nsvc_passes=%llu\nsvc_holds=%llu\n"
            "svc_quarantines=%llu\nsvc_probes=%llu\nsvc_reports=%llu\nsvc_ns_total_svc=%llu\nsvc_hb_missed=%llu\n"
            "svc_timeouts=%llu\nsvc_directive_failures=%llu\nsvc_recoveries=%llu\nsvc_proto_violations=%llu\n",
            irqf_state_str(t.state), irqf_reason_str(t.reason), t.strikes, (unsigned long long)t.events,
            (unsigned long long)t.passes, (unsigned long long)t.holds, (unsigned long long)t.quarantines,
            (unsigned long long)t.probes, (unsigned long long)t.svc_reports,
            (unsigned long long)t.svc_ns_total, (unsigned long long)t.hb_missed,
            (unsigned long long)t.svc_timeouts, (unsigned long long)t.directive_failures,
            (unsigned long long)t.recoveries, (unsigned long long)t.proto_violations);
    } else {
        ADD("svc_state=%s\n", g.registered ? "unknown" : "not-registered");
    }
    if (k < n) {
        int w = B->status(bctx, buf + k, n - k);
        if (w > 0) {
            k += (size_t)w < n - k ? (size_t)w : n - k - 1u;
        }
    }
#undef ADD
    return k;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, void *ocbv)
{
    iofunc_ocb_t *ocb = ocbv;
    int nonblock, st = iofunc_read_verify(ctp, msg, ocb, &nonblock);
    if (st != EOK) {
        return st;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    static char buf[4096];                    /* one resource-manager thread */
    size_t n = status_text(buf, sizeof buf);
    size_t off = (size_t)ocb->offset;
    size_t nb = off < n ? n - off : 0u;
    if (nb > msg->i.nbytes) {
        nb = msg->i.nbytes;
    }
    ocb->offset += (off_t)nb;
    MsgReply(ctp->rcvid, (long)nb, buf + off, nb);
    return _RESMGR_NOREPLY;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, void *ocbv)
{
    iofunc_ocb_t *ocb = ocbv;
    int st = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (st != EOK) {
        return st;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    size_t n = msg->i.nbytes;
    char cmd[96];
    if (n == 0u || n >= sizeof cmd) {
        return EINVAL;
    }
    if (resmgr_msgread(ctp, cmd, n, sizeof msg->i) != (ssize_t)n) {
        return EIO;
    }
    cmd[n] = '\0';
    while (n > 0u && (cmd[n - 1u] == '\n' || cmd[n - 1u] == '\r' || cmd[n - 1u] == ' ')) {
        cmd[--n] = '\0';
    }
    if (strcmp(cmd, "resume") == 0) {         /* must work while the event thread hangs */
        atomic_store(&inj_hang, false);
    } else {
        pthread_mutex_lock(&mu);
        bool full = mb_n == MBOX;
        if (!full) {
            snprintf(mbox[(mb_head + mb_n) % MBOX], sizeof mbox[0], "%s", cmd);
            mb_n++;
        }
        pthread_mutex_unlock(&mu);
        if (full) {
            return EAGAIN;
        }
        (void)MsgSendPulse(coid, O.prio, C_CMD, 0);
    }
    _IO_SET_WRITE_NBYTES(ctp, (long)msg->i.nbytes);
    return EOK;
}

static void *sig_main(void *arg)
{
    sigset_t *set = arg;
    int sig;
    if (sigwait(set, &sig) == 0) {
        atomic_store(&inj_hang, false);       /* a stop must always be processed */
        (void)MsgSendPulse(coid, O.prio, C_STOP, 0);
    }
    return NULL;
}

static void fatal(int sig)
{
    if (B->quiesce != NULL && bctx != NULL) {
        B->quiesce(bctx);                     /* device stops driving its interrupt */
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void usage(void)
{
    fprintf(stderr, "usage: irqf-sample-driver -n NAME [-s svc] [-p path] [-B backend_args] [-m managed|observed]\n"
                    "       [-H heartbeat_ms] [-T svc_timeout_ms] [-W hold_window_ms] [-S max_strikes]\n"
                    "       [-K k_defer] [-b backoff_min_ms] [-N] [-P prio] [-F safe|ungoverned] [-L budget]\n"
                    "       [-t] [-v]\n");
}

int main(int argc, char **argv)
{
    O.mode = IRQF_MODE_DRIVER_MANAGED;
    O.want_notify = true;
    O.prio = 15;
    O.bargs = "";
    O.ug_budget = 4u;
    int c;
    while ((c = getopt(argc, argv, "n:s:p:B:m:H:T:W:S:K:b:NP:F:L:tv")) != -1) {
        switch (c) {
        case 'F':
            if (strcmp(optarg, "safe") == 0) {
                O.ungoverned = false;
            } else if (strcmp(optarg, "ungoverned") == 0) {
                O.ungoverned = true;
            } else {
                usage();
                return 2;
            }
            break;
        case 'L': O.ug_budget = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 't': O.trace = true; break;
        case 'n': O.name = optarg; break;
        case 's': O.svc = optarg; break;
        case 'p': O.path = optarg; break;
        case 'B': O.bargs = optarg; break;
        case 'm':
            if (strcmp(optarg, "managed") == 0) {
                O.mode = IRQF_MODE_DRIVER_MANAGED;
            } else if (strcmp(optarg, "observed") == 0) {
                O.mode = IRQF_MODE_OBSERVED;
            } else {
                usage();
                return 2;
            }
            break;
        case 'H': O.hb_ns = strtoull(optarg, NULL, 10) * 1000000ull; break;
        case 'T': O.svc_to_ns = strtoull(optarg, NULL, 10) * 1000000ull; break;
        case 'W': O.hold_ns = strtoull(optarg, NULL, 10) * 1000000ull; break;
        case 'S': O.max_strikes = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'K': O.k_defer = (uint32_t)strtoul(optarg, NULL, 10); break;
        case 'b': O.backoff_ns = strtoull(optarg, NULL, 10) * 1000000ull; break;
        case 'N': O.want_notify = false; break;
        case 'P': O.prio = atoi(optarg); break;
        case 'v': O.verbose = true; break;
        default:
            usage();
            return 2;
        }
    }
    if (O.name == NULL || O.prio < 1 || O.prio > 63) {
        usage();
        return 2;
    }
    static char path[128];
    if (O.path == NULL) {
        snprintf(path, sizeof path, "/dev/irqf-sample/%s", O.name);
        O.path = path;
    }
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    signal(SIGSEGV, fatal);
    signal(SIGBUS, fatal);
    signal(SIGILL, fatal);
    signal(SIGFPE, fatal);
    signal(SIGABRT, fatal);

    chid = ChannelCreate(_NTO_CHF_PRIVATE);
    coid = chid == -1 ? -1 : ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("irqf-sample-driver: channel");
        return 1;
    }
    sem_init(&started, 0, 0);
    pthread_t et, st;
    if (pthread_create(&et, NULL, event_main, NULL) != 0) {
        perror("irqf-sample-driver: event thread");
        return 1;
    }
    while (sem_wait(&started) == -1 && errno == EINTR) {
    }
    if (start_rc != 0) {
        return start_rc;
    }
    pthread_create(&st, NULL, sig_main, &set);

    dispatch_t *dpp = dispatch_create();
    if (dpp == NULL) {
        perror("irqf-sample-driver: dispatch_create");
        return 1;
    }
    static resmgr_connect_funcs_t cf;
    static resmgr_io_funcs_t iof;
    static iofunc_attr_t attr;
    resmgr_attr_t ra;
    memset(&ra, 0, sizeof ra);
    ra.nparts_max = 1;
    ra.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read;
    iof.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0644, NULL, NULL);   /* commands: root only */
    if (resmgr_attach(dpp, &ra, O.path, _FTYPE_ANY, 0, &cf, &iof, &attr) == -1) {
        say("resmgr_attach(%s): %s: stopping", O.path, strerror(errno));
        (void)MsgSendPulse(coid, O.prio, C_STOP, 0);   /* unregisters cleanly, then exits */
        pthread_join(et, NULL);
        return 1;
    }
    say("serving %s (backend %s: %s)", O.path, B->name, B->source);
    resmgr_context_t *ctp = resmgr_context_alloc(dpp);
    for (;;) {
        resmgr_context_t *n = resmgr_block(ctp);
        if (n == NULL) {
            if (errno == EINTR) {
                continue;
            }
            say("resmgr_block: %s", strerror(errno));
            break;
        }
        ctp = n;
        resmgr_handler(ctp);
    }
    return 1;
}
