/*
 * test_qnx_fw.c - QNX API integration tests of the framework (irqf-test-qnx).
 *
 * Runs the integration service (fw/qnx/irqf_svc_server.c) in a thread under a
 * private name and drives it through the real client library with mock
 * drivers (fw/qnx/irqf_mock_driver.c): QNX message passing, name_attach,
 * disconnect pulses, registered events, timers, ConnectClientInfo. Children
 * are spawned (posix_spawn of this binary) for ownership and crash tests.
 * Every interrupt here is SIMULATED (software device, synthetic line).
 * Run as root (name_attach needs PATHSPACE):  sudo -n ./irqf-test-qnx
 */
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../../core/irqf_fsm.h"
#include "../../fw/qnx/irqf_mock_driver.h"
#include "../../fw/qnx/irqf_qnx_compat.h"
#include "../../fw/qnx/irqf_qnx_line.h"
#include "../../fw/qnx/irqf_svc_server.h"

extern char **environ;

static int g_fail, g_pass;
#define CHECK(cond) do { if (cond) { g_pass++; } else { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); fflush(stdout); } } while (0)

static char g_svc_name[64], g_svc2_name[64], g_dir[128], g_dir2[128];
static irqf_svcd_t g_svc, g_svc2;
static const char *g_self;

static void *serve(void *arg)
{
    (void)irqf_svc_serve(arg);
    return NULL;
}

static irqf_mockdrv_opts_t opts(const char *name)
{
    irqf_mockdrv_opts_t o;
    memset(&o, 0, sizeof o);
    o.svc = g_svc_name;
    o.name = name;
    o.mode = IRQF_MODE_DRIVER_MANAGED;
    o.dcaps = IRQF_DCAP_KNOWN;
    o.duration_ms = 1000;
    o.storm_at_ms = -1;
    o.use_notify = true;
    o.prio = 15;
    return o;
}

static int spawn_wait(char *const argv[])
{
    pid_t pid;
    if (posix_spawn(&pid, g_self, NULL, NULL, argv, environ) != 0) {
        return -1;
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid) {
        return -1;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}

/* ---- child modes ---------------------------------------------------------- */
static int child_perm(const char *svc, const char *name)
{
    irqf_client_t *c;
    if (irqf_client_open(&c, svc) != IRQF_OK) return 10;
    uint32_t h;
    if (irqf_client_lookup(c, name, &h) != IRQF_OK) return 11;
    int rc = 0;
    if (irqf_client_event(c, h, NULL) != IRQF_E_PERM) rc |= 1;              /* not the owner */
    if (irqf_client_unregister(c, h) != IRQF_E_PERM) rc |= 2;
    if (irqf_client_poll(c, h) != IRQF_E_PERM) rc |= 4;
    irqf_reg_tele_t t;
    if (irqf_client_tele(c, h, &t) != IRQF_OK) rc |= 8;                     /* anyone may read */
    if (geteuid() == 0 && irqf_client_quarantine(c, h, 0) < 0) rc |= 16;    /* root = operator */
    irqf_client_close(c);
    return rc;
}

static int child_die(const char *svc, const char *name)
{
    irqf_mockdrv_opts_t o = opts(name);
    o.svc = svc;
    o.rate_hz = 200;
    o.die_at_service = 1;
    o.duration_ms = 2000;
    irqf_mockdrv_res_t r;
    (void)irqf_mockdrv_run(&o, &r);
    return r.status == IRQF_OK ? 0 : 20;    /* not reached if it died */
}

/* ---- tests ---------------------------------------------------------------- */
/* remove a test state directory: only its regular *.rec files, then the dir */
static void rm_state_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        if (n > 4u && strcmp(e->d_name + n - 4u, ".rec") == 0) {
            char p[256];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            (void)unlink(p);
        }
    }
    closedir(d);
    (void)rmdir(dir);
}

static void t_compat(void)
{
    irqf_qnx_caps_t c;
    irqf_qnx_caps_probe(&c);
    irqf_qnx_caps_print(&c, stdout);
    CHECK(c.compiled_version == 800u && c.verified);
    CHECK(c.runtime_matches);
    CHECK(c.caps & IRQF_QCAP_CHANNEL);
    CHECK(c.caps & IRQF_QCAP_TIMER);
    CHECK(c.caps & IRQF_QCAP_SHM);
    CHECK(c.caps & IRQF_QCAP_NAME_SVC);
    CHECK(c.caps & IRQF_QCAP_INTR_ATTACH);
    CHECK(c.ncpu >= 1 && c.tick_ns > 0u);
    char why[256];
    CHECK(irqf_qnx_require(&c, IRQF_QNEED_SYNTH, why, sizeof why));
    irqf_qnx_caps_t none;
    memset(&none, 0, sizeof none);
    CHECK(!irqf_qnx_require(&none, IRQF_QNEED_SERVICE, why, sizeof why) && strstr(why, "name service") != NULL);
    /* kernel line: invalid vectors are refused before or by the kernel */
    irqf_qnx_line_t l;
    errno = 0;
    CHECK(irqf_qnx_line_attach(&l, -1, 0, 10, 1) == -1 && errno == EINVAL);
    CHECK(irqf_qnx_line_ops.mask(&l) == -1);          /* nothing attached: refused */
}

static void t_unavailable(void)
{
    irqf_client_t *c = NULL;
    CHECK(irqf_client_open(&c, "irqf/does-not-exist") == IRQF_E_UNAVAIL);
}

static void t_negotiation(void)
{
    irqf_client_t *c;
    CHECK(irqf_client_open(&c, g_svc_name) == IRQF_OK);
    irqf_svc_info_t inf;
    CHECK(irqf_client_info(c, &inf) == IRQF_OK);
    CHECK(inf.api_version == IRQF_API_VERSION && inf.os_version == 800u && inf.reg_max == IRQF_REG_MAX);
    CHECK(inf.scaps & IRQF_SCAP_NOTIFY);
    CHECK(inf.scaps & IRQF_SCAP_CPU_BUDGET);
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, "neg");
    q.mode = IRQF_MODE_OWNED;
    q.dcaps = IRQF_DCAP_KNOWN;
    irqf_reg_rep_t rep;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_NOTSUP);              /* never takes over a line */
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = 0x400u;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_NOTSUP);              /* unknown capability */
    q.dcaps = IRQF_DCAP_SVC_REPORT;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_NOTSUP);              /* cannot contain */
    q.flags = IRQF_RF_ALLOW_DEGRADE;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && rep.mode == IRQF_MODE_OBSERVED);
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_EXIST);
    uint32_t h;
    CHECK(irqf_client_lookup(c, "neg", &h) == IRQF_OK);
    CHECK(irqf_client_unregister(c, h) == IRQF_OK);
    CHECK(irqf_client_event(c, h, NULL) == IRQF_E_NOENT);
    q.api_version = 7u;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_VERSION);
    irqf_client_close(c);
    /* a second service instance offering less: unsupported requests fail safely */
    CHECK(irqf_client_open(&c, g_svc2_name) == IRQF_OK);
    CHECK(irqf_client_info(c, &inf) == IRQF_OK && !(inf.scaps & IRQF_SCAP_NOTIFY) && !(inf.scaps & IRQF_SCAP_CPU_BUDGET));
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, "lean");
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = IRQF_DCAP_KNOWN;
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_E_NOTSUP);
    q.want_scaps = 0u;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && !(rep.scaps & IRQF_SCAP_NOTIFY));
    int chid = ChannelCreate(0);
    int ncoid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, ncoid, 10, _PULSE_CODE_MINAVAIL, 0);
    CHECK(irqf_client_notify(c, rep.handle, &ev) == IRQF_E_NOTSUP);
    ConnectDetach(ncoid);
    ChannelDestroy(chid);
    CHECK(irqf_client_unregister(c, rep.handle) == IRQF_OK);
    irqf_client_close(c);
}

static void t_normal_traffic(void)
{
    irqf_mockdrv_opts_t o = opts("normal");
    o.rate_hz = 200;
    o.duration_ms = 1500;
    irqf_mockdrv_res_t r;
    CHECK(irqf_mockdrv_run(&o, &r) == IRQF_OK && r.status == IRQF_OK);
    printf("  normal: events=%llu server=%llu services=%llu raised=%llu serviced=%llu svc_max_ns=%llu errors=%llu\n",
           (unsigned long long)r.events, (unsigned long long)r.tele.events, (unsigned long long)r.services,
           (unsigned long long)r.raised, (unsigned long long)r.serviced, (unsigned long long)r.tele.svc_ns_max,
           (unsigned long long)r.errors);
    CHECK(r.errors == 0u);
    CHECK(r.events > 250u);
    CHECK(r.tele.events == r.events);                   /* every event accounted */
    CHECK(r.tele.svc_reports == r.services);
    CHECK(r.tele.state == IRQF_ARMED && r.tele.quarantines == 0u && r.tele.proto_violations == 0u);
    CHECK(r.serviced == r.raised || r.raised - r.serviced <= 1u);
    CHECK(r.tele.svc_ns_max > 0u);
}

static void t_storm_latch(void)
{
    irqf_mockdrv_opts_t o = opts("storm");
    o.rate_hz = 100;
    o.storm_at_ms = 100;
    o.duration_ms = 3600;
    irqf_mockdrv_res_t r;
    CHECK(irqf_mockdrv_run(&o, &r) == IRQF_OK && r.status == IRQF_OK);
    printf("  storm: state=%s strikes=%u reason=%u events=%llu holds=%llu probes=%llu notifies=%llu errors=%llu\n",
           irqf_state_name((irqf_state_t)r.tele.state), r.tele.strikes, r.tele.reason,
           (unsigned long long)r.tele.events, (unsigned long long)r.tele.holds, (unsigned long long)r.probes,
           (unsigned long long)r.notifies, (unsigned long long)r.errors);
    CHECK(r.errors == 0u);
    CHECK(r.tele.state == IRQF_LATCHED && r.tele.strikes == 5u && r.tele.reason == IRQF_R_DEFER_LIMIT);
    CHECK(r.probes == 4u);
    CHECK(r.notifies >= 4u);                            /* asynchronous PROBE directives */
    CHECK(r.line_masked_at_end && !r.source_on_at_end); /* contained by the driver */
    CHECK(r.tele.proto_violations == 0u);
    char p[256];
    snprintf(p, sizeof p, "%s/storm.rec", g_dir);
    struct stat sb;
    CHECK(stat(p, &sb) == 0 && sb.st_size == 32);       /* persisted record (32-byte layout) */
}

static void t_storm_heal_and_poll(void)
{
    irqf_mockdrv_opts_t o = opts("heal");
    o.storm_at_ms = 50;
    o.heal_after = 1u;
    o.duration_ms = 800;
    o.use_notify = false;                               /* polling driver (10 ms): */
    o.hold_window_ns = 200000000ull;                    /* window >= k_defer x poll period (contract) */
    irqf_mockdrv_res_t r;
    CHECK(irqf_mockdrv_run(&o, &r) == IRQF_OK && r.status == IRQF_OK);
    printf("  heal: state=%s strikes=%u quarantines=%llu probes=%llu polls=%llu events=%llu masked=%d src_on=%d err=%d\n",
           irqf_state_name((irqf_state_t)r.tele.state), r.tele.strikes, (unsigned long long)r.tele.quarantines,
           (unsigned long long)r.probes, (unsigned long long)r.polls, (unsigned long long)r.events,
           (int)r.line_masked_at_end, (int)r.source_on_at_end, r.last_err);
    CHECK(r.errors == 0u);
    CHECK(r.tele.state == IRQF_ARMED && r.tele.strikes == 1u && r.probes == 1u);
    CHECK(r.notifies == 0u && r.polls >= 1u);
    CHECK(!r.line_masked_at_end && r.source_on_at_end);
}

static void t_observed(void)
{
    irqf_mockdrv_opts_t o = opts("observed");
    o.mode = IRQF_MODE_OBSERVED;
    o.dcaps = IRQF_DCAP_SVC_REPORT;
    o.storm_at_ms = 50;
    o.duration_ms = 400;
    irqf_mockdrv_res_t r;
    CHECK(irqf_mockdrv_run(&o, &r) == IRQF_OK && r.status == IRQF_OK);
    printf("  observed: events=%llu services=%llu unadmitted=%llu quarantines=%llu advisories=%llu state=%s\n",
           (unsigned long long)r.events, (unsigned long long)r.services, (unsigned long long)r.tele.unadmitted,
           (unsigned long long)r.tele.quarantines, (unsigned long long)r.advisories,
           irqf_state_name((irqf_state_t)r.tele.state));
    CHECK(r.rep.mode == IRQF_MODE_OBSERVED);
    CHECK(r.errors == 0u);
    CHECK(r.tele.events == r.events && r.tele.svc_reports == r.services);   /* accounting */
    CHECK(r.tele.unadmitted > 0u && r.tele.quarantines >= 1u);              /* storm detected */
    CHECK(r.advisories >= 1u);                                              /* advisory only */
    CHECK(!r.line_masked_at_end || r.source_on_at_end);                     /* nothing enforced */
}

static irqf_mockdrv_opts_t g_co[9];
static irqf_mockdrv_res_t g_cr[9];
static void *conc(void *arg)
{
    long i = (long)arg;
    (void)irqf_mockdrv_run(&g_co[i], &g_cr[i]);
    return NULL;
}

static void t_concurrency(void)
{
    irqf_client_t *shared;
    CHECK(irqf_client_open(&shared, g_svc_name) == IRQF_OK);
    static char names[9][16];
    pthread_t t[9];
    for (long i = 0; i < 9; i++) {
        snprintf(names[i], sizeof names[i], "conc%ld", i);
        g_co[i] = opts(names[i]);
        g_co[i].conn = i < 8 ? shared : NULL;           /* 8 share one connection, 1 has its own */
        g_co[i].rate_hz = 250;
        g_co[i].duration_ms = 2000;
        if (i == 8) {
            g_co[i].rate_hz = 0;
            g_co[i].storm_at_ms = 200;                  /* a storming neighbour */
        }
        pthread_create(&t[i], NULL, conc, (void *)i);
    }
    uint64_t total = 0;
    int ok = 0;
    for (long i = 0; i < 9; i++) {
        pthread_join(t[i], NULL);
        irqf_mockdrv_res_t *r = &g_cr[i];
        if (i < 8) {
            ok += r->status == IRQF_OK && r->errors == 0u && r->tele.events == r->events &&
                  r->tele.state == IRQF_ARMED && r->tele.proto_violations == 0u && r->events > 300u;
            total += r->events;
        }
    }
    printf("  concurrency: 8 drivers x 250 Hz + 1 storming: %d/8 clean, %llu events; storm neighbour %s strikes=%u\n",
           ok, (unsigned long long)total, irqf_state_name((irqf_state_t)g_cr[8].tele.state), g_cr[8].tele.strikes);
    CHECK(ok == 8);
    CHECK(g_cr[8].tele.quarantines >= 1u);
    CHECK(g_cr[8].errors == 0u);
    irqf_client_close(shared);
}

static void t_ownership_child(void)
{
    irqf_mockdrv_opts_t o = opts("owned-by-parent");
    o.duration_ms = 100;
    o.keep_registered = true;
    irqf_client_t *c;
    CHECK(irqf_client_open(&c, g_svc_name) == IRQF_OK);
    o.conn = c;                                          /* keep the connection: owner stays live */
    irqf_mockdrv_res_t r;
    CHECK(irqf_mockdrv_run(&o, &r) == IRQF_OK && r.status == IRQF_OK);
    char *argv[] = { (char *)g_self, "--child-perm", g_svc_name, "owned-by-parent", NULL };
    int rc = spawn_wait(argv);
    printf("  ownership child rc=%d (0 = all refusals/permissions as specified)\n", rc);
    CHECK(rc == 0);
    irqf_reg_tele_t t;
    uint32_t h;
    CHECK(irqf_client_lookup(c, "owned-by-parent", &h) == IRQF_OK);
    CHECK(irqf_client_tele(c, h, &t) == IRQF_OK && t.state == IRQF_QUARANTINED && t.reason == IRQF_R_OPERATOR);
    int d, all = 0, n = 0;                               /* operator directive queued for the owner */
    while ((d = irqf_client_poll(c, h)) > 0 && n < 16) { /* (behind any earlier sentinel entries) */
        all |= d;
        n++;
    }
    printf("  ownership: %d queued directive set(s), union 0x%x, last poll %d\n", n, (unsigned)all, d);
    CHECK(d == 0 && (all & IRQF_D_SOURCE_OFF) && (all & IRQF_D_MASK));
    CHECK(irqf_client_unregister(c, h) == IRQF_OK);
    irqf_client_close(c);
}

static void t_death_evidence(void)
{
    for (int k = 0; k < 3; k++) {
        char *argv[] = { (char *)g_self, "--child-die", g_svc_name, "dies", NULL };
        int rc = spawn_wait(argv);
        CHECK(rc == 3);                                  /* died in SERVICE */
        usleep(100000);                                  /* disconnect pulse processed */
    }
    irqf_client_t *c;
    CHECK(irqf_client_open(&c, g_svc_name) == IRQF_OK);
    uint32_t h;
    irqf_reg_tele_t t;
    CHECK(irqf_client_lookup(c, "dies", &h) == IRQF_OK);
    CHECK(irqf_client_tele(c, h, &t) == IRQF_OK);
    printf("  death evidence: crashes=%u state=%s reason=%u health=%u\n", t.crashes,
           irqf_state_name((irqf_state_t)t.state), t.reason, t.health);
    CHECK(t.crashes == 3u && t.state == IRQF_LATCHED && t.reason == IRQF_R_CRASHES && t.health == IRQF_HEALTH_DEAD);
    /* the restarted driver adopts the registration and starts LATCHED */
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, "dies");
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = IRQF_DCAP_KNOWN;
    irqf_reg_rep_t rep;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && rep.state == IRQF_LATCHED && rep.directives == 0u);
    /* owner recovery: PROBE, then a clean probe re-arms through PROBING */
    int d = irqf_client_recover(c, rep.handle);
    CHECK(d > 0 && (d & IRQF_D_PROBE));
    uint32_t pend;
    d = irqf_client_probe_done(c, rep.handle, 1, &pend);
    CHECK(d > 0 && (d & IRQF_D_SOURCE_ON) && (d & IRQF_D_UNMASK));
    CHECK(irqf_client_tele(c, rep.handle, &t) == IRQF_OK && t.state == IRQF_PROBING && t.crashes == 0u);
    CHECK(irqf_client_unregister(c, rep.handle) == IRQF_OK);
    irqf_client_close(c);
}

static void t_persistence(void)
{
    /* the LATCHED 'storm' record from t_storm_latch survives unregister */
    irqf_client_t *c;
    CHECK(irqf_client_open(&c, g_svc_name) == IRQF_OK);
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, "storm");
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = IRQF_DCAP_KNOWN;
    irqf_reg_rep_t rep;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && rep.state == IRQF_LATCHED && rep.reason == IRQF_R_DEFER_LIMIT);
    CHECK(irqf_client_unregister(c, rep.handle) == IRQF_OK);
    /* a corrupt record file fails safe */
    char p[256];
    snprintf(p, sizeof p, "%s/corrupt.rec", g_dir);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && write(fd, "garbage-garbage-garbage-garbage!", 32) == 32);
    close(fd);
    strcpy(q.name, "corrupt");
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && rep.state == IRQF_LATCHED &&
          rep.reason == IRQF_R_RECORD_CORRUPT && rep.directives == 0u);
    CHECK(irqf_client_unregister(c, rep.handle) == IRQF_OK);
    irqf_client_close(c);
}

static void t_cpu_budget(void)
{
    irqf_mockdrv_opts_t a = opts("budget-a"), b = opts("budget-b");
    a.want_scaps = b.want_scaps = IRQF_SCAP_CPU_BUDGET;
    a.cpu = b.cpu = 1u;
    a.cost_ns = b.cost_ns = 20000u;                      /* 8 % of a 250 us token period */
    a.duration_ms = 600;
    a.keep_registered = false;
    irqf_client_t *c;
    CHECK(irqf_client_open(&c, g_svc_name) == IRQF_OK);
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, "budget-a");
    q.mode = IRQF_MODE_DRIVER_MANAGED;
    q.dcaps = IRQF_DCAP_KNOWN;
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;
    q.cpu = 1u;
    q.cost_ns = 20000u;
    irqf_reg_rep_t rep;
    CHECK(irqf_client_register(c, &q, &rep) == IRQF_OK && (rep.scaps & IRQF_SCAP_CPU_BUDGET));
    irqf_mockdrv_res_t r;
    b.duration_ms = 100;
    CHECK(irqf_mockdrv_run(&b, &r) == IRQF_E_BUDGET);    /* 16 % > 10 % cap: refused, nothing started */
    CHECK(irqf_client_unregister(c, rep.handle) == IRQF_OK);
    CHECK(irqf_mockdrv_run(&b, &r) == IRQF_OK && r.status == IRQF_OK);
    irqf_client_close(c);
}

int main(int argc, char **argv)
{
    g_self = argv[0];
    if (argc == 4 && strcmp(argv[1], "--child-perm") == 0) return child_perm(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "--child-die") == 0) return child_die(argv[2], argv[3]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(g_svc_name, sizeof g_svc_name, "irqf/test.%d", (int)getpid());
    snprintf(g_svc2_name, sizeof g_svc2_name, "irqf/test2.%d", (int)getpid());
    snprintf(g_dir, sizeof g_dir, "/tmp/irqf_test_state.%d", (int)getpid());
    snprintf(g_dir2, sizeof g_dir2, "/tmp/irqf_test_state2.%d", (int)getpid());
    printf("# irqf-test-qnx: service %s, records %s (all interrupts SIMULATED)\n", g_svc_name, g_dir);

    t_compat();
    t_unavailable();
    irqf_svc_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.name = g_svc_name;
    cfg.state_dir = g_dir;
    cfg.scaps = IRQF_SCAP_KNOWN;
    cfg.ncpu = 4u;
    cfg.cap_ppm = 100000u;
    irqf_svc_cfg_t cfg2 = cfg;
    cfg2.name = g_svc2_name;
    cfg2.state_dir = g_dir2;
    cfg2.scaps = IRQF_SCAP_KNOWN & ~(uint32_t)(IRQF_SCAP_NOTIFY | IRQF_SCAP_CPU_BUDGET);
    if (irqf_svc_init(&g_svc, &cfg) != 0 || irqf_svc_init(&g_svc2, &cfg2) != 0) {
        printf("FAIL: cannot start the integration service (run as root)\n");
        return 1;
    }
    pthread_t st, st2;
    pthread_create(&st, NULL, serve, &g_svc);
    pthread_create(&st2, NULL, serve, &g_svc2);

    printf("## negotiation and unsupported capabilities\n");   t_negotiation();
    printf("## normal traffic (managed, notify)\n");            t_normal_traffic();
    printf("## synthetic storm -> quarantine -> LATCHED\n");    t_storm_latch();
    printf("## synthetic storm that heals (polling driver)\n"); t_storm_heal_and_poll();
    printf("## observed mode\n");                               t_observed();
    printf("## concurrency\n");                                 t_concurrency();
    printf("## ownership (child process)\n");                   t_ownership_child();
    printf("## driver death in SERVICE (child processes)\n");   t_death_evidence();
    printf("## persistence and fail-safe record\n");            t_persistence();
    printf("## per-CPU budget admission\n");                    t_cpu_budget();

    irqf_svc_stop(&g_svc);
    irqf_svc_stop(&g_svc2);
    pthread_join(st, NULL);
    pthread_join(st2, NULL);
    printf("# service: msgs=%llu notifies=%llu notify_failed=%llu disconnects=%llu\n",
           (unsigned long long)g_svc.msgs, (unsigned long long)g_svc.notifies_sent,
           (unsigned long long)g_svc.notify_failed, (unsigned long long)g_svc.disconnects);
    irqf_svc_fini(&g_svc);
    irqf_svc_fini(&g_svc2);
    rm_state_dir(g_dir);
    rm_state_dir(g_dir2);
    printf("qnx-integration: %d passed, %d failed (QNX 8.0 APIs; simulated interrupts)\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
