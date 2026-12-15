/*
 * test_framework.c - portable tests of the hardware-independent framework:
 * governor executor (core/irqf_gov.c), registry and driver-integration API
 * (core/irqf_registry.c), configuration (core/irqf_config.c), FSM extensions,
 * with the software mock device (adapters/mock) and in-memory mock drivers.
 *
 * ISO C11 only: no QNX, POSIX or hardware header. Every interrupt here is a
 * SIMULATED event on a fake clock; nothing in this file validates hardware.
 */
#include <stdio.h>
#include <string.h>

#include "../core/irqf_config.h"
#include "../core/irqf_gov.h"
#include "../core/irqf_registry.h"
#include "../include/irqf/irqf_names.h"
#include "../adapters/mock/irqf_mock_dev.h"

static int g_fail, g_pass;
#define CHECK(cond) do { if (cond) { g_pass++; } else { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define US(x) ((uint64_t)(x) * 1000ull)
#define MS(x) ((uint64_t)(x) * 1000000ull)

/* ======================================================================== */
/* Fake platform for the OWNED-line governor                                 */
/* ======================================================================== */
typedef struct {
    uint64_t now, deadline, next_sentinel;
    bool masked, detached;
    unsigned pending_irq;          /* simulated interrupt events not yet delivered */
    unsigned saves, mask_calls, unmask_calls;
    irqf_rec_t rec;                /* last persisted record */
    irqf_region_t region;
    uint8_t phase;
    irqf_mock_dev_t *dev;
} fake_t;

static fake_t F;

/* level-triggered line: an asserted, unmasked line delivers one event and is
 * masked by the 'kernel' (InterruptAttachEvent semantics) */
static void fl_deliver(fake_t *f)
{
    if (!f->masked && !f->detached && f->dev != NULL && irqf_mock_asserted(f->dev)) {
        f->masked = true;
        f->pending_irq++;
    }
}
static void fl_assert_cb(void *ctx) { fl_deliver(ctx); }
static int  fl_mask(void *ctx)   { fake_t *f = ctx; f->masked = true; f->mask_calls++; return 0; }
static int  fl_unmask(void *ctx) { fake_t *f = ctx; f->masked = false; f->unmask_calls++; fl_deliver(f); return 0; }
static void fl_detach(void *ctx) { fake_t *f = ctx; f->detached = true; }
static const irqf_line_ops_t fake_line = { fl_mask, fl_unmask, fl_detach };

static uint64_t fe_now(void *ctx) { return ((fake_t *)ctx)->now; }
static void fe_arm(void *ctx, uint64_t d) { ((fake_t *)ctx)->deadline = d; }
static void fe_disarm(void *ctx) { ((fake_t *)ctx)->deadline = 0u; }
static void fe_save(void *ctx, const irqf_fsm_t *f)
{
    fake_t *x = ctx;
    irqf_rec_save(&x->region, f->state == IRQF_LATCHED, (uint8_t)f->last_reason,
                  (uint16_t)f->strikes, (uint16_t)f->crashes, x->now);
    (void)irqf_rec_load(&x->region, &x->rec);
    x->saves++;
}
static void fe_phase(void *ctx, uint8_t p) { ((fake_t *)ctx)->phase = p; }
static const irqf_env_ops_t fake_env = { fe_now, fe_arm, fe_disarm, fe_save, fe_phase };

static void fake_reset(irqf_mock_dev_t *d)
{
    memset(&F, 0, sizeof F);
    F.now = MS(1);
    F.masked = true;            /* attached masked (G4) */
    F.next_sentinel = F.now + MS(50);
    F.dev = d;
    irqf_mock_init(d, fl_assert_cb, &F);
}

/* Run the simulated system until t_end: events every 20 us of handler time,
 * otherwise jump to the next timer or sentinel. */
static void sim_run(irqf_gov_t *g, uint64_t t_end)
{
    for (int guard = 0; guard < 2000000; guard++) {
        if (F.pending_irq > 0u && !F.detached) {
            F.pending_irq--;
            irqf_gov_event(g, IRQF_GEV_IRQ, IRQF_R_NONE, false);
            F.now += US(20);
            continue;
        }
        uint64_t next = F.next_sentinel;
        bool timer = false;
        if (F.deadline != 0u && F.deadline <= next) {
            next = F.deadline;
            timer = true;
        }
        if (next > t_end || F.detached) {
            if (F.now < t_end) {
                F.now = t_end;
            }
            return;
        }
        if (next > F.now) {
            F.now = next;
        }
        if (timer) {
            F.deadline = 0u;
            irqf_gov_event(g, IRQF_GEV_TIMER, IRQF_R_NONE, false);
        } else {
            F.next_sentinel = F.now + MS(50);
            irqf_gov_event(g, IRQF_GEV_SENTINEL, IRQF_R_NONE, false);
        }
    }
}

static void test_gov_refuses_missing_ops(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    irqf_dev_ops_t partial = irqf_mock_dev_ops;
    partial.probe = NULL;                         /* a device that cannot probe */
    CHECK(!irqf_gov_start(&g, &cfg, &fake_line, &F, &partial, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    irqf_line_ops_t noline = fake_line;
    noline.unmask = NULL;
    CHECK(!irqf_gov_start(&g, &cfg, &noline, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    irqf_env_ops_t noenv = fake_env;
    noenv.save = NULL;
    CHECK(!irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &noenv, &F, 0, 0, false, IRQF_R_NONE));
    noenv = fake_env;
    noenv.phase = NULL;                           /* phase is optional */
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &noenv, &F, 0, 0, false, IRQF_R_NONE));
    cfg.tau_ns = 0u;
    CHECK(!irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
}

static void test_gov_normal_traffic(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    CHECK(g.fsm.state == IRQF_ARMED);
    CHECK(!F.masked && atomic_load(&d.source_on));          /* start: SOURCE_ON + UNMASK */
    for (int i = 0; i < 200; i++) {                         /* one cause every 5 ms for 1 s */
        irqf_mock_raise(&d);
        sim_run(&g, F.now + MS(5));
    }
    CHECK(g.fsm.state == IRQF_ARMED);
    CHECK(atomic_load(&d.serviced) == 200u);
    CHECK(g.fsm.ctr.irqs == 200u);
    CHECK(g.fsm.ctr.quarantines == 0u);
    CHECK(g.fsm.ctr.u1_violations == 0u);
    CHECK(g.fsm.ctr.sentinel_passes > 0u);                  /* I5 sentinel ran */
    CHECK(g.svc_n >= 200u);
    CHECK(F.phase == IRQF_PH_IDLE);
    irqf_gov_event(&g, IRQF_GEV_STOP, IRQF_R_NONE, false);
    CHECK(F.detached && !atomic_load(&d.source_on));
    CHECK(g.detached);
}

static void test_gov_storm_latches(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    irqf_mock_storm(&d, true);                              /* SYNTHETIC stuck source, never heals */
    sim_run(&g, F.now + MS(20));
    CHECK(g.fsm.state == IRQF_QUARANTINED);
    CHECK(g.fsm.strikes == 1u && g.fsm.last_reason == IRQF_R_DEFER_LIMIT);
    CHECK(F.masked && !atomic_load(&d.source_on));          /* contained */
    CHECK(g.contain_n == 1u && g.contain_last_ns < MS(20));
    /* bound (T1): passes in the episode <= B + window/tau + 1 */
    CHECK(g.fsm.ctr.passes <= cfg.burst + MS(20) / cfg.tau_ns + 1u);
    sim_run(&g, F.now + MS(10000));                         /* backoffs 100..1600 ms */
    CHECK(g.fsm.state == IRQF_LATCHED);
    CHECK(g.fsm.strikes == cfg.max_strikes);
    CHECK(F.rec.latched == 1u && F.rec.strikes == cfg.max_strikes);
    CHECK(F.masked && !atomic_load(&d.source_on));
    CHECK(g.probe_n == cfg.max_strikes - 1u);
    CHECK(g.fsm.ctr.u1_violations == 0u);
    uint64_t irqs = g.fsm.ctr.irqs;
    sim_run(&g, F.now + MS(1000));
    CHECK(g.fsm.ctr.irqs == irqs);                          /* latched: no more events */
    /* operator RESET with the fault still present: probe ok, trial, re-latch path */
    irqf_mock_storm(&d, false);
    atomic_store(&d.pending, 0u);
    irqf_gov_event(&g, IRQF_GEV_RESET, IRQF_R_NONE, false);
    CHECK(g.fsm.state == IRQF_PROBING);
    CHECK(F.rec.latched == 0u);                             /* LATCH_CLR persisted */
    sim_run(&g, F.now + MS(200));
    CHECK(g.fsm.state == IRQF_ARMED);
}

/* Containment latency is measured from the first REFUSED interrupt of the
 * episode: 1 s of admitted traffic before the storm must not be counted. */
static void test_gov_contain_latency_episode(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    for (int i = 0; i < 200; i++) {                         /* 1 s of normal traffic */
        irqf_mock_raise(&d);
        sim_run(&g, F.now + MS(5));
    }
    CHECK(g.fsm.state == IRQF_ARMED && g.episode_ns == 0u); /* no refusal: no episode */
    irqf_mock_storm(&d, true);
    sim_run(&g, F.now + MS(20));
    CHECK(g.fsm.state == IRQF_QUARANTINED);
    CHECK(g.contain_n == 1u && g.contain_last_ns > 0u && g.contain_last_ns < MS(20));
    CHECK(g.episode_ns == 0u);                              /* closed at containment */
}

static void test_gov_storm_heals(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    d.heal_after = 1u;                                      /* the first device reset fixes it */
    irqf_mock_storm(&d, true);
    sim_run(&g, F.now + MS(1000));
    CHECK(g.fsm.state == IRQF_ARMED);
    CHECK(g.fsm.strikes == 1u);
    CHECK(g.probe_n == 1u && g.probe_fail == 0u);
    for (int i = 0; i < 10; i++) {
        irqf_mock_raise(&d);
        sim_run(&g, F.now + MS(5));
    }
    CHECK(g.fsm.state == IRQF_ARMED);
    CHECK(atomic_load(&d.pending) == 0u);
}

static void test_gov_probe_fail_and_fault(void)
{
    irqf_mock_dev_t d;
    fake_reset(&d);
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    atomic_store(&d.probe_fails, true);
    irqf_gov_event(&g, IRQF_GEV_FAULT, IRQF_R_HAL_ERROR, false);   /* external fault */
    CHECK(g.fsm.state == IRQF_QUARANTINED && g.fsm.last_reason == IRQF_R_HAL_ERROR);
    CHECK(F.masked && !atomic_load(&d.source_on));
    sim_run(&g, F.now + MS(10000));
    CHECK(g.fsm.state == IRQF_LATCHED);                      /* each failed probe is a strike */
    CHECK(g.fsm.last_reason == IRQF_R_PROBE_FAILED);
    CHECK(g.probe_fail == cfg.max_strikes - 1u);
    atomic_store(&d.probe_fails, false);
    irqf_gov_event(&g, IRQF_GEV_RECOVER, IRQF_R_NONE, false);
    CHECK(g.fsm.state == IRQF_PROBING);
    /* start latched from a persisted record */
    irqf_gov_t g2;
    fake_reset(&d);
    CHECK(irqf_gov_start(&g2, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 5, 0, true, IRQF_R_DEFER_LIMIT));
    CHECK(g2.fsm.state == IRQF_LATCHED && g2.fsm.last_reason == IRQF_R_DEFER_LIMIT);
    CHECK(F.masked && !atomic_load(&d.source_on));
    /* latch request in ARMED */
    irqf_gov_t g3;
    fake_reset(&d);
    CHECK(irqf_gov_start(&g3, &cfg, &fake_line, &F, &irqf_mock_dev_ops, &d, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    irqf_gov_event(&g3, IRQF_GEV_FAULT, IRQF_R_OPERATOR, true);
    CHECK(g3.fsm.state == IRQF_LATCHED && g3.fsm.last_reason == IRQF_R_OPERATOR);
    CHECK(F.rec.latched == 1u);
}

/* A second, unrelated device implemented in the test: integrating it needs no
 * change to the core (acceptance criterion 11). */
typedef struct { int on; unsigned work, passes, probes; } counter_dev_t;
static void cd_off(void *c) { ((counter_dev_t *)c)->on = 0; }
static void cd_on(void *c) { ((counter_dev_t *)c)->on = 1; }
static bool cd_probe(void *c) { ((counter_dev_t *)c)->probes++; return true; }
static irqf_svc_t cd_service(void *c)
{
    counter_dev_t *d = c;
    d->passes++;
    if (d->work == 0u) {
        return IRQF_SVC_IDLE;
    }
    d->work--;
    return IRQF_SVC_PRODUCTIVE;
}
static const irqf_dev_ops_t counter_ops = { "counter", cd_off, cd_on, cd_probe, cd_service };

static void test_gov_new_device_module(void)
{
    irqf_mock_dev_t unused;
    fake_reset(&unused);
    F.dev = NULL;
    counter_dev_t cd = {0, 3u, 0u, 0u};
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_gov_t g;
    CHECK(irqf_gov_start(&g, &cfg, &fake_line, &F, &counter_ops, &cd, &fake_env, &F, 0, 0, false, IRQF_R_NONE));
    CHECK(cd.on == 1);
    for (int i = 0; i < 3; i++) {
        F.masked = true;                                    /* the 'kernel' delivered an event */
        irqf_gov_event(&g, IRQF_GEV_IRQ, IRQF_R_NONE, false);
        F.now += MS(1);
    }
    CHECK(cd.work == 0u && cd.passes == 3u);
    CHECK(!F.masked);
    /* stuck: 16 unproductive passes -> quarantine (IRQF_R_STUCK) */
    for (int i = 0; i < 16; i++) {
        F.masked = true;
        irqf_gov_event(&g, IRQF_GEV_IRQ, IRQF_R_NONE, false);
        F.now += MS(1);
    }
    CHECK(g.fsm.state == IRQF_QUARANTINED && g.fsm.last_reason == IRQF_R_STUCK);
    CHECK(cd.on == 0);
}

/* ======================================================================== */
/* Registry: driver integration API with in-memory mock drivers              */
/* ======================================================================== */
typedef struct {
    irqf_rec_t rec[8];
    char name[8][IRQF_NAME_MAX];
    int  st[8];                    /* 0 absent, 1 ok, -1 corrupt */
    unsigned n, saves, notifies;
    uint32_t last_notified;
} mem_store_t;

static mem_store_t S;

static int ms_find(const char *name)
{
    for (unsigned i = 0; i < S.n; i++) {
        if (strcmp(S.name[i], name) == 0) {
            return (int)i;
        }
    }
    return -1;
}
static irqf_store_st_t ms_load(void *ctx, const char *name, irqf_rec_t *out)
{
    (void)ctx;
    int i = ms_find(name);
    if (i < 0 || S.st[i] == 0) {
        return IRQF_STORE_ABSENT;
    }
    if (S.st[i] < 0) {
        return IRQF_STORE_CORRUPT;
    }
    *out = S.rec[i];
    return IRQF_STORE_OK;
}
static bool ms_save(void *ctx, const char *name, const irqf_rec_t *r)
{
    (void)ctx;
    int i = ms_find(name);
    if (i < 0) {
        if (S.n == 8u) {
            return false;
        }
        i = (int)S.n++;
        strcpy(S.name[i], name);
    }
    S.rec[i] = *r;
    S.st[i] = 1;
    S.saves++;
    return true;
}
static void ms_notify(void *ctx, uint32_t h) { (void)ctx; S.notifies++; S.last_notified = h; }

static irqf_registry_t R;
static uint64_t T;

static void reg_reset(uint32_t scaps, uint32_t ncpu, uint32_t cap_ppm)
{
    memset(&S, 0, sizeof S);
    irqf_reg_env_t env = { ms_load, ms_save, ms_notify, NULL, NULL };
    T = MS(1);
    irqf_reg_init(&R, scaps, &env, ncpu, cap_ppm, T);
}

static irqf_reg_req_t req_of(const char *name, uint32_t mode, uint32_t dcaps)
{
    irqf_reg_req_t q;
    memset(&q, 0, sizeof q);
    q.api_version = IRQF_API_VERSION;
    strcpy(q.name, name);
    q.mode = mode;
    q.dcaps = dcaps;
    return q;
}

#define FULL_DCAPS (IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_PROBE | \
                    IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION | IRQF_DCAP_NOTIFY)
#define ALL_SCAPS  IRQF_SCAP_KNOWN

/* A mock driver: owns a mock device and a fake line, executes directives. */
typedef struct {
    uint64_t caller;
    uint32_t h;
    irqf_mock_dev_t dev;
    bool masked;
    unsigned events_sent, services, probes, follow_ups;
    int last_err;
} mock_drv_t;

static void md_exec(mock_drv_t *m, int d)
{
    for (int depth = 0; d > 0 && depth < 8; depth++) {
        int next = 0;
        if (d & IRQF_D_MASK)       m->masked = true;
        if (d & IRQF_D_SOURCE_OFF) irqf_mock_dev_ops.source_off(&m->dev);
        if (d & IRQF_D_PROBE) {
            bool ok = irqf_mock_dev_ops.probe(&m->dev);
            m->probes++;
            next = irqf_reg_probe_done(&R, m->caller, m->h, T, ok);
        }
        if (d & IRQF_D_SERVICE) {
            irqf_svc_t r = irqf_mock_dev_ops.service(&m->dev);
            m->services++;
            next = irqf_reg_service_done(&R, m->caller, m->h, T + US(5), (uint32_t)r, US(5));
        }
        if (d & IRQF_D_SOURCE_ON)  irqf_mock_dev_ops.source_on(&m->dev);
        if (d & IRQF_D_UNMASK)     m->masked = false;
        if (next < 0) {
            m->last_err = next;
            return;
        }
        if (next > 0) {
            m->follow_ups++;
        }
        d = next;
    }
}

/* one simulated interrupt event if the line is asserted and unmasked */
static bool md_irq(mock_drv_t *m)
{
    if (m->masked || !irqf_mock_asserted(&m->dev)) {
        return false;
    }
    m->masked = true;                                     /* delivered masked */
    m->events_sent++;
    int d = irqf_reg_event(&R, m->caller, m->h, T);
    if (d < 0) {
        m->last_err = d;
        return false;
    }
    md_exec(m, d);
    return true;
}

static void md_drain(mock_drv_t *m)
{
    int d;
    while ((d = irqf_reg_poll(&R, m->caller, m->h)) > 0) {
        md_exec(m, d);
    }
}

/* run the registry + driver until t_end */
static void reg_run(mock_drv_t *m, uint64_t t_end)
{
    for (int guard = 0; guard < 2000000 && T < t_end; guard++) {
        if (md_irq(m)) {
            T += US(20);
            continue;
        }
        uint64_t nd = irqf_reg_next_deadline(&R);
        T = nd > T ? (nd < t_end ? nd : t_end) : T + US(10);
        irqf_reg_tick(&R, T);
        md_drain(m);
    }
}

static int md_register(mock_drv_t *m, uint64_t caller, const irqf_reg_req_t *q, irqf_reg_rep_t *rep)
{
    memset(m, 0, sizeof *m);
    m->caller = caller;
    m->masked = true;
    irqf_mock_init(&m->dev, NULL, NULL);
    int e = irqf_reg_register(&R, caller, q, T, rep);
    if (e == IRQF_OK) {
        m->h = rep->handle;
        md_exec(m, (int)rep->directives);
    }
    return e;
}

static void test_reg_negotiation(void)
{
    reg_reset(ALL_SCAPS & ~(uint32_t)IRQF_SCAP_CPU_BUDGET, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("drv0", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
    CHECK(rep.mode == IRQF_MODE_DRIVER_MANAGED);
    CHECK(rep.directives == (IRQF_D_SOURCE_ON | IRQF_D_UNMASK));
    CHECK((rep.scaps & IRQF_SCAP_QUARANTINE) && (rep.scaps & IRQF_SCAP_NOTIFY));
    CHECK(!(rep.scaps & IRQF_SCAP_CPU_BUDGET));
    CHECK(rep.state == IRQF_ARMED);

    q = req_of("x1", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS | (1u << 20));   /* unknown cap */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOTSUP && rep.status == IRQF_E_NOTSUP);
    q = req_of("x2", IRQF_MODE_OWNED, FULL_DCAPS);                          /* never take over */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOTSUP);
    q = req_of("x3", IRQF_MODE_DRIVER_MANAGED, IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION); /* cannot contain */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOTSUP);
    q.flags = IRQF_RF_ALLOW_DEGRADE;                                         /* ... unless degrade allowed */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK && rep.mode == IRQF_MODE_OBSERVED);
    CHECK(!(rep.scaps & IRQF_SCAP_QUARANTINE) && rep.directives == 0u);
    q = req_of("x4", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;                                     /* not offered */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOTSUP);
    q = req_of("x5", IRQF_MODE_OBSERVED, IRQF_DCAP_SVC_REPORT);
    q.want_scaps = IRQF_SCAP_QUARANTINE;                                     /* observed cannot enforce */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOTSUP);
    q = req_of("bad name", IRQF_MODE_OBSERVED, 0u);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);
    q = req_of("", IRQF_MODE_OBSERVED, 0u);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);
    q = req_of("x6", 9u, 0u);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);
    q = req_of("x7", IRQF_MODE_OBSERVED, 0u);
    q.api_version = 99u;
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_VERSION);
    q = req_of("x8", IRQF_MODE_OBSERVED, 0u);
    q.flags = 0x80u;
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);
    q = req_of("x9", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.backoff_min_ns = MS(10);
    q.backoff_max_ns = MS(5);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);
    q = req_of("drv0", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);               /* live name */
    CHECK(irqf_reg_register(&R, 2, &q, T, &rep) == IRQF_E_EXIST);
    /* a service built without NOTIFY does not grant it */
    irqf_registry_t r2;
    irqf_reg_env_t env = { ms_load, ms_save, NULL, NULL, NULL };
    irqf_reg_init(&r2, ALL_SCAPS, &env, 0, 0, T);
    CHECK(!(r2.scaps & IRQF_SCAP_NOTIFY) && !(r2.scaps & IRQF_SCAP_CPU_BUDGET));
    irqf_svc_info_t info;
    irqf_reg_info(&R, &info);
    CHECK(info.api_version == IRQF_API_VERSION && info.reg_used == 2u && info.reg_max == IRQF_REG_MAX);
}

static void test_reg_ownership_and_lifecycle(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("drvA", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 10, &q, T, &rep) == IRQF_OK);
    uint32_t h = rep.handle;
    CHECK(irqf_reg_event(&R, 11, h, T) == IRQF_E_PERM);       /* not the owner */
    CHECK(irqf_reg_unregister(&R, 11, h) == IRQF_E_PERM);
    CHECK(irqf_reg_poll(&R, 11, h) == IRQF_E_PERM);
    CHECK(irqf_reg_event(&R, 10, h ^ 0x100u, T) == IRQF_E_NOENT);  /* wrong generation */
    CHECK(irqf_reg_event(&R, 10, 200u, T) == IRQF_E_NOENT);
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && strcmp(t.name, "drvA") == 0);
    uint32_t h2;
    CHECK(irqf_reg_lookup(&R, "drvA", &h2) == IRQF_OK && h2 == h);
    CHECK(irqf_reg_lookup(&R, "nope", &h2) == IRQF_E_NOENT);
    CHECK(irqf_reg_unregister(&R, 10, h) == IRQF_OK);
    CHECK(irqf_reg_event(&R, 10, h, T) == IRQF_E_NOENT);       /* stale after unregister */
    CHECK(irqf_reg_register(&R, 10, &q, T, &rep) == IRQF_OK && rep.handle != h);
    /* table full */
    reg_reset(ALL_SCAPS, 0, 0);
    char nm[IRQF_NAME_MAX];
    int ok = 0;
    for (unsigned i = 0; i < IRQF_REG_MAX; i++) {
        snprintf(nm, sizeof nm, "d%u", i);
        q = req_of(nm, IRQF_MODE_OBSERVED, IRQF_DCAP_SVC_REPORT);
        ok += irqf_reg_register(&R, 100 + i, &q, T, &rep) == IRQF_OK;
    }
    CHECK(ok == (int)IRQF_REG_MAX);
    q = req_of("one-more", IRQF_MODE_OBSERVED, 0u);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_NOSPC);
    irqf_reg_owner_gone(&R, 100, T);                            /* a dead slot may be evicted */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
}

static void test_reg_accounting(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("acct", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.cost_ns = US(4);
    mock_drv_t m;
    CHECK(md_register(&m, 7, &q, &rep) == IRQF_OK);
    CHECK(!m.masked && atomic_load(&m.dev.source_on));
    for (int i = 0; i < 100; i++) {
        irqf_mock_raise(&m.dev);
        reg_run(&m, T + MS(2));
    }
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK);
    CHECK(t.events == 100u && t.passes >= 100u && t.svc_reports == t.passes);
    CHECK(t.svc_ns_total == t.svc_reports * US(5) && t.svc_ns_max == US(5));
    CHECK(t.over_cost == t.svc_reports);                     /* 5 us > declared 4 us */
    CHECK(t.state == IRQF_ARMED && t.quarantines == 0u && t.proto_violations == 0u);
    CHECK(m.last_err == 0);
    CHECK(atomic_load(&m.dev.serviced) == 100u);
    /* reports without a matching directive are protocol violations */
    CHECK(irqf_reg_service_done(&R, 7, m.h, T, IRQF_SVC_RES_PRODUCTIVE, 10u) == IRQF_E_PROTO);
    CHECK(irqf_reg_probe_done(&R, 7, m.h, T, true) == IRQF_E_PROTO);
    CHECK(irqf_reg_service_done(&R, 7, m.h, T, 9u, 10u) == IRQF_E_INVAL);
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.proto_violations == 2u);
    /* health */
    CHECK(irqf_reg_health(&R, 7, m.h, T, IRQF_HEALTH_DEGRADED, 42u) == 0);
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.health == IRQF_HEALTH_DEGRADED && t.health_code == 42u);
    CHECK(irqf_reg_health(&R, 7, m.h, T, IRQF_HEALTH_DEAD, 0u) == IRQF_E_INVAL);
    int d = irqf_reg_health(&R, 7, m.h, T, IRQF_HEALTH_FAILED, 1u);
    CHECK(d > 0 && (d & IRQF_D_SOURCE_OFF) && (d & IRQF_D_MASK));
    md_exec(&m, d);
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.state == IRQF_QUARANTINED && t.faults == 1u);
    CHECK(m.masked && !atomic_load(&m.dev.source_on));
}

static void test_reg_storm_containment(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("storm", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    mock_drv_t m;
    CHECK(md_register(&m, 3, &q, &rep) == IRQF_OK);
    irqf_mock_storm(&m.dev, true);                           /* SYNTHETIC */
    reg_run(&m, T + MS(20));
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK);
    CHECK(t.state == IRQF_QUARANTINED && t.strikes == 1u && t.reason == IRQF_R_DEFER_LIMIT);
    CHECK(m.masked && !atomic_load(&m.dev.source_on));       /* the driver contained it */
    CHECK(t.holds >= 8u);
    CHECK(S.saves >= 1u && S.rec[0].strikes == 1u);
    reg_run(&m, T + MS(10000));
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK);
    CHECK(t.state == IRQF_LATCHED && t.strikes == 5u);
    CHECK(m.probes == 4u);                                   /* probes delivered asynchronously */
    CHECK(S.notifies >= 4u && S.last_notified == m.h);
    CHECK(S.rec[0].latched == 1u);
    CHECK(m.last_err == 0);
    CHECK(R.s[irqf_reg_handle_idx(m.h)].fsm.ctr.u1_violations == 0u);
    /* latched survives unregister / re-register (record in the store) */
    CHECK(irqf_reg_unregister(&R, 3, m.h) == IRQF_OK);
    CHECK(md_register(&m, 4, &q, &rep) == IRQF_OK);
    CHECK(rep.state == IRQF_LATCHED && rep.directives == 0u);
    CHECK(m.masked && !atomic_load(&m.dev.source_on));
    /* operator recover with the fault fixed */
    irqf_mock_storm(&m.dev, false);
    atomic_store(&m.dev.pending, 0u);
    CHECK(irqf_reg_recover(&R, IRQF_CALLER_OPERATOR, m.h, T) == 0);
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.pending == 1u);
    md_drain(&m);
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.state == IRQF_PROBING);
    CHECK(S.rec[0].latched == 0u);
    reg_run(&m, T + MS(200));
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.state == IRQF_ARMED);
    CHECK(!m.masked && atomic_load(&m.dev.source_on));
    /* recovery in ARMED is a state error */
    CHECK(irqf_reg_recover(&R, 4, m.h, T) == IRQF_E_STATE);
}

static void test_reg_heal_and_no_probe_cap(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("heal", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    mock_drv_t m;
    CHECK(md_register(&m, 3, &q, &rep) == IRQF_OK);
    m.dev.heal_after = 1u;
    irqf_mock_storm(&m.dev, true);
    reg_run(&m, T + MS(1000));
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.state == IRQF_ARMED && t.strikes == 1u);
    CHECK(m.probes == 1u);
    /* a driver without PROBE: the trial period is the probe */
    reg_reset(ALL_SCAPS, 0, 0);
    q = req_of("noprobe", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS & ~(uint32_t)IRQF_DCAP_PROBE);
    CHECK(md_register(&m, 5, &q, &rep) == IRQF_OK);
    irqf_mock_storm(&m.dev, true);
    reg_run(&m, T + MS(10000));
    CHECK(irqf_reg_tele(&R, m.h, T, &t) == IRQF_OK && t.state == IRQF_LATCHED);
    CHECK(m.probes == 0u && t.probes == 4u);                 /* framework-side probes only */
    /* a driver with only SOURCE_CTL (shared line, cannot mask) */
    reg_reset(ALL_SCAPS, 0, 0);
    q = req_of("nomask", IRQF_MODE_DRIVER_MANAGED,
               IRQF_DCAP_SOURCE_CTL | IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION);
    CHECK(md_register(&m, 6, &q, &rep) == IRQF_OK);
    CHECK(rep.directives == IRQF_D_SOURCE_ON);              /* no MASK/UNMASK directives */
    CHECK(!(rep.scaps & IRQF_SCAP_NOTIFY));
}

static void test_reg_owner_death(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("dies", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    for (unsigned k = 1; k <= 3; k++) {
        CHECK(irqf_reg_register(&R, 50 + k, &q, T, &rep) == IRQF_OK);
        CHECK(k < 3u ? rep.state == IRQF_ARMED || rep.state == IRQF_QUARANTINED : true);
        int d = irqf_reg_event(&R, 50 + k, rep.handle, T);
        CHECK(d >= 0);
        /* the driver dies with the SERVICE directive outstanding (if granted) */
        irqf_reg_owner_gone(&R, 50 + k, T);
        irqf_reg_tele_t t;
        CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.health == IRQF_HEALTH_DEAD);
        T += MS(1);
    }
    uint32_t h;
    CHECK(irqf_reg_lookup(&R, "dies", &h) == IRQF_OK);
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK);
    CHECK(t.crashes == 3u && t.state == IRQF_LATCHED && t.reason == IRQF_R_CRASHES);
    CHECK(S.rec[0].latched == 1u && S.rec[0].crashes == 3u);
    /* adopted by the restarted driver: still LATCHED */
    CHECK(irqf_reg_register(&R, 99, &q, T, &rep) == IRQF_OK && rep.state == IRQF_LATCHED);
    /* a death outside a service pass is not device evidence */
    reg_reset(ALL_SCAPS, 0, 0);
    q = req_of("idle-death", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
    irqf_reg_owner_gone(&R, 1, T);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.crashes == 0u && t.state == IRQF_ARMED);
}

static void test_reg_persistence_failsafe(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    /* a corrupt stored record -> LATCHED (fail safe) */
    strcpy(S.name[0], "corrupt");
    S.st[0] = -1;
    S.n = 1u;
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("corrupt", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
    CHECK(rep.state == IRQF_LATCHED && rep.reason == IRQF_R_RECORD_CORRUPT && rep.directives == 0u);
    CHECK(S.st[0] == 1 && S.rec[0].latched == 1u && irqf_rec_valid(&S.rec[0]));  /* replaced */
    /* a valid stored record with strikes */
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_region_t g;
    memset(&g, 0, sizeof g);
    irqf_rec_save(&g, 0u, IRQF_R_DEFER_LIMIT, 2u, 1u, 5u);
    irqf_rec_t rec;
    CHECK(irqf_rec_load(&g, &rec));
    CHECK(ms_save(NULL, "strikes2", &rec));
    q = req_of("strikes2", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK && rep.state == IRQF_ARMED);
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.strikes == 2u && t.crashes == 1u);
}

static void test_reg_cpu_budget(void)
{
    reg_reset(ALL_SCAPS, 2, 100000u);                        /* 2 CPUs, 10 % each */
    CHECK(R.scaps & IRQF_SCAP_CPU_BUDGET);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("b1", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;
    q.cpu = 1u;
    q.cost_ns = US(20);                                      /* 20/250 = 8 % */
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK && (rep.scaps & IRQF_SCAP_CPU_BUDGET));
    uint32_t h1 = rep.handle;
    q = req_of("b2", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;
    q.cpu = 1u;
    q.cost_ns = US(20);
    CHECK(irqf_reg_register(&R, 2, &q, T, &rep) == IRQF_E_BUDGET);   /* 16 % > 10 % */
    q.cpu = 0u;
    CHECK(irqf_reg_register(&R, 2, &q, T, &rep) == IRQF_OK);         /* other CPU fits */
    q = req_of("b3", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    q.want_scaps = IRQF_SCAP_CPU_BUDGET;
    q.cpu = 7u;
    q.cost_ns = US(1);
    CHECK(irqf_reg_register(&R, 3, &q, T, &rep) == IRQF_E_INVAL);    /* no such CPU */
    q.cpu = 1u;
    q.cost_ns = US(20);
    CHECK(irqf_reg_unregister(&R, 1, h1) == IRQF_OK);                /* releases the budget */
    CHECK(irqf_reg_register(&R, 3, &q, T, &rep) == IRQF_OK);
    CHECK(irqf_ledger_util_ppm(&R.ledger, 1u) == 80000u);
    irqf_reg_owner_gone(&R, 3, T);
    CHECK(irqf_ledger_util_ppm(&R.ledger, 1u) == 0u);                /* death releases it too */
}

static void test_reg_observed_and_queue(void)
{
    reg_reset(ALL_SCAPS, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_req_t q = req_of("obs", IRQF_MODE_OBSERVED, IRQF_DCAP_SVC_REPORT);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK && rep.mode == IRQF_MODE_OBSERVED);
    int adv = 0, svc = 0;
    for (int i = 0; i < 200; i++) {                          /* events every 10 us: a storm */
        int d = irqf_reg_event(&R, 1, rep.handle, T);
        CHECK(d >= 0);
        adv |= d;
        svc |= d & IRQF_D_SERVICE;
        T += US(10);
    }
    irqf_reg_tele_t t;
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK);
    CHECK(svc == 0);                                          /* nothing is ever granted or enforced */
    CHECK((adv & IRQF_D_ADVISORY) && t.state == IRQF_QUARANTINED && t.unadmitted > 0u);
    CHECK(irqf_reg_service_done(&R, 1, rep.handle, T, IRQF_SVC_RES_PRODUCTIVE, 100u) == 0);
    T += MS(200);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.state == IRQF_ARMED);
    CHECK(irqf_reg_recover(&R, 1, rep.handle, T) == IRQF_D_ADVISORY);
    /* queue overflow: a NOTIFY driver that never polls */
    reg_reset(ALL_SCAPS, 0, 0);
    q = req_of("deaf", IRQF_MODE_DRIVER_MANAGED, FULL_DCAPS);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
    for (unsigned i = 0; i < IRQF_REG_QLEN + 3u; i++) {
        CHECK(irqf_reg_quarantine(&R, IRQF_CALLER_OPERATOR, rep.handle, T, false) == 0);
        CHECK(irqf_reg_recover(&R, IRQF_CALLER_OPERATOR, rep.handle, T) == 0);
    }
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.pending == IRQF_REG_QLEN && t.dropped > 0u);
    CHECK(irqf_reg_quarantine(&R, 2, rep.handle, T, false) == IRQF_E_PERM);  /* not owner, not operator */
}

/* ======================================================================== */
static void test_fsm_extensions(void)
{
    irqf_cfg_t cfg;
    irqf_cfg_defaults(&cfg);
    irqf_fsm_t f;
    (void)irqf_fsm_start(&f, &cfg, MS(1), 0, 0, false);
    irqf_act_t a = irqf_fsm_on_fault(&f, MS(2), IRQF_R_HAL_ERROR, false);
    CHECK(f.state == IRQF_QUARANTINED && f.strikes == 1u);
    CHECK((a.flags & IRQF_A_MASK) && (a.flags & IRQF_A_SOURCE_OFF) && (a.flags & IRQF_A_LATCH_SAVE));
    CHECK(a.flags & IRQF_A_ARM_TIMER);
    a = irqf_fsm_on_fault(&f, MS(3), IRQF_R_HAL_ERROR, false);
    CHECK(f.state == IRQF_QUARANTINED && f.strikes == 1u && a.flags == 0u);   /* already contained */
    a = irqf_fsm_on_recover(&f, MS(4));
    CHECK((a.flags & IRQF_A_PROBE) && (a.flags & IRQF_A_DISARM) && f.deadline_ns == 0u);
    a = irqf_fsm_on_probe(&f, MS(5), true);
    CHECK(f.state == IRQF_PROBING && (a.flags & IRQF_A_UNMASK));
    CHECK(f.ctr.u1_violations == 0u);
    a = irqf_fsm_on_fault(&f, MS(6), IRQF_R_OPERATOR, true);
    CHECK(f.state == IRQF_LATCHED && f.strikes == cfg.max_strikes && f.last_reason == IRQF_R_OPERATOR);
    a = irqf_fsm_on_fault(&f, MS(7), IRQF_R_HAL_ERROR, true);
    CHECK(f.state == IRQF_LATCHED && a.flags == 0u);
    a = irqf_fsm_on_recover(&f, MS(8));
    CHECK(a.flags & IRQF_A_PROBE);
    (void)irqf_fsm_start(&f, &cfg, MS(1), 0, 0, false);
    a = irqf_fsm_on_recover(&f, MS(2));
    CHECK(a.flags == 0u && f.state == IRQF_ARMED);
    (void)irqf_fsm_on_fault(&f, MS(2), IRQF_R_HAL_ERROR, false);
    a = irqf_fsm_on_fault(&f, MS(3), IRQF_R_OPERATOR, true);                  /* QUARANTINED + latch */
    CHECK(f.state == IRQF_LATCHED && (a.flags & IRQF_A_LATCH_SAVE) && (a.flags & IRQF_A_DISARM));
}

static void test_config(void)
{
    irqf_conf_t c;
    char err[128];
    CHECK(irqf_conf_parse(&c, "# policy\ntau_us = 500\nburst=8\n\nvector = 153  # platform key\nmirror=/x/y.rec\n", err, sizeof err));
    CHECK(c.cfg.tau_ns == US(500) && c.cfg.burst == 8u && c.cfg.k_defer == 8u);
    CHECK(c.policy_keys == 2u);                             /* a consumer without a policy refuses them */
    CHECK(irqf_conf_unclaimed(&c) != NULL);
    unsigned long long v = 0;
    bool present = false;
    CHECK(irqf_conf_get_u64(&c, "vector", &v, &present) && present && v == 153u);
    CHECK(strcmp(irqf_conf_get(&c, "mirror"), "/x/y.rec") == 0);
    CHECK(irqf_conf_unclaimed(&c) == NULL);
    CHECK(irqf_conf_get(&c, "absent") == NULL);
    CHECK(!irqf_conf_parse(&c, "tau_us = fast\n", err, sizeof err));
    CHECK(!irqf_conf_parse(&c, "tau_us = 0\n", err, sizeof err));
    CHECK(!irqf_conf_parse(&c, "a=1\na=2\n", err, sizeof err));
    CHECK(!irqf_conf_parse(&c, "novalue\n", err, sizeof err));
    CHECK(!irqf_conf_parse(&c, "backoff_min_ms=500\nbackoff_max_ms=100\n", err, sizeof err));
    CHECK(irqf_conf_parse(&c, "x=abc\n", err, sizeof err));
    CHECK(!irqf_conf_get_u64(&c, "x", &v, &present) && present);
    CHECK(irqf_conf_parse(&c, "", err, sizeof err) && c.cfg.tau_ns == US(250));
}

/* ======================================================================== */
/* API 2: liveness, service timeout, directive failure, contract, history,   */
/* identity, instance seed (portable registry, fake clock)                   */
/* ======================================================================== */
#define NN_DCAPS (FULL_DCAPS & ~(uint32_t)IRQF_DCAP_NOTIFY)   /* no sentinel passes */

static bool hist_kinds(uint32_t h, const uint32_t *want, uint32_t n)
{
    irqf_hist_t hv[IRQF_HIST_MAX];
    uint32_t k = 0u;
    if (irqf_reg_history(&R, h, hv, IRQF_HIST_MAX, &k) != IRQF_OK || k < n) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (hv[k - n + i].kind != want[i]) {
            return false;
        }
    }
    return true;
}

static void test_reg_api2_heartbeat(void)
{
    reg_reset(ALL_SCAPS & ~(uint32_t)IRQF_SCAP_CPU_BUDGET, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_tele_t t;
    irqf_reg_req_t q = req_of("hb", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    q.heartbeat_ns = MS(100);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);     /* lease without DCAP_HEARTBEAT */
    q.dcaps |= IRQF_DCAP_HEARTBEAT;
    q.heartbeat_ns = US(500);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_E_INVAL);     /* below 1 ms */
    q.heartbeat_ns = MS(100);
    CHECK(irqf_reg_register(&R, 1, &q, T, &rep) == IRQF_OK);
    CHECK((rep.scaps & IRQF_SCAP_HEALTH) && (rep.dcaps & IRQF_DCAP_HEARTBEAT));
    uint32_t h = rep.handle;
    /* a declared heartbeat capability without a lease is simply not used */
    irqf_reg_req_t q0 = req_of("hb0", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS | IRQF_DCAP_HEARTBEAT);
    CHECK(irqf_reg_register(&R, 9, &q0, T, &rep) == IRQF_OK && !(rep.dcaps & IRQF_DCAP_HEARTBEAT));
    /* a service without HEALTH refuses liveness */
    static irqf_registry_t r2;
    irqf_reg_env_t env = { ms_load, ms_save, ms_notify, NULL, NULL };
    irqf_reg_init(&r2, IRQF_SCAP_ACCOUNTING | IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE, &env, 0, 0, T);
    q.name[0] = 'H';
    CHECK(irqf_reg_register(&r2, 1, &q, T, &rep) == IRQF_E_NOTSUP);
    /* lease kept */
    for (int i = 0; i < 10; i++) {
        T += MS(50);
        CHECK(irqf_reg_heartbeat(&R, 1, h, T) == 0);
        irqf_reg_tick(&R, T);
    }
    CHECK(irqf_reg_heartbeat(&R, 2, h, T) == IRQF_E_PERM);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.hb_missed == 0u && t.heartbeats == 10u && t.state == IRQF_ARMED);
    /* any report renews the lease */
    T += MS(80);
    (void)irqf_reg_event(&R, 1, h, T);
    T += MS(80);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.hb_missed == 0u);
    /* missed lease: one strike per episode, directives queued */
    T += MS(150);
    CHECK(irqf_reg_next_deadline(&R) <= T);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.hb_missed == 1u && t.state == IRQF_QUARANTINED &&
          t.reason == IRQF_R_HEARTBEAT && t.pending >= 1u && t.live == 1u);
    /* the line is still kernel-masked from the event above: SOURCE_OFF, no second MASK */
    CHECK((irqf_reg_poll(&R, 1, h) & IRQF_D_SOURCE_OFF) != 0);
    T += MS(30);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.hb_missed == 1u);
    CHECK(irqf_reg_heartbeat(&R, 1, h, T) == 0);
    static const uint32_t k[] = { IRQF_H_HEARTBEAT_MISSED, IRQF_H_QUARANTINED, IRQF_H_HEARTBEAT_RESUMED };
    CHECK(hist_kinds(h, k, 3u));
    irqf_hist_t hv[IRQF_HIST_MAX];
    uint32_t n = 0u;
    CHECK(irqf_reg_history(&R, h, hv, 2u, &n) == IRQF_OK && n == 2u && hv[1].kind == IRQF_H_HEARTBEAT_RESUMED);
    CHECK(irqf_reg_history(&R, h, hv, IRQF_HIST_MAX, &n) == IRQF_OK && hv[0].kind == IRQF_H_REGISTERED &&
          hv[1].reason == IRQF_R_NONE && hv[2].reason == IRQF_R_HEARTBEAT);
    CHECK(irqf_reg_history(&R, 0xFFFFFFu, hv, IRQF_HIST_MAX, &n) == IRQF_E_NOENT);
}

static void test_reg_api2_timeout_and_failures(void)
{
    reg_reset(ALL_SCAPS & ~(uint32_t)IRQF_SCAP_CPU_BUDGET, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_tele_t t;
    irqf_reg_req_t q = req_of("to", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    q.svc_timeout_ns = MS(50);
    CHECK(irqf_reg_register(&R, 3, &q, T, &rep) == IRQF_OK);
    uint32_t h = rep.handle;
    T += MS(1);
    int d = irqf_reg_event(&R, 3, h, T);
    CHECK(d > 0 && (d & IRQF_D_SERVICE));
    T += MS(60);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.svc_timeouts == 1u && t.state == IRQF_QUARANTINED &&
          t.reason == IRQF_R_SVC_TIMEOUT);
    /* the late report is accounted, not a violation */
    CHECK(irqf_reg_service_done(&R, 3, h, T, IRQF_SVC_RES_PRODUCTIVE, MS(60)) == 0);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.late_reports == 1u && t.proto_violations == 0u);
    CHECK(irqf_reg_service_done(&R, 3, h, T, IRQF_SVC_RES_PRODUCTIVE, 1u) == IRQF_E_PROTO);
    /* an unanswered PROBE is a failed probe */
    while (irqf_reg_poll(&R, 3, h) > 0) {
    }
    T += MS(100);
    irqf_reg_tick(&R, T);
    CHECK((irqf_reg_poll(&R, 3, h) & IRQF_D_PROBE) != 0);
    uint32_t s0 = (irqf_reg_tele(&R, h, T, &t), t.strikes);
    T += MS(60);
    irqf_reg_tick(&R, T);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.svc_timeouts == 2u && t.strikes == s0 + 1u &&
          t.reason == IRQF_R_PROBE_FAILED);
    CHECK(irqf_reg_probe_done(&R, 3, h, T, true) == 0);              /* late probe report */
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.late_reports == 2u);

    /* directive failures */
    q = req_of("df", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 4, &q, T, &rep) == IRQF_OK);
    h = rep.handle;
    CHECK(irqf_reg_directive_failed(&R, 4, h, T, 0u, 0u) == IRQF_E_INVAL);
    CHECK(irqf_reg_directive_failed(&R, 4, h, T, 1u << 9, 0u) == IRQF_E_INVAL);
    CHECK(irqf_reg_directive_failed(&R, 5, h, T, IRQF_D_MASK, 0u) == IRQF_E_PERM);
    d = irqf_reg_directive_failed(&R, 4, h, T, IRQF_D_UNMASK, 5u);    /* cannot re-enable: quarantine */
    CHECK(d > 0 && (d & IRQF_D_MASK));
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_QUARANTINED &&
          t.reason == IRQF_R_DIRECTIVE_FAILED && t.directive_failures == 1u && t.health_code == 5u);
    CHECK(irqf_reg_directive_failed(&R, 4, h, T, IRQF_D_MASK, 0u) == 0);   /* cannot contain: LATCH */
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_LATCHED && t.reason == IRQF_R_DIRECTIVE_FAILED);
    irqf_hist_t hv[IRQF_HIST_MAX];
    uint32_t n = 0u;
    CHECK(irqf_reg_history(&R, h, hv, IRQF_HIST_MAX, &n) == IRQF_OK && n >= 2u &&
          hv[n - 2u].kind == IRQF_H_DIRECTIVE_FAILED && hv[n - 2u].detail == IRQF_D_MASK && hv[n - 1u].kind == IRQF_H_LATCHED);
    /* a failed PROBE run is a failed probe; a failed SERVICE a HAL error */
    q = req_of("df2", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 6, &q, T, &rep) == IRQF_OK);
    h = rep.handle;
    T += MS(1);
    d = irqf_reg_event(&R, 6, h, T);
    CHECK(d & IRQF_D_SERVICE);
    (void)irqf_reg_directive_failed(&R, 6, h, T, IRQF_D_SERVICE, 0u);
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_QUARANTINED && t.reason == IRQF_R_HAL_ERROR);
}

static void test_reg_api2_contract_identity_seed(void)
{
    reg_reset(ALL_SCAPS & ~(uint32_t)IRQF_SCAP_CPU_BUDGET, 0, 0);
    irqf_reg_rep_t rep;
    irqf_reg_tele_t t;
    irqf_reg_req_t q = req_of("ct", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 7, &q, T, &rep) == IRQF_OK);
    uint32_t h = rep.handle;
    for (unsigned i = 1; i < IRQF_PROTO_LIMIT; i++) {
        CHECK(irqf_reg_service_done(&R, 7, h, T, 0u, 1u) == IRQF_E_PROTO);
    }
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_ARMED);
    CHECK(irqf_reg_probe_done(&R, 7, h, T, true) == IRQF_E_PROTO);     /* the 8th in a row */
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_QUARANTINED && t.reason == IRQF_R_CONTRACT &&
          t.proto_violations == IRQF_PROTO_LIMIT && t.pending >= 1u);
    /* operator recover -> probe -> trial -> RECOVERED */
    while (irqf_reg_poll(&R, 7, h) > 0) {
    }
    int d = irqf_reg_recover(&R, IRQF_CALLER_OPERATOR, h, T);
    CHECK(d == 0 && (irqf_reg_poll(&R, 7, h) & IRQF_D_PROBE));
    d = irqf_reg_probe_done(&R, 7, h, T, true);
    CHECK(d > 0);
    for (int i = 0; i < 10; i++) {
        T += MS(30);
        irqf_reg_tick(&R, T);
        while (irqf_reg_poll(&R, 7, h) > 0) {
        }
    }
    CHECK(irqf_reg_tele(&R, h, T, &t) == IRQF_OK && t.state == IRQF_ARMED && t.recoveries == 1u);
    static const uint32_t k[] = { IRQF_H_OPERATOR, IRQF_H_PROBING, IRQF_H_RECOVERED };
    CHECK(hist_kinds(h, k, 3u));

    /* crash vs disconnect */
    q = req_of("cr", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 8, &q, T, &rep) == IRQF_OK);
    uint32_t hc = rep.handle;
    T += MS(1);
    CHECK(irqf_reg_event(&R, 8, hc, T) & IRQF_D_SERVICE);
    irqf_reg_owner_gone(&R, 8, T);
    static const uint32_t kc[] = { IRQF_H_DRIVER_CRASH, IRQF_H_QUARANTINED };
    CHECK(irqf_reg_tele(&R, hc, T, &t) == IRQF_OK && t.crashes == 1u && t.disconnects == 1u && hist_kinds(hc, kc, 2u));
    q = req_of("dc", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 9, &q, T, &rep) == IRQF_OK);
    uint32_t hd = rep.handle;
    irqf_reg_owner_gone(&R, 9, T);
    static const uint32_t kd[] = { IRQF_H_DISCONNECT };
    CHECK(irqf_reg_tele(&R, hd, T, &t) == IRQF_OK && t.crashes == 0u && t.live == 0u && hist_kinds(hd, kd, 1u));

    /* identity: a dead registration is adopted by the same uid or root only */
    q = req_of("id", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register_id(&R, 20, 100u, 1000u, &q, T, &rep) == IRQF_OK);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.owner_pid == 100u && t.owner_uid == 1000u);
    irqf_reg_owner_gone(&R, 20, T);
    CHECK(irqf_reg_register_id(&R, 21, 101u, 1001u, &q, T, &rep) == IRQF_E_PERM);
    CHECK(irqf_reg_register_id(&R, 22, 102u, 1000u, &q, T, &rep) == IRQF_OK);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.registrations == 2u && t.owner_pid == 102u);
    irqf_reg_owner_gone(&R, 22, T);
    CHECK(irqf_reg_register_id(&R, 23, 103u, 0u, &q, T, &rep) == IRQF_OK);    /* root */

    /* instance seed: handles of another instance are stale */
    static irqf_registry_t a, b;
    irqf_reg_env_t env = { NULL, NULL, NULL, NULL, NULL };
    irqf_reg_init(&a, ALL_SCAPS, &env, 0, 0, T);
    irqf_reg_init(&b, ALL_SCAPS, &env, 0, 0, T);
    irqf_reg_seed(&a, 0x1234u);
    irqf_reg_seed(&b, 0x9999u);
    q = req_of("same", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    irqf_reg_rep_t ra, rb;
    CHECK(irqf_reg_register(&a, 1, &q, T, &ra) == IRQF_OK && irqf_reg_register(&b, 1, &q, T, &rb) == IRQF_OK);
    CHECK(ra.handle != rb.handle && irqf_reg_tele(&b, ra.handle, T, &t) == IRQF_E_NOENT);
    irqf_svc_info_t inf;
    irqf_reg_info(&a, &inf);
    CHECK(inf.instance == 0x1234u);

    /* fault reasons are kept apart */
    q = req_of("fr", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 30, &q, T, &rep) == IRQF_OK);
    (void)irqf_reg_fault(&R, 30, rep.handle, T, IRQF_FAULT_STORM, false);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.reason == IRQF_R_DRIVER_STORM);
    static const uint32_t ks[] = { IRQF_H_DRIVER_STORM, IRQF_H_QUARANTINED };
    CHECK(hist_kinds(rep.handle, ks, 2u));
    q = req_of("fr2", IRQF_MODE_DRIVER_MANAGED, NN_DCAPS);
    CHECK(irqf_reg_register(&R, 31, &q, T, &rep) == IRQF_OK);
    (void)irqf_reg_fault(&R, 31, rep.handle, T, IRQF_FAULT_TIMEOUT, false);
    CHECK(irqf_reg_tele(&R, rep.handle, T, &t) == IRQF_OK && t.reason == IRQF_R_DEVICE_TIMEOUT);
    static const uint32_t kt[] = { IRQF_H_DEVICE_FAULT, IRQF_H_QUARANTINED };
    CHECK(hist_kinds(rep.handle, kt, 2u));
    CHECK(strcmp(irqf_reason_str(IRQF_R_CONTRACT), "contract") == 0 &&
          strcmp(irqf_reason_str(IRQF_R_DEFER_LIMIT), "defer-limit") == 0 &&
          strcmp(irqf_hist_str(IRQF_H_LATE_REPORT), "LATE_REPORT") == 0 &&
          strcmp(irqf_state_str(IRQF_LATCHED), "LATCHED") == 0);
}

int main(void)
{
    test_gov_refuses_missing_ops();
    test_gov_normal_traffic();
    test_gov_storm_latches();
    test_gov_contain_latency_episode();
    test_gov_storm_heals();
    test_gov_probe_fail_and_fault();
    test_gov_new_device_module();
    test_reg_negotiation();
    test_reg_ownership_and_lifecycle();
    test_reg_accounting();
    test_reg_storm_containment();
    test_reg_heal_and_no_probe_cap();
    test_reg_owner_death();
    test_reg_persistence_failsafe();
    test_reg_cpu_budget();
    test_reg_observed_and_queue();
    test_fsm_extensions();
    test_config();
    test_reg_api2_heartbeat();
    test_reg_api2_timeout_and_failures();
    test_reg_api2_contract_identity_seed();
    printf("framework: %d passed, %d failed (portable; simulated events only)\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
