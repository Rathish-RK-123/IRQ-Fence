/*
 * test_real_driver_integration.c - irqf-test-rdi: REAL driver integration.
 *
 * Exercises the PUBLIC client API (include/irqf/irqf_client.h, libirqf_client)
 * against the REAL service binary (irqf-svcd, separate process) and the
 * independent sample driver (irqf-sample-driver, separate processes, QNX
 * resource managers). Nothing here links the registry or the service.
 *
 * Labels:
 *   [SYNTHETIC]  interrupt events come from the sample driver's SYNTHETIC
 *                event source (software device + software line). The
 *                integration (processes, messages, directives, the driver's
 *                own operations) is real; the interrupt is not.
 *   [API]        a direct client-API / protocol check, no interrupt involved.
 *   [PROCESS]    real process lifecycle (signals, death, restart).
 *
 *   irqf-test-rdi [-b bindir]        (root: name_attach and resmgr_attach)
 * Uses only its own service name (irqf/rdi<pid>), state directory
 * (/tmp/irqf-rdi-<pid>) and driver paths (/dev/irqf-sample/r<pid>-*); stops
 * only the processes it started.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "irqf/irqf_client.h"
#include "irqf/irqf_names.h"
#include "../../fw/qnx/irqf_proto.h"   /* only for the malformed-message tests (T13) */

extern char **environ;

static int npass, nfail;
static char BIN[256] = "out/fw";
static char SVC[64], SVC2[64], STATE[128], PFX[16];
static pid_t svcd_pid = -1;
static irqf_client_t *C;               /* the test's own connection (root: operator) */

#define MAXP 64
static pid_t kids[MAXP];
static int nkids;

static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("  %s  ", ok ? "PASS" : "FAIL");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
    ok ? npass++ : nfail++;
}
#define CHECK(cond, ...) check((cond), __VA_ARGS__)

static void group(const char *t)
{
    printf("\n== %s\n", t);
    fflush(stdout);
}

static void msleep(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ---- processes ------------------------------------------------------------ */
static pid_t spawn_v(const char *log, char *const argv[])
{
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, log, O_WRONLY | O_CREAT | O_APPEND, 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    pid_t pid = -1;
    int e = posix_spawn(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (e != 0) {
        printf("  spawn %s: %s\n", argv[0], strerror(e));
        return -1;
    }
    if (nkids < MAXP) {
        kids[nkids++] = pid;
    }
    return pid;
}

static void forget(pid_t pid)
{
    for (int i = 0; i < nkids; i++) {
        if (kids[i] == pid) {
            kids[i] = kids[--nkids];
            return;
        }
    }
}

/* Wait for a child; -1 on timeout. Returns the raw wait status. */
static int reap(pid_t pid, int ms)
{
    uint64_t end = now_ms() + (uint64_t)ms;
    for (;;) {
        int st;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            forget(pid);
            return st;
        }
        if (r == -1 || now_ms() > end) {
            return -1;
        }
        msleep(10);
    }
}

static int stop(pid_t pid, int sig, int ms)
{
    if (pid <= 0) {
        return -1;
    }
    kill(pid, sig);
    int st = reap(pid, ms);
    if (st == -1) {
        kill(pid, SIGKILL);
        (void)reap(pid, 2000);
    }
    return st;
}

static bool exited_ok(int st) { return st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0; }

static pid_t start_svcd(const char *name, const char *extra)
{
    char log[160];
    snprintf(log, sizeof log, "%s/svcd.log", STATE);
    char *argv[8];
    int n = 0;
    char b[300];
    snprintf(b, sizeof b, "%s/irqf-svcd", BIN);
    argv[n++] = b;
    argv[n++] = "-s";
    argv[n++] = STATE;
    argv[n++] = "-n";
    argv[n++] = (char *)name;
    if (extra != NULL) {
        argv[n++] = (char *)extra;
    }
    argv[n] = NULL;
    pid_t pid = spawn_v(log, argv);
    for (int k = 0; pid > 0 && k < 200; k++) {
        int coid = name_open(name, 0);
        if (coid != -1) {
            name_close(coid);
            return pid;
        }
        msleep(10);
    }
    return -1;
}

static void dpath(const char *name, char *out, size_t n)
{
    snprintf(out, n, "/dev/irqf-sample/%s%s", PFX, name);
}

static void dname(const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s%s", PFX, name);
}

/* Start a sample driver; NULL-terminated extra arguments. Returns the pid, or
 * -(exit code) - 1000 if it exited before serving its path. */
static pid_t start_drv(const char *name, const char *svc, ...)
{
    char log[200], b[300], full[64], path[128];
    snprintf(log, sizeof log, "%s/drv-%s.log", STATE, name);
    snprintf(b, sizeof b, "%s/irqf-sample-driver", BIN);
    dname(name, full, sizeof full);
    dpath(name, path, sizeof path);
    char *argv[32];
    int n = 0;
    argv[n++] = b;
    argv[n++] = "-n";
    argv[n++] = full;
    argv[n++] = "-s";
    argv[n++] = (char *)svc;
    va_list ap;
    va_start(ap, svc);
    for (const char *a; n < 30 && (a = va_arg(ap, const char *)) != NULL;) {
        argv[n++] = (char *)a;
    }
    va_end(ap);
    argv[n] = NULL;
    pid_t pid = spawn_v(log, argv);
    if (pid <= 0) {
        return -1;
    }
    for (int k = 0; k < 300; k++) {
        struct stat sb;
        if (stat(path, &sb) == 0) {
            return pid;
        }
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid) {
            forget(pid);
            return -1000 - (WIFEXITED(st) ? WEXITSTATUS(st) : 128);
        }
        msleep(10);
    }
    return pid;
}

/* ---- driver resource manager --------------------------------------------- */
static int dcmd(const char *name, const char *cmd)
{
    char path[128];
    dpath(name, path, sizeof path);
    int fd = open(path, O_WRONLY);
    if (fd == -1) {
        return -errno;
    }
    ssize_t w = write(fd, cmd, strlen(cmd));
    int e = w == (ssize_t)strlen(cmd) ? 0 : -errno;
    close(fd);
    msleep(5);
    return e;
}

static bool dstatus(const char *name, char *buf, size_t n)
{
    char path[128];
    dpath(name, path, sizeof path);
    int fd = open(path, O_RDONLY);
    if (fd == -1) {
        buf[0] = '\0';
        return false;
    }
    ssize_t r = read(fd, buf, n - 1u);
    close(fd);
    buf[r > 0 ? r : 0] = '\0';
    return r > 0;
}

static bool kv(const char *buf, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    for (const char *p = buf; p != NULL && *p != '\0';) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char *v = p + kl + 1;
            size_t l = strcspn(v, "\n");
            l = l < n - 1u ? l : n - 1u;
            memcpy(out, v, l);
            out[l] = '\0';
            return true;
        }
        p = strchr(p, '\n');
        p = p != NULL ? p + 1 : NULL;
    }
    return false;
}

static unsigned long long du(const char *name, const char *key)
{
    char buf[4096], v[64];
    if (!dstatus(name, buf, sizeof buf) || !kv(buf, key, v, sizeof v)) {
        return ~0ull;
    }
    return strtoull(v, NULL, 0);
}

static bool ds(const char *name, const char *key, const char *want)
{
    char buf[4096], v[64];
    return dstatus(name, buf, sizeof buf) && kv(buf, key, v, sizeof v) && strcmp(v, want) == 0;
}

static bool wait_du_ge(const char *name, const char *key, unsigned long long want, int ms)
{
    for (uint64_t end = now_ms() + (uint64_t)ms; now_ms() <= end; msleep(10)) {
        unsigned long long v = du(name, key);
        if (v != ~0ull && v >= want) {
            return true;
        }
    }
    return false;
}

static bool wait_ds(const char *name, const char *key, const char *want, int ms)
{
    for (uint64_t end = now_ms() + (uint64_t)ms; now_ms() <= end; msleep(10)) {
        if (ds(name, key, want)) {
            return true;
        }
    }
    return false;
}

/* ---- service side ---------------------------------------------------------- */
static bool tele(irqf_client_t *c, const char *name, irqf_reg_tele_t *t)
{
    char full[64];
    dname(name, full, sizeof full);
    uint32_t h;
    return irqf_client_lookup(c, full, &h) == IRQF_OK && irqf_client_tele(c, h, t) == IRQF_OK;
}

static uint32_t handle_of(const char *name)
{
    char full[64];
    dname(name, full, sizeof full);
    uint32_t h = 0u;
    return irqf_client_lookup(C, full, &h) == IRQF_OK ? h : 0u;
}

static bool wait_state(const char *name, uint32_t state, int ms)
{
    irqf_reg_tele_t t;
    for (uint64_t end = now_ms() + (uint64_t)ms; now_ms() <= end; msleep(10)) {
        if (tele(C, name, &t) && t.state == state) {
            return true;
        }
    }
    return false;
}

/* A quarantine is an EVENT; QUARANTINED is a transient state. With a short
 * backoff the state can last less than one poll (the fault record is written
 * durably before the directive, and the backoff deadline may already be due
 * when the next message is handled), so checks of "a quarantine happened"
 * wait for the service's quarantine counter, not for the state. */
static bool wait_quarantines(const char *name, uint64_t want, int ms)
{
    irqf_reg_tele_t t;
    for (uint64_t end = now_ms() + (uint64_t)ms; now_ms() <= end; msleep(10)) {
        if (tele(C, name, &t) && t.quarantines >= want) {
            return true;
        }
    }
    return false;
}
static bool has_hist(const char *name, uint32_t kind, uint32_t *detail, uint32_t *reason)
{
    uint32_t h = handle_of(name), n = 0u;
    irqf_hist_t hv[IRQF_HIST_MAX];
    if (h == 0u || irqf_client_history(C, h, hv, IRQF_HIST_MAX, &n) != IRQF_OK) {
        return false;
    }
    for (uint32_t i = n; i-- > 0u;) {           /* newest first */
        if (hv[i].kind == kind) {
            if (detail != NULL) *detail = hv[i].detail;
            if (reason != NULL) *reason = hv[i].reason;
            return true;
        }
    }
    return false;
}

static bool wait_hist(const char *name, uint32_t kind, int ms)
{
    for (uint64_t end = now_ms() + (uint64_t)ms; now_ms() <= end; msleep(10)) {
        if (has_hist(name, kind, NULL, NULL)) {
            return true;
        }
    }
    return false;
}

static void print_hist(const char *name)
{
    uint32_t h = handle_of(name), n = 0u;
    irqf_hist_t hv[IRQF_HIST_MAX];
    if (h != 0u && irqf_client_history(C, h, hv, IRQF_HIST_MAX, &n) == IRQF_OK) {
        printf("     history %s%s:", PFX, name);
        for (uint32_t i = 0; i < n; i++) {
            printf(" %s(%s)", irqf_hist_str(hv[i].kind), irqf_reason_str(hv[i].reason));
        }
        printf("\n");
    }
}

static irqf_reg_req_t req_dm(const char *name, uint32_t dcaps)
{
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    dname(name, q.name, sizeof q.name);
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = dcaps;
    return q;
}

#define FULL (IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_PROBE | IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION)

/* ---- concurrency (T11) -------------------------------------------------------- */
typedef struct {
    pthread_barrier_t *bar;
    char name[IRQF_NAME_MAX];
    int st;
    uint32_t h;
    irqf_client_t *c;
} reg_job_t;

static void *reg_thread(void *arg)
{
    reg_job_t *j = arg;
    j->st = irqf_client_open(&j->c, SVC);
    pthread_barrier_wait(j->bar);
    if (j->st == IRQF_OK) {
        irqf_reg_req_t q;
        memset(&q, 0, sizeof q);
        q.api_version = IRQF_API_VERSION;
        snprintf(q.name, sizeof q.name, "%s", j->name);
        q.mode = IRQF_MODE_DRIVER_MANAGED;
        q.dcaps = FULL;
        irqf_reg_rep_t rep;
        j->st = irqf_client_register(j->c, &q, &rep);
        j->h = rep.handle;
    }
    return NULL;
}

/* ---- unprivileged child (T14) ------------------------------------------------- */
#define UNPRIV_UID 61001
static int unpriv_child(uint32_t victim, const char *victim_path)
{
    if (setgid(UNPRIV_UID) != 0 || setuid(UNPRIV_UID) != 0) {
        return 100;
    }
    irqf_client_t *c;
    if (irqf_client_open(&c, SVC) != IRQF_OK) {
        return 101;
    }
    int bad = 0;
    if (irqf_client_quarantine(c, victim, 1) != IRQF_E_PERM) bad |= 1;
    if (irqf_client_recover(c, victim) != IRQF_E_PERM) bad |= 2;
    if (irqf_client_unregister(c, victim) != IRQF_E_PERM) bad |= 4;
    if (irqf_client_event(c, victim, NULL) != IRQF_E_PERM) bad |= 8;
    if (irqf_client_service_done(c, victim, 0u, 1u, NULL) != IRQF_E_PERM) bad |= 16;
    if (irqf_client_heartbeat(c, victim, NULL) != IRQF_E_PERM) bad |= 32;
    if (irqf_client_directive_failed(c, victim, IRQF_D_MASK, 0u, NULL) != IRQF_E_PERM) bad |= 64;
    irqf_reg_tele_t t;                               /* reading is allowed */
    if (irqf_client_tele(c, victim, &t) != IRQF_OK) bad |= 128;
    int fd = open(victim_path, O_WRONLY);            /* driver commands: root only (0644) */
    if (fd != -1 || errno != EACCES) bad |= 256;
    if (fd != -1) close(fd);
    irqf_client_close(c);
    return bad == 0 ? 0 : (bad & 0x7F) | 0x80 * ((bad >> 7) != 0);
}

/* Register NAME as uid 'uid' in a child and exit WITHOUT unregistering. */
static int reg_as(uid_t uid, const char *name)
{
    pid_t p = fork();
    if (p == 0) {
        if (uid != 0 && (setgid(uid) != 0 || setuid(uid) != 0)) {
            _exit(100);
        }
        irqf_client_t *c;
        if (irqf_client_open(&c, SVC) != IRQF_OK) {
            _exit(101);
        }
        irqf_reg_req_t q = req_dm(name, FULL);
        irqf_reg_rep_t rep;
        int st = irqf_client_register(c, &q, &rep);
        _exit(st == IRQF_OK ? 0 : (st == IRQF_E_PERM ? 6 : 7));
    }
    int st;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 200;
}

/* =========================================================================== */
int main(int argc, char **argv)
{
    int c;
    while ((c = getopt(argc, argv, "b:")) != -1) {
        if (c == 'b') {
            snprintf(BIN, sizeof BIN, "%s", optarg);
        }
    }
    if (geteuid() != 0) {
        fprintf(stderr, "irqf-test-rdi: needs root (name_attach and resmgr_attach)\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    int me = (int)getpid();
    snprintf(SVC, sizeof SVC, "irqf/rdi%d", me);
    snprintf(SVC2, sizeof SVC2, "irqf/rdi%db", me);
    snprintf(STATE, sizeof STATE, "/tmp/irqf-rdi-%d", me);
    snprintf(PFX, sizeof PFX, "r%d-", me % 100000);
    mkdir(STATE, 0700);
    printf("irqf-test-rdi: service %s, state %s, drivers /dev/irqf-sample/%s*, binaries %s\n", SVC, STATE, PFX, BIN);
    printf("labels: [SYNTHETIC] software event source (no hardware interrupt), [API] client/protocol, [PROCESS] lifecycle\n");

    /* ---------------------------------------------------------------- T01 */
    group("T01 driver registration [SYNTHETIC]");
    svcd_pid = start_svcd(SVC, NULL);
    CHECK(svcd_pid > 0, "irqf-svcd started as a separate process (pid %d)", (int)svcd_pid);
    CHECK(irqf_client_open(&C, SVC) == IRQF_OK, "public client library connects (irqf_client_open)");
    irqf_svc_info_t inf;
    CHECK(irqf_client_info(C, &inf) == IRQF_OK && inf.api_version == IRQF_API_VERSION &&
          (inf.scaps & IRQF_SCAP_HEALTH) && inf.instance != 0u,
          "service info: api %u, scaps 0x%x (HEALTH offered), instance 0x%x", inf.api_version, inf.scaps, inf.instance);
    pid_t pa = start_drv("a", SVC, "-B", "rate=200,svc_us=20", NULL);
    CHECK(pa > 0, "irqf-sample-driver 'a' started (pid %d), its resource manager is serving", (int)pa);
    irqf_reg_tele_t t, t2;
    CHECK(tele(C, "a", &t) && t.mode == IRQF_MODE_DRIVER_MANAGED && t.live == 1u,
          "registration visible in the service: mode %s live %u", irqf_mode_str(t.mode), t.live);
    CHECK(t.owner_pid == (uint32_t)pa && t.owner_uid == 0u,
          "identity recorded by the service: owner pid %u (driver %d), uid %u", t.owner_pid, (int)pa, t.owner_uid);
    CHECK(ds("a", "registered", "1") && ds("a", "mode", "DRIVER_MANAGED"), "driver reports registered=1 mode=DRIVER_MANAGED");
    CHECK(wait_state("a", 0u, 1000), "state ARMED after the driver carried out SOURCE_ON|UNMASK");
    CHECK(has_hist("a", IRQF_H_REGISTERED, NULL, NULL), "history: REGISTERED");

    /* ---------------------------------------------------------------- T02 */
    group("T02 capability negotiation [API]");
    {
        unsigned long long dc = du("a", "dcaps"), sc = du("a", "scaps");
        CHECK((dc & (FULL | IRQF_DCAP_NOTIFY)) == (FULL | IRQF_DCAP_NOTIFY),
              "driver declared MASK_LINE|SOURCE_CTL|PROBE|SVC_REPORT|ADMISSION|NOTIFY: granted dcaps 0x%llx", dc);
        CHECK((sc & (IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE | IRQF_SCAP_NOTIFY)) ==
              (IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE | IRQF_SCAP_NOTIFY), "granted scaps 0x%llx", sc);
        irqf_reg_rep_t rep;
        irqf_reg_req_t q = req_dm("neg", FULL | (1u << 20));
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_NOTSUP, "unknown driver capability bit -> NOTSUP");
        q = req_dm("neg", IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION);
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_NOTSUP,
              "DRIVER_MANAGED without a way to contain (no MASK_LINE/SOURCE_CTL) -> NOTSUP, not pretended");
        q.flags = IRQF_RF_ALLOW_DEGRADE;
        int e = irqf_client_register(C, &q, &rep);
        CHECK(e == IRQF_OK && rep.mode == IRQF_MODE_OBSERVED, "same with ALLOW_DEGRADE -> granted OBSERVED");
        if (e == IRQF_OK) {
            CHECK(irqf_client_unregister(C, rep.handle) == IRQF_OK, "degraded registration unregistered");
        }
        q = req_dm("neg", FULL);
        q.mode = IRQF_MODE_OWNED;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_NOTSUP, "OWNED through the service -> NOTSUP (never takes an interrupt)");
        q = req_dm("neg", IRQF_DCAP_SVC_REPORT);
        q.mode = IRQF_MODE_OBSERVED;
        q.want_scaps = IRQF_SCAP_QUARANTINE;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_NOTSUP, "OBSERVED asking for enforcement -> NOTSUP");
        q = req_dm("neg", FULL);
        q.heartbeat_ns = 100000000ull;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_INVAL, "heartbeat lease without DCAP_HEARTBEAT -> INVAL");
        q.dcaps |= IRQF_DCAP_HEARTBEAT;
        q.heartbeat_ns = 500000ull;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_INVAL, "heartbeat lease below 1 ms -> INVAL");
    }

    /* ---------------------------------------------------------------- T03 */
    group("T03 normal interrupt-event reporting [SYNTHETIC]");
    {
        msleep(1000);
        dcmd("a", "rate 0");
        msleep(150);
        unsigned long long ev = du("a", "events"), rep = du("a", "events_reported"), del = du("a", "dev_delivered");
        CHECK(tele(C, "a", &t), "telemetry read");
        CHECK(ev >= 150u, "driver received %llu synthetic interrupt events at 200 Hz", ev);
        CHECK(rep == ev && del == ev, "every delivered event was reported: delivered %llu, received %llu, reported %llu", del, ev, rep);
        CHECK(t.events == rep, "service accounted exactly the reported events: %llu == %llu", (unsigned long long)t.events, rep);
        CHECK(t.state == 0u && t.quarantines == 0u, "no quarantine under normal load (state %s)", irqf_state_str(t.state));
    }

    /* ---------------------------------------------------------------- T04 */
    group("T04 service-time accounting [SYNTHETIC]");
    {
        unsigned long long sv = du("a", "services"), dns = du("a", "svc_ns_total");
        CHECK(tele(C, "a", &t), "telemetry read");
        CHECK(t.svc_reports == sv && t.passes == sv, "service reports %llu == passes %llu == driver service passes %llu",
              (unsigned long long)t.svc_reports, (unsigned long long)t.passes, sv);
        double mean = t.svc_reports ? (double)t.svc_ns_total / (double)t.svc_reports : 0.0;
        CHECK(mean >= 20000.0, "mean reported service time %.1f us >= the synthetic 20 us service routine", mean / 1e3);
        CHECK(t.svc_ns_total >= dns && t.svc_ns_max > 0u,
              "reported total %.3f ms covers the driver's own measured %.3f ms; max %.1f us",
              (double)t.svc_ns_total / 1e6, (double)dns / 1e6, (double)t.svc_ns_max / 1e3);
    }

    /* ---------------------------------------------------------------- T05 */
    group("T05 token-budget exhaustion (admission) [SYNTHETIC]");
    {
        pid_t pb = start_drv("budget", SVC, "-K", "100000", "-B", "svc_us=5", NULL);
        CHECK(pb > 0 && wait_state("budget", 0u, 1000), "driver 'budget' (k_defer 100000: never quarantines) ARMED");
        tele(C, "budget", &t);
        uint64_t t0 = now_ms();
        dcmd("budget", "storm on");
        msleep(300);
        dcmd("budget", "storm off");
        uint64_t dt = now_ms() - t0;
        msleep(100);
        tele(C, "budget", &t2);
        uint64_t ev = t2.events - t.events, ps = t2.passes - t.passes, ho = t2.holds - t.holds;
        uint64_t limit = 4u + (dt * 1000u) / 250u + 8u;   /* burst + window / tau + slack */
        /* Admission DEFERS service (the line stays masked while an event is
         * held), so every event is served once - but no faster than the budget. */
        CHECK(ho > 0u, "storm: %llu events, %llu passes, %llu holds (events held for lack of a token)",
              (unsigned long long)ev, (unsigned long long)ps, (unsigned long long)ho);
        CHECK(ps <= limit && ev <= limit, "admitted passes %llu (and events %llu) <= token budget %llu for %llu ms "
              "at tau 250 us, burst 4", (unsigned long long)ps, (unsigned long long)ev,
              (unsigned long long)limit, (unsigned long long)dt);
        CHECK(du("budget", "holds") > 0u, "the driver saw held events (no SERVICE granted, line left masked): %llu",
              du("budget", "holds"));
        CHECK(wait_state("budget", 0u, 1000), "back to ARMED after the storm");
        CHECK(exited_ok(stop(pb, SIGTERM, 3000)), "driver 'budget' stopped cleanly");
    }

    /* ---------------------------------------------------------------- T06..T08 */
    group("T06 quarantine directive delivery [SYNTHETIC]");
    pid_t pq = start_drv("q", SVC, "-b", "1000", "-S", "5", NULL);
    CHECK(pq > 0 && wait_state("q", 0u, 1000), "driver 'q' (backoff 1 s) ARMED");
    unsigned long long s0 = du("q", "source_offs"), ds0 = du("q", "directive_sets");
    dcmd("q", "storm on");
    CHECK(wait_state("q", 2u, 2000), "token bucket detected the storm: QUARANTINED");
    tele(C, "q", &t);
    CHECK(t.reason == 1u, "reason %s (k_defer holds within the hold window)", irqf_reason_str(t.reason));
    CHECK(wait_du_ge("q", "source_offs", s0 + 1u, 500) && du("q", "directive_sets") > ds0,
          "SOURCE_OFF directive reached the driver and was executed (source_offs %llu); the held event had "
          "left the line masked, so no MASK was needed (masks %llu)", du("q", "source_offs"), du("q", "masks"));
    CHECK(has_hist("q", IRQF_H_QUARANTINED, NULL, NULL), "history: QUARANTINED");

    group("T07 driver execution of quarantine [SYNTHETIC]");
    CHECK(ds("q", "line_masked", "1") && ds("q", "source_enabled", "0"),
          "the driver's OWN line is masked and its device source is off");
    {
        tele(C, "q", &t);
        unsigned long long d0 = du("q", "dev_delivered");
        msleep(400);
        tele(C, "q", &t2);
        CHECK(t2.events == t.events && du("q", "dev_delivered") == d0,
              "contained: no event delivered or reported during 400 ms of quarantine (stuck cause still active)");
    }

    group("T08 recovery and re-registration [SYNTHETIC][PROCESS]");
    dcmd("q", "storm off");
    CHECK(wait_state("q", 0u, 4000), "backoff -> PROBE directive -> driver probe ok -> PROBING trial -> ARMED");
    CHECK(du("q", "probes") >= 1u, "the driver ran its own probe (%llu)", du("q", "probes"));
    CHECK(has_hist("q", IRQF_H_PROBING, NULL, NULL) && has_hist("q", IRQF_H_RECOVERED, NULL, NULL), "history: PROBING, RECOVERED");
    CHECK(ds("q", "line_masked", "0") && ds("q", "source_enabled", "1"), "line unmasked and source on again");
    print_hist("q");
    tele(C, "q", &t);
    uint32_t strikes_q = t.strikes;
    {
        int st = stop(pq, SIGTERM, 3000);
        CHECK(exited_ok(st), "SIGTERM: driver unregistered and exited 0");
        uint32_t h;
        char full[64];
        dname("q", full, sizeof full);
        CHECK(irqf_client_lookup(C, full, &h) == IRQF_E_NOENT, "registration removed (no stale registration)");
        pq = start_drv("q", SVC, "-b", "1000", NULL);
        CHECK(pq > 0 && wait_state("q", 0u, 1000), "re-registration of the same name accepted");
        tele(C, "q", &t);
        CHECK(t.strikes == strikes_q && strikes_q >= 1u, "strikes %u restored from the fault record (were %u)", t.strikes, strikes_q);
        CHECK(exited_ok(stop(pq, SIGTERM, 3000)), "driver 'q' stopped cleanly");
    }

    /* ---------------------------------------------------------------- T09 */
    group("T09 driver crash and disconnect [SYNTHETIC][PROCESS]");
    {
        pid_t pc = start_drv("crash", SVC, "-B", "rate=200", NULL);
        CHECK(pc > 0 && wait_state("crash", 0u, 1000), "driver 'crash' ARMED");
        dcmd("crash", "crash-in-service");
        int st = reap(pc, 3000);
        CHECK(st != -1 && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL,
              "driver process died abruptly inside its service routine (SIGKILL, no cleanup)");
        msleep(100);
        CHECK(tele(C, "crash", &t) && t.live == 0u && t.health == IRQF_HEALTH_DEAD,
              "service saw the connection go: live %u health DEAD", t.live);
        CHECK(t.crashes == 1u && t.disconnects == 1u, "counted as device evidence: crashes %u disconnects %llu",
              t.crashes, (unsigned long long)t.disconnects);
        CHECK(has_hist("crash", IRQF_H_DRIVER_CRASH, NULL, NULL), "history: DRIVER_CRASH (SERVICE outstanding)");
        pid_t pd = start_drv("idle", SVC, NULL);
        CHECK(pd > 0 && wait_state("idle", 0u, 1000), "driver 'idle' ARMED (no interrupts)");
        st = stop(pd, SIGKILL, 2000);
        msleep(100);
        CHECK(tele(C, "idle", &t) && t.live == 0u && t.crashes == 0u,
              "idle driver killed: live 0, NOT a crash (crashes %u)", t.crashes);
        CHECK(has_hist("idle", IRQF_H_DISCONNECT, NULL, NULL) && !has_hist("idle", IRQF_H_DRIVER_CRASH, NULL, NULL),
              "history: DISCONNECT, not DRIVER_CRASH");
        pc = start_drv("crash", SVC, "-B", "rate=200", NULL);
        uint32_t det = 9u;
        CHECK(pc > 0 && wait_state("crash", 0u, 1000), "a new driver process takes over the dead registration");
        CHECK(tele(C, "crash", &t) && t.crashes == 1u && t.registrations == 2u && t.live == 1u,
              "crash count kept (%u), registrations %llu", t.crashes, (unsigned long long)t.registrations);
        CHECK(has_hist("crash", IRQF_H_REGISTERED, &det, NULL) && det == 1u, "history: REGISTERED (adopted)");
        CHECK(exited_ok(stop(pc, SIGTERM, 3000)), "driver 'crash' stopped cleanly");
    }

    /* ---------------------------------------------------------------- T10 */
    group("T10 multiple independent drivers [SYNTHETIC]");
    {
        pid_t p1 = start_drv("m1", SVC, "-B", "rate=200", NULL);
        pid_t p2 = start_drv("m2", SVC, "-B", "rate=200", "-b", "2000", NULL);
        pid_t p3 = start_drv("m3", SVC, "-B", "rate=300", NULL);
        CHECK(p1 > 0 && p2 > 0 && p3 > 0 && wait_state("m1", 0u, 1000) && wait_state("m2", 0u, 1000) &&
              wait_state("m3", 0u, 1000), "three drivers registered and ARMED");
        dcmd("m2", "storm on");
        CHECK(wait_state("m2", 2u, 2000), "storm on m2 -> m2 QUARANTINED");
        irqf_reg_tele_t a1, a3, b1, b3;
        tele(C, "m1", &a1);
        tele(C, "m3", &a3);
        msleep(500);
        tele(C, "m1", &b1);
        tele(C, "m3", &b3);
        CHECK(b1.state == 0u && b3.state == 0u, "m1 and m3 stay ARMED");
        CHECK(b1.events > a1.events + 50u && b3.events > a3.events + 50u,
              "m1/m3 keep being served during m2's quarantine (+%llu, +%llu events in 500 ms)",
              (unsigned long long)(b1.events - a1.events), (unsigned long long)(b3.events - a3.events));
        CHECK(b1.quarantines == 0u && b3.quarantines == 0u, "no strike on the healthy drivers");
        dcmd("m2", "storm off");
        CHECK(exited_ok(stop(p1, SIGTERM, 3000)) && exited_ok(stop(p2, SIGTERM, 3000)) && exited_ok(stop(p3, SIGTERM, 3000)),
              "all three stopped cleanly");
    }

    /* ---------------------------------------------------------------- T11 */
    group("T11 concurrent registrations [API]");
    {
        enum { NT = 16, NR = 8 };
        reg_job_t j[NT + NR];
        pthread_t th[NT + NR];
        pthread_barrier_t bar;
        pthread_barrier_init(&bar, NULL, NT);
        for (int i = 0; i < NT; i++) {
            memset(&j[i], 0, sizeof j[i]);
            j[i].bar = &bar;
            snprintf(j[i].name, sizeof j[i].name, "%sc%02d", PFX, i);
            pthread_create(&th[i], NULL, reg_thread, &j[i]);
        }
        int ok = 0;
        bool uniq = true;
        for (int i = 0; i < NT; i++) {
            pthread_join(th[i], NULL);
            ok += j[i].st == IRQF_OK;
            for (int k = 0; k < i; k++) {
                uniq = uniq && j[k].h != j[i].h;
            }
        }
        pthread_barrier_destroy(&bar);
        CHECK(ok == NT && uniq, "%d threads registered %d distinct names at once: %d ok, handles unique", NT, NT, ok);
        pthread_barrier_init(&bar, NULL, NR);
        for (int i = NT; i < NT + NR; i++) {
            memset(&j[i], 0, sizeof j[i]);
            j[i].bar = &bar;
            snprintf(j[i].name, sizeof j[i].name, "%srace", PFX);
            pthread_create(&th[i], NULL, reg_thread, &j[i]);
        }
        int won = 0, exist = 0;
        for (int i = NT; i < NT + NR; i++) {
            pthread_join(th[i], NULL);
            won += j[i].st == IRQF_OK;
            exist += j[i].st == IRQF_E_EXIST;
        }
        pthread_barrier_destroy(&bar);
        CHECK(won == 1 && exist == NR - 1, "%d threads race for ONE name: %d won, %d refused EXIST", NR, won, exist);
        int un = 0;
        for (int i = 0; i < NT + NR; i++) {
            if (j[i].st == IRQF_OK) {
                un += irqf_client_unregister(j[i].c, j[i].h) == IRQF_OK;
            }
            irqf_client_close(j[i].c);
        }
        CHECK(un == NT + 1, "all %d registrations unregistered by their owners", un);
    }

    /* ---------------------------------------------------------------- T12 */
    group("T12 service restart [SYNTHETIC][PROCESS]");
    {
        pid_t r1 = start_drv("r1", SVC, "-B", "rate=200", "-H", "200", NULL);
        pid_t r2 = start_drv("r2", SVC, "-S", "2", "-b", "100", NULL);
        CHECK(r1 > 0 && r2 > 0 && wait_state("r1", 0u, 1000) && wait_state("r2", 0u, 1000), "drivers r1 (heartbeat 200 ms) and r2 ARMED");
        dcmd("r2", "storm on");
        CHECK(wait_state("r2", 4u, 5000), "r2 stormed to LATCHED (max_strikes 2)");
        uint32_t old_h = handle_of("r1");
        unsigned long long inst0 = du("r1", "service_instance");
        irqf_client_close(C);
        C = NULL;
        int st = stop(svcd_pid, SIGTERM, 3000);
        CHECK(exited_ok(st), "irqf-svcd stopped (SIGTERM, exit 0)");
        CHECK(wait_ds("r1", "registered", "0", 2000) && wait_ds("r2", "registered", "0", 2000),
              "both drivers noticed the loss of the service");
        CHECK(ds("r1", "line_masked", "1") && ds("r1", "source_enabled", "0") && ds("r2", "line_masked", "1"),
              "fail-safe: each driver masked its own line and switched its source off");
        svcd_pid = start_svcd(SVC, NULL);
        CHECK(svcd_pid > 0, "irqf-svcd restarted with the same state directory");
        CHECK(irqf_client_open(&C, SVC) == IRQF_OK, "test client reconnected");
        CHECK(wait_ds("r1", "registered", "1", 3000) && wait_ds("r2", "registered", "1", 3000),
              "both drivers reconnected and registered again on their own");
        CHECK(du("r1", "reconnects") == 1u && du("r1", "service_instance") != inst0,
              "new service instance 0x%llx (was 0x%llx)", du("r1", "service_instance"), inst0);
        CHECK(wait_state("r1", 0u, 1000) && wait_du_ge("r1", "events_reported", du("r1", "events_reported") + 20u, 1000),
              "r1 ARMED again and its events are accounted by the new instance");
        CHECK(wait_state("r2", 4u, 500) && ds("r2", "line_masked", "1"),
              "r2 is still LATCHED after the restart (fault record) and its line stays masked");
        irqf_reg_tele_t ot;
        int e = irqf_client_tele(C, old_h, &ot);
        CHECK(e == IRQF_E_NOENT, "a handle of the previous instance is stale (%s)", irqf_strerror(e));
        dcmd("r2", "storm off");
        e = irqf_client_recover(C, handle_of("r2"));
        CHECK(e >= 0, "operator (root) recover of r2: %s", irqf_strerror(e < 0 ? e : IRQF_OK));
        CHECK(wait_state("r2", 0u, 3000) && wait_ds("r2", "line_masked", "0", 500),
              "r2 recovered to ARMED through the driver's own probe and unmask");
        CHECK(exited_ok(stop(r1, SIGTERM, 3000)) && exited_ok(stop(r2, SIGTERM, 3000)), "r1, r2 stopped cleanly");
    }

    /* ---------------------------------------------------------------- T13 */
    group("T13 invalid client requests [API]");
    {
        int coid = name_open(SVC, 0);
        CHECK(coid != -1, "raw connection to the service");
        uint16_t junk = 0x1234;
        errno = 0;
        CHECK(MsgSend(coid, &junk, sizeof junk, NULL, 0) == -1 && errno == EINVAL, "foreign message type -> EINVAL");
        irqf_msg_hdr_t m = { IRQF_MSG_TYPE, 999u, 0u, 0u, 0u, 0u };
        irqf_msg_rep_t r;
        CHECK(MsgSend(coid, &m, sizeof m, &r, sizeof r) == 0 && r.status == IRQF_E_INVAL, "unknown operation -> IRQF_E_INVAL");
        m.op = IRQF_OP_REGISTER;
        errno = 0;
        CHECK(MsgSend(coid, &m, sizeof m, &r, sizeof r) == -1 && errno == EINVAL, "truncated REGISTER -> EINVAL");
        CHECK(MsgSend(coid, &m, 2u, &r, sizeof r) == -1, "message shorter than the header -> refused");
        name_close(coid);
        irqf_reg_rep_t rep;
        irqf_reg_req_t q = req_dm("bad", FULL);
        q.api_version = 1u;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_VERSION, "API version 1 client -> IRQF_E_VERSION");
        q = req_dm("bad", FULL);
        snprintf(q.name, sizeof q.name, "bad name!");
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_INVAL, "invalid registration name -> INVAL");
        q.name[0] = '\0';
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_INVAL, "empty name -> INVAL");
        CHECK(irqf_client_event(C, 0xDEADBEu, NULL) == IRQF_E_NOENT, "event on an unknown handle -> NOENT");
        q = req_dm("proto", FULL);
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_OK, "test registers 'proto' itself");
        CHECK(irqf_client_service_done(C, rep.handle, 0u, 1000u, NULL) == IRQF_E_PROTO, "service_done without a SERVICE directive -> PROTO");
        CHECK(irqf_client_probe_done(C, rep.handle, 1, NULL) == IRQF_E_PROTO, "probe_done without a PROBE directive -> PROTO");
        CHECK(irqf_client_directive_failed(C, rep.handle, 0u, 0u, NULL) == IRQF_E_INVAL &&
              irqf_client_directive_failed(C, rep.handle, 1u << 10, 0u, NULL) == IRQF_E_INVAL,
              "directive_failed with no / unknown bits -> INVAL");
        CHECK(irqf_client_unregister(C, rep.handle) == IRQF_OK && irqf_client_unregister(C, rep.handle) == IRQF_E_NOENT,
              "double unregister -> NOENT");
        pid_t pv = start_drv("contract", SVC, NULL);
        CHECK(pv > 0 && wait_state("contract", 0u, 1000), "driver 'contract' ARMED");
        unsigned long long m0 = du("contract", "masks");
        dcmd("contract", "bogus-report 8");
        CHECK(wait_quarantines("contract", 1u, 3000), "8 consecutive protocol violations -> quarantined");
        tele(C, "contract", &t);
        CHECK(t.reason == 13u && t.proto_violations >= 8u, "reason %s, proto_violations %llu",
              irqf_reason_str(t.reason), (unsigned long long)t.proto_violations);
        CHECK(has_hist("contract", IRQF_H_CONTRACT, NULL, NULL) && m0 != ~0ull && wait_du_ge("contract", "masks", m0 + 1u, 3000),
              "history: CONTRACT; the driver executed the queued MASK");
        CHECK(exited_ok(stop(pv, SIGTERM, 3000)), "driver 'contract' stopped cleanly");
    }

    /* ---------------------------------------------------------------- T14 */
    group("T14 unauthorized control requests [API][PROCESS]");
    {
        char path[128];
        dpath("a", path, sizeof path);
        uint32_t ha = handle_of("a");
        pid_t p = fork();
        if (p == 0) {
            _exit(unpriv_child(ha, path));
        }
        int st;
        waitpid(p, &st, 0);
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 255;
        CHECK(code == 0, "uid %d: quarantine/recover/unregister/event/service_done/heartbeat/directive_failed on "
              "another driver's registration -> PERM; telemetry readable; driver commands EACCES (code %d)", UNPRIV_UID, code);
        CHECK(tele(C, "a", &t) && t.live == 1u && t.state == 0u, "victim registration untouched (live, ARMED)");
        CHECK(reg_as(61002, "ident") == 0, "uid 61002 registers 'ident' and dies without unregistering");
        CHECK(reg_as(61003, "ident") == 6, "uid 61003 may not take over the dead registration -> PERM");
        CHECK(reg_as(61002, "ident") == 0, "the same uid 61002 may (restart of its own driver)");
        CHECK(reg_as(0, "ident") == 0, "root may");
    }

    /* ---------------------------------------------------------------- T15 */
    group("T15 unsupported capability negotiation [API][SYNTHETIC]");
    {
        irqf_reg_rep_t rep;
        irqf_reg_req_t q = req_dm("cpu", FULL);
        q.want_scaps = IRQF_SCAP_CPU_BUDGET;
        q.cost_ns = 10000u;
        CHECK(irqf_client_register(C, &q, &rep) == IRQF_E_NOTSUP, "CPU budget not offered by this service -> NOTSUP");
        pid_t s2 = start_svcd(SVC2, "-N");
        CHECK(s2 > 0, "second service %s without asynchronous notification (-N)", SVC2);
        irqf_client_t *c2;
        CHECK(irqf_client_open(&c2, SVC2) == IRQF_OK, "connected to it");
        q = req_dm("nn", FULL | IRQF_DCAP_NOTIFY);
        q.want_scaps = IRQF_SCAP_NOTIFY;
        CHECK(irqf_client_register(c2, &q, &rep) == IRQF_E_NOTSUP, "asking for NOTIFY there -> NOTSUP");
        pid_t pn = start_drv("nonotify", SVC2, "-B", "rate=100", NULL);
        CHECK(pn > 0 && wait_ds("nonotify", "registered", "1", 1000) && ds("nonotify", "notify", "0"),
              "sample driver negotiated down: registered without notification (polls instead)");
        irqf_reg_tele_t tn;
        uint32_t hn;
        char full[64];
        dname("nonotify", full, sizeof full);
        msleep(500);
        CHECK(irqf_client_lookup(c2, full, &hn) == IRQF_OK && irqf_client_tele(c2, hn, &tn) == IRQF_OK &&
              tn.events > 20u && tn.state == 0u, "polling driver is governed: %llu events, ARMED", (unsigned long long)tn.events);
        dcmd("nonotify", "storm on");
        bool q2 = false;
        for (int k = 0; k < 200 && !q2; k++, msleep(10)) {
            q2 = irqf_client_tele(c2, hn, &tn) == IRQF_OK && tn.state == 2u;
        }
        CHECK(q2 && wait_ds("nonotify", "line_masked", "1", 500), "quarantine still enforced through polled directives");
        dcmd("nonotify", "storm off");
        CHECK(exited_ok(stop(pn, SIGTERM, 3000)), "driver stopped cleanly");
        irqf_client_close(c2);
        CHECK(exited_ok(stop(s2, SIGTERM, 3000)), "second service stopped cleanly");
    }

    /* ---------------------------------------------------------------- T17..T20 health */
    group("T17 heartbeat lease: driver hang detected [SYNTHETIC][PROCESS]");
    {
        pid_t ph = start_drv("hb", SVC, "-H", "100", "-B", "rate=100", "-b", "200", NULL);
        CHECK(ph > 0 && wait_state("hb", 0u, 1000), "driver 'hb' with a 100 ms lease ARMED");
        msleep(300);
        tele(C, "hb", &t);
        CHECK(t.hb_missed == 0u && t.heartbeats > 0u, "lease kept: %llu heartbeats, 0 missed", (unsigned long long)t.heartbeats);
        dcmd("hb", "hang");
        CHECK(wait_hist("hb", IRQF_H_HEARTBEAT_MISSED, 1000), "event thread hung: HEARTBEAT_MISSED detected");
        tele(C, "hb", &t);
        CHECK(t.state == 2u && t.reason == 9u && t.live == 1u,
              "QUARANTINED, reason %s, connection still open (a hang, not a crash)", irqf_reason_str(t.reason));
        dcmd("hb", "resume");
        CHECK(wait_hist("hb", IRQF_H_HEARTBEAT_RESUMED, 1000), "driver resumed: HEARTBEAT_RESUMED");
        CHECK(wait_state("hb", 0u, 3000), "queued directives executed, probe ok, ARMED again");
        print_hist("hb");
        CHECK(exited_ok(stop(ph, SIGTERM, 3000)), "driver 'hb' stopped cleanly");
    }

    group("T18 service timeout [SYNTHETIC]");
    {
        pid_t pt = start_drv("slow", SVC, "-T", "50", "-B", "rate=50", "-b", "200", NULL);
        CHECK(pt > 0 && wait_state("slow", 0u, 1000), "driver 'slow' with a 50 ms service timeout ARMED");
        dcmd("slow", "slow-service 300");
        CHECK(wait_hist("slow", IRQF_H_SVC_TIMEOUT, 1500), "SERVICE outstanding > 50 ms: SVC_TIMEOUT");
        tele(C, "slow", &t);
        CHECK(t.svc_timeouts >= 1u && (t.state == 2u || t.state == 4u) && t.reason == 8u,
              "quarantined, reason %s", irqf_reason_str(t.reason));
        dcmd("slow", "slow-service 0");
        CHECK(wait_hist("slow", IRQF_H_LATE_REPORT, 1000), "the late report is accounted (LATE_REPORT), not a protocol violation");
        tele(C, "slow", &t);
        CHECK(t.late_reports >= 1u && t.proto_violations == 0u, "late_reports %llu, proto_violations %llu",
              (unsigned long long)t.late_reports, (unsigned long long)t.proto_violations);
        CHECK(wait_state("slow", 0u, 3000), "recovered to ARMED");
        CHECK(exited_ok(stop(pt, SIGTERM, 3000)), "driver 'slow' stopped cleanly");
    }

    group("T19 directive failure reported -> fail-safe latch [SYNTHETIC]");
    {
        /* a) MASK cannot be carried out: an unmasked line must be masked when the
         *    driver itself reports a storm */
        pid_t pf = start_drv("fail", SVC, NULL);
        CHECK(pf > 0 && wait_state("fail", 0u, 1000), "driver 'fail' ARMED (line unmasked, idle)");
        unsigned long long m0 = du("fail", "masks");
        dcmd("fail", "fail-mask 1");
        dcmd("fail", "report-storm");
        CHECK(wait_state("fail", 4u, 2000), "the driver could not MASK its line: LATCHED (cannot contain)");
        uint32_t det = 0u;
        tele(C, "fail", &t);
        CHECK(t.reason == 12u && has_hist("fail", IRQF_H_DIRECTIVE_FAILED, &det, NULL) && (det & IRQF_D_MASK),
              "reason %s, history DIRECTIVE_FAILED bits 0x%x", irqf_reason_str(t.reason), det);
        CHECK(du("fail", "failures_reported") >= 1u && du("fail", "masks") == m0,
              "the driver reported the failure (%llu)", du("fail", "failures_reported"));
        CHECK(wait_ds("fail", "source_enabled", "0", 500), "SOURCE_OFF still carried out (best-effort containment)");
        CHECK(exited_ok(stop(pf, SIGTERM, 3000)), "driver 'fail' stopped cleanly");
        /* b) SOURCE_OFF cannot be carried out during a bucket-detected storm */
        pf = start_drv("fail2", SVC, NULL);
        CHECK(pf > 0 && wait_state("fail2", 0u, 1000), "driver 'fail2' ARMED");
        dcmd("fail2", "fail-source-off 1");
        dcmd("fail2", "storm on");
        CHECK(wait_state("fail2", 4u, 2000), "the driver could not switch its source off: LATCHED");
        det = 0u;
        tele(C, "fail2", &t);
        CHECK(t.reason == 12u && has_hist("fail2", IRQF_H_DIRECTIVE_FAILED, &det, NULL) && (det & IRQF_D_SOURCE_OFF),
              "reason %s, history DIRECTIVE_FAILED bits 0x%x", irqf_reason_str(t.reason), det);
        CHECK(ds("fail2", "line_masked", "1"), "its line stays masked (LATCHED: never re-enabled)");
        dcmd("fail2", "storm off");
        CHECK(exited_ok(stop(pf, SIGTERM, 3000)), "driver 'fail2' stopped cleanly");
    }

    group("T20 driver-reported storm vs device fault vs bucket storm [SYNTHETIC]");
    {
        pid_t ps = start_drv("rep", SVC, "-b", "100", NULL);
        CHECK(ps > 0 && wait_state("rep", 0u, 1000), "driver 'rep' ARMED");
        dcmd("rep", "report-storm");
        CHECK(wait_quarantines("rep", 1u, 3000), "driver-reported storm -> quarantined");
        tele(C, "rep", &t);
        CHECK(t.reason == 10u && has_hist("rep", IRQF_H_DRIVER_STORM, NULL, NULL),
              "reason %s (distinct from the bucket's defer-limit), history DRIVER_STORM", irqf_reason_str(t.reason));
        CHECK(wait_state("rep", 0u, 3000), "recovered");
        dcmd("rep", "device-fault");
        CHECK(wait_quarantines("rep", 2u, 3000), "driver-reported device fault -> quarantined (2nd quarantine)");
        tele(C, "rep", &t);
        CHECK(t.reason == 3u && has_hist("rep", IRQF_H_DEVICE_FAULT, NULL, NULL),
              "reason %s, history DEVICE_FAULT", irqf_reason_str(t.reason));
        CHECK(wait_state("rep", 0u, 3000), "recovered");
        print_hist("rep");
        CHECK(exited_ok(stop(ps, SIGTERM, 3000)), "driver 'rep' stopped cleanly");
    }

    /* ---------------------------------------------------------------- T21..T26 hardening */
    group("T21 OBSERVED mode: advisory only, nothing enforced [SYNTHETIC]");
    {
        pid_t po = start_drv("obs", SVC, "-m", "observed", "-B", "rate=200", "-b", "200", NULL);
        CHECK(po > 0 && wait_ds("obs", "registered", "1", 1000) && ds("obs", "mode", "OBSERVED"),
              "driver 'obs' registered in OBSERVED mode");
        unsigned long long m0 = du("obs", "masks"), so0 = du("obs", "source_offs");
        dcmd("obs", "storm on");
        CHECK(wait_du_ge("obs", "advisories", 1u, 2000), "storm: the service sent %llu advisory decision(s)",
              du("obs", "advisories"));
        unsigned long long e1 = du("obs", "events");
        msleep(300);
        unsigned long long e2 = du("obs", "events");
        tele(C, "obs", &t);
        CHECK(t.quarantines >= 1u && t.mode == IRQF_MODE_OBSERVED,
              "service accounted %llu advisory quarantine(s) (state %s, reason %s)",
              (unsigned long long)t.quarantines, irqf_state_str(t.state), irqf_reason_str(t.reason));
        CHECK(du("obs", "masks") == m0 && du("obs", "source_offs") == so0 && e2 > e1 + 10u,
              "nothing enforced: masks %llu, source_offs %llu unchanged; events still flowing (+%llu in 300 ms)",
              du("obs", "masks"), du("obs", "source_offs"), e2 - e1);
        CHECK(ds("obs", "line_masked", "0") || du("obs", "events") > e2,
              "the driver keeps servicing on its own authority (OBSERVED is not containment)");
        dcmd("obs", "storm off");
        CHECK(exited_ok(stop(po, SIGTERM, 3000)), "driver 'obs' stopped cleanly");
    }

    group("T22 driver crash with a PROBE directive outstanding [SYNTHETIC][PROCESS]");
    {
        pid_t pp = start_drv("pcrash", SVC, "-b", "300", NULL);
        CHECK(pp > 0 && wait_state("pcrash", 0u, 1000), "driver 'pcrash' (backoff 300 ms) ARMED");
        dcmd("pcrash", "storm on");
        CHECK(wait_state("pcrash", 2u, 2000), "storm -> QUARANTINED");
        dcmd("pcrash", "storm off");
        dcmd("pcrash", "crash-in-probe");
        int st = reap(pp, 4000);
        CHECK(st != -1 && WIFSIGNALED(st) && WTERMSIG(st) == SIGKILL,
              "after the backoff the PROBE directive arrived and the driver died inside its probe (SIGKILL)");
        msleep(100);
        CHECK(tele(C, "pcrash", &t) && t.live == 0u && t.crashes == 1u,
              "service: live %u, crashes %u (dying with PROBE outstanding is device evidence)", t.live, t.crashes);
        CHECK(has_hist("pcrash", IRQF_H_DRIVER_CRASH, NULL, NULL), "history: DRIVER_CRASH");
        CHECK(t.state != 0u, "not ARMED by the crash (state %s)", irqf_state_str(t.state));
        pp = start_drv("pcrash", SVC, "-b", "300", NULL);
        CHECK(pp > 0 && wait_state("pcrash", 0u, 5000), "a restarted driver adopts it and recovers through a real probe");
        CHECK(exited_ok(stop(pp, SIGTERM, 3000)), "driver 'pcrash' stopped cleanly");
    }

    group("T23 a second service instance is refused [PROCESS]");
    {
        irqf_svc_info_t i0, i1;
        CHECK(irqf_client_info(C, &i0) == IRQF_OK, "running instance 0x%x", i0.instance);
        char log[160], b[300];
        snprintf(log, sizeof log, "%s/svcd-dup.log", STATE);
        snprintf(b, sizeof b, "%s/irqf-svcd", BIN);
        char *argv[] = { b, "-s", STATE, "-n", SVC, NULL };
        pid_t pdup = spawn_v(log, argv);
        int st = reap(pdup, 3000);
        CHECK(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) != 0, "duplicate irqf-svcd on the same name exits %d",
              st != -1 && WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        CHECK(irqf_client_info(C, &i1) == IRQF_OK && i1.instance == i0.instance && tele(C, "a", &t) && t.live == 1u,
              "the running instance is unaffected (instance 0x%x, 'a' still live)", i1.instance);
    }

    group("T24 service killed (SIGKILL) while a driver is inside SERVICE [SYNTHETIC][PROCESS]");
    {
        pid_t pk = start_drv("svckill", SVC, "-B", "rate=50", NULL);
        CHECK(pk > 0 && wait_state("svckill", 0u, 1000), "driver 'svckill' ARMED");
        uint32_t h0 = handle_of("svckill");
        dcmd("svckill", "slow-service 400");
        msleep(150);                                   /* a SERVICE pass is now in progress */
        irqf_client_close(C);
        C = NULL;
        int st = stop(svcd_pid, SIGKILL, 2000);
        CHECK(st != -1 && WIFSIGNALED(st), "irqf-svcd killed abruptly (SIGKILL) during the driver's SERVICE pass");
        CHECK(wait_ds("svckill", "registered", "0", 2000) && wait_ds("svckill", "line_masked", "1", 500) &&
              ds("svckill", "source_enabled", "0"),
              "the driver detected the loss at its next call and went to its fail-safe state");
        CHECK(wait_ds("a", "registered", "0", 2000) && ds("a", "line_masked", "1"), "so did driver 'a'");
        dcmd("svckill", "slow-service 0");
        svcd_pid = start_svcd(SVC, NULL);
        CHECK(svcd_pid > 0 && irqf_client_open(&C, SVC) == IRQF_OK, "irqf-svcd restarted, test client reconnected");
        CHECK(wait_ds("svckill", "registered", "1", 3000) && wait_state("svckill", 0u, 2000) &&
              wait_ds("a", "registered", "1", 3000) && wait_state("a", 0u, 2000),
              "both drivers re-registered on their own and are ARMED");
        CHECK(handle_of("svckill") != h0, "handles of the killed instance are not reused (0x%x -> 0x%x)", h0,
              handle_of("svckill"));
        CHECK(exited_ok(stop(pk, SIGTERM, 3000)), "driver 'svckill' stopped cleanly");
    }

    group("T25 driver fail policy while IRQ-Fence is unavailable [SYNTHETIC][PROCESS]");
    {
        pid_t s3 = start_svcd(SVC2, NULL);
        CHECK(s3 > 0, "separate service %s for this group", SVC2);
        pid_t pu = start_drv("ug", SVC2, "-F", "ungoverned", "-L", "4", "-B", "rate=200", NULL);
        CHECK(pu > 0 && wait_ds("ug", "registered", "1", 1000) && ds("ug", "fail_policy", "ungoverned"),
              "driver 'ug' (policy ungoverned, local budget 4 per 10 ms) registered");
        CHECK(exited_ok(stop(s3, SIGTERM, 3000)), "service stopped");
        CHECK(wait_ds("ug", "registered", "0", 2000), "the driver noticed the loss");
        unsigned long long u0 = du("ug", "ug_serviced");
        msleep(1000);
        unsigned long long u1 = du("ug", "ug_serviced");
        CHECK(ds("ug", "source_enabled", "1") && u1 >= u0 + 150u,
              "normal device operation continues without the service: %llu events serviced in 1 s at 200 Hz", u1 - u0);
        uint64_t t0 = now_ms();
        dcmd("ug", "storm on");
        msleep(500);
        dcmd("ug", "storm off");
        uint64_t dt = now_ms() - t0;
        unsigned long long u2 = du("ug", "ug_serviced");
        unsigned long long lim = (dt / 10u + 2u) * 4u;
        CHECK(du("ug", "ug_throttled") > 0u && u2 - u1 <= lim,
              "storm without the service: local budget held (%llu services in %llu ms <= %llu, %llu throttled); "
              "NO quarantine exists without IRQ-Fence", u2 - u1, (unsigned long long)dt, lim, du("ug", "ug_throttled"));
        s3 = start_svcd(SVC2, NULL);
        CHECK(s3 > 0 && wait_ds("ug", "registered", "1", 3000), "service back: the driver handed the line over and registered again");
        irqf_client_t *c3 = NULL;
        uint32_t hu;
        char full[64];
        dname("ug", full, sizeof full);
        irqf_reg_tele_t tu;
        bool armed = false;
        if (irqf_client_open(&c3, SVC2) == IRQF_OK) {
            for (int k = 0; k < 100 && !armed; k++, msleep(10)) {
                armed = irqf_client_lookup(c3, full, &hu) == IRQF_OK && irqf_client_tele(c3, hu, &tu) == IRQF_OK &&
                        tu.state == 0u;
            }
        }
        CHECK(armed, "governed again: ARMED in the restarted service");
        CHECK(exited_ok(stop(pu, SIGTERM, 3000)), "driver 'ug' stopped cleanly");
        /* start-up without the service */
        CHECK(exited_ok(stop(s3, SIGTERM, 3000)), "service stopped again");
        pid_t ps0 = start_drv("safe0", SVC2, "-B", "rate=100", NULL);
        CHECK(ps0 == -1003, "policy safe (default): the driver refuses to start without the service (exit 3)");
        pid_t pu2 = start_drv("ug0", SVC2, "-F", "ungoverned", "-B", "rate=100", NULL);
        CHECK(pu2 > 0 && ds("ug0", "registered", "0") && wait_du_ge("ug0", "ug_serviced", 20u, 1000),
              "policy ungoverned: the driver starts and works without the service (%llu serviced)", du("ug0", "ug_serviced"));
        s3 = start_svcd(SVC2, NULL);
        CHECK(s3 > 0 && wait_ds("ug0", "registered", "1", 3000), "it registers when the service appears");
        CHECK(exited_ok(stop(pu2, SIGTERM, 3000)), "driver 'ug0' stopped cleanly");
        if (c3 != NULL) {
            irqf_client_close(c3);
        }
        CHECK(exited_ok(stop(s3, SIGTERM, 3000)), "service %s stopped cleanly", SVC2);
    }

    group("T26 registration table limit [API]");
    {
        irqf_reg_tele_t lst[IRQF_REG_MAX];
        uint32_t n0 = 0u;
        irqf_client_list(C, lst, IRQF_REG_MAX, &n0);
        uint32_t hs[IRQF_REG_MAX];
        uint32_t got = 0u;
        int e = IRQF_OK;
        for (uint32_t k = 0; k < IRQF_REG_MAX + 1u && e == IRQF_OK; k++) {
            char nm[32];
            snprintf(nm, sizeof nm, "lim%u", k);
            irqf_reg_req_t q = req_dm(nm, FULL);
            irqf_reg_rep_t rep;
            e = irqf_client_register(C, &q, &rep);
            if (e == IRQF_OK) {
                hs[got++] = rep.handle;
            }
        }
        CHECK(e == IRQF_E_NOSPC && n0 + got == IRQF_REG_MAX,
              "%u existing + %u new registrations fill the table (%u); the next one -> NOSPC (%s)", n0, got,
              IRQF_REG_MAX, irqf_strerror(e));
        CHECK(tele(C, "a", &t) && t.live == 1u && t.state == 0u, "existing drivers unaffected by the full table");
        uint32_t un = 0u;
        for (uint32_t k = 0; k < got; k++) {
            un += irqf_client_unregister(C, hs[k]) == IRQF_OK;
        }
        irqf_reg_req_t q = req_dm("limafter", FULL);
        irqf_reg_rep_t rep;
        CHECK(un == got && irqf_client_register(C, &q, &rep) == IRQF_OK && irqf_client_unregister(C, rep.handle) == IRQF_OK,
              "slots are freed by unregistration (%u) and can be used again", un);
    }

    /* ---------------------------------------------------------------- T16 */
    group("T16 clean shutdown [PROCESS]");
    {
        CHECK(exited_ok(stop(pa, SIGTERM, 3000)), "driver 'a' SIGTERM -> unregistered, exit 0");
        char full[64];
        dname("a", full, sizeof full);
        uint32_t h;
        CHECK(irqf_client_lookup(C, full, &h) == IRQF_E_NOENT, "no registration left for 'a'");
        irqf_reg_tele_t lst[IRQF_REG_MAX];
        uint32_t n = 0u, live = 0u;
        irqf_client_list(C, lst, IRQF_REG_MAX, &n);
        for (uint32_t i = 0; i < n; i++) {
            live += lst[i].live;
        }
        CHECK(live == 0u, "no LIVE registration remains (%u dead records of killed test drivers kept by design)", n);
        irqf_client_close(C);
        C = NULL;
        CHECK(exited_ok(stop(svcd_pid, SIGTERM, 3000)), "irqf-svcd SIGTERM -> exit 0");
        char p[128];
        snprintf(p, sizeof p, "/dev/name/local/%s", SVC);
        struct stat sb;
        CHECK(stat(p, &sb) == -1, "service name withdrawn (%s)", p);
        int left = 0;
        DIR *d = opendir("/dev/irqf-sample");
        if (d != NULL) {
            for (struct dirent *e; (e = readdir(d)) != NULL;) {
                left += strncmp(e->d_name, PFX, strlen(PFX)) == 0;
            }
            closedir(d);
        }
        CHECK(left == 0, "no driver path of this run left under /dev/irqf-sample");
        CHECK(nkids == 0, "every process this test started has been reaped (%d left)", nkids);
    }
    for (int i = 0; i < nkids; i++) {
        kill(kids[i], SIGKILL);
    }
    char cmd[300];
    snprintf(cmd, sizeof cmd, "cat %s/*.log > %s.logs 2>/dev/null; rm -rf %s", STATE, STATE, STATE);
    (void)system(cmd);
    printf("\nlogs of the service and the drivers: %s.logs\n", STATE);
    printf("\nirqf-test-rdi: %d/%d passed, %d failed\n", npass, npass + nfail, nfail);
    return nfail == 0 ? 0 : 1;
}
