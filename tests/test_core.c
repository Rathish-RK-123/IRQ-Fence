/*
 * test_core.c - HOST_TEST suite for the portable core (bucket, FSM, record,
 * telemetry, ledger, PL011 HAL against a fake register file).
 *
 * Runs on the QNX target as irqf-test-core (QNX_TARGET_SOFTWARE_TEST; the
 * current count is in evidence/qnx_build/ and docs/TEST_RESULTS.md).
 * Build: build/build_native.sh (on the Pi).
 */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../core/irqf_bucket.h"
#include "../core/irqf_fsm.h"
#include "../ledger/irqf_ledger.h"
#include "../ledger/irqf_ledger_proto.h"
#include "../telemetry/irqf_record.h"
#include "../telemetry/irqf_tele.h"
#include "../adapters/rpi4_pl011/pl011.h"
#include "../core/irqf_ring.h"
#if defined(__QNX__) || defined(__unix__)
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include "../telemetry/irqf_mirror.h"
#include "../ledger/irqf_ledger_store.h"
#include "../supervisor/irqf_sup.h"
#include "../core/irqf_stats.h"
#include <stdint.h>
#include <sys/stat.h>
#endif

static int g_fail, g_pass;
#define CHECK(cond) do { if (cond) { g_pass++; } else { g_fail++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

#define US(x) ((uint64_t)(x) * 1000ull)
#define MS(x) ((uint64_t)(x) * 1000000ull)

/* ---- T1: bucket bound over sliding windows ------------------------------ */
static void test_bucket_bound(void)
{
    irqf_bucket_t b;
    CHECK(irqf_bucket_init(&b, US(250), 4u, 0u));
    CHECK(!irqf_bucket_init(&b, 0u, 4u, 0u));
    irqf_bucket_init(&b, US(250), 4u, 0u);

    /* hammer every 10 us for 100 ms, record grant times */
    static uint64_t grants[20000];
    size_t n = 0;
    for (uint64_t t = 0; t <= MS(100); t += US(10)) {
        if (irqf_bucket_take(&b, t)) {
            grants[n++] = t;
        }
    }
    /* every window [grants[i], grants[i]+D] must hold <= B + D/tau + 1 grants */
    const uint64_t D = MS(10);
    size_t worst = 0;
    for (size_t i = 0, j = 0; i < n; i++) {
        while (j < n && grants[j] <= grants[i] + D) {
            j++;
        }
        if (j - i > worst) {
            worst = j - i;
        }
    }
    CHECK(worst <= 4u + D / US(250) + 1u);
    printf("  bucket: %zu grants in 100 ms, worst 10 ms window %zu (bound %llu)\n",
           n, worst, (unsigned long long)(4u + D / US(250) + 2u));
}

static void test_bucket_g2_and_clock(void)
{
    irqf_bucket_t b;
    irqf_bucket_init(&b, US(250), 1u, MS(1));
    CHECK(irqf_bucket_take(&b, MS(1)));
    CHECK(!irqf_bucket_take(&b, MS(1) + US(249)));      /* early: no token (G2) */
    CHECK(irqf_bucket_next_token(&b, MS(1) + US(249)) == MS(1) + US(250));
    CHECK(irqf_bucket_take(&b, MS(1) + US(250)));
    CHECK(!irqf_bucket_take(&b, MS(1)));                /* clock backwards: nothing */
}

/* ---- FSM helpers --------------------------------------------------------- */
typedef struct {
    irqf_fsm_t f;
    uint64_t t;
    int unmasks, masks;
} rig_t;

static void rig_start(rig_t *r)
{
    irqf_cfg_t c;
    irqf_cfg_defaults(&c);
    memset(r, 0, sizeof *r);
    irqf_act_t a = irqf_fsm_start(&r->f, &c, 0u, 0u, 0u, false);
    CHECK(a.flags & IRQF_A_UNMASK);
    CHECK(a.flags & IRQF_A_SOURCE_ON);
    CHECK(r->f.kmask == 0u);
}

/* drive one action set to completion with a given service result */
static irqf_act_t run(rig_t *r, irqf_act_t a, irqf_svc_t svc, bool probe_ok)
{
    irqf_act_t last = a;
    while (a.flags) {
        irqf_act_t next = {0u, 0u};
        if (a.flags & IRQF_A_MASK) r->masks++;
        if (a.flags & IRQF_A_UNMASK) r->unmasks++;
        if (a.flags & IRQF_A_SERVICE) next = irqf_fsm_on_serviced(&r->f, r->t, svc);
        if (a.flags & IRQF_A_PROBE) next = irqf_fsm_on_probe(&r->f, r->t, probe_ok);
        if (next.flags) last = next;
        a = next;
    }
    return last;
}

/* ---- T2: stuck source is quarantined quickly ---------------------------- */
static void test_stuck_source_quarantine(void)
{
    rig_t r;
    rig_start(&r);
    /* level-triggered stuck source: an IRQ arrives immediately after every unmask */
    uint64_t c = US(30);
    int guard = 0;
    while (r.f.state != IRQF_QUARANTINED && guard++ < 10000) {
        irqf_act_t a = irqf_fsm_on_irq(&r.f, r.t);
        (void)run(&r, a, IRQF_SVC_PRODUCTIVE, true);
        r.t += c;
        if (r.f.state == IRQF_DEFERRED) {
            r.t = r.f.deadline_ns;                 /* timer fires on time */
            a = irqf_fsm_on_timer(&r.f, r.t);
            run(&r, a, IRQF_SVC_PRODUCTIVE, true);
            r.t += c;
        }
    }
    CHECK(r.f.state == IRQF_QUARANTINED);
    CHECK(r.f.last_reason == IRQF_R_DEFER_LIMIT);
    CHECK(r.f.strikes == 1u);
    CHECK(r.t <= MS(10));                          /* E1 target: <= 10 ms */
    CHECK(r.f.kmask == 1u);                        /* line held masked */
    CHECK(r.f.ctr.u1_violations == 0u);
    printf("  stuck source quarantined at %.3f ms after onset, passes=%llu holds=%llu\n",
           (double)r.t / 1e6, (unsigned long long)r.f.ctr.passes,
           (unsigned long long)r.f.ctr.holds);
}

/* Regression for the S1 hardware finding: with a 1 ms system tick the token
 * timer fires up to 1 ms late, so token passes interleave the holds. The
 * windowed detector must still quarantine within E1's 10 ms. */
static void test_stuck_source_coarse_timer(void)
{
    rig_t r;
    rig_start(&r);
    int guard = 0;
    while (r.f.state != IRQF_QUARANTINED && guard++ < 100000) {
        run(&r, irqf_fsm_on_irq(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
        r.t += US(30);
        if (r.f.state == IRQF_DEFERRED) {
            r.t = (r.f.deadline_ns / MS(1) + 1u) * MS(1);   /* next 1 ms tick */
            run(&r, irqf_fsm_on_timer(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
            r.t += US(30);
        }
    }
    CHECK(r.f.state == IRQF_QUARANTINED && r.f.last_reason == IRQF_R_DEFER_LIMIT);
    CHECK(r.t <= MS(10));
    CHECK(r.f.ctr.u1_violations == 0u);
    printf("  stuck source, 1 ms timer tick: quarantined at %.3f ms, passes=%llu holds=%llu\n",
           (double)r.t / 1e6, (unsigned long long)r.f.ctr.passes,
           (unsigned long long)r.f.ctr.holds);
}

static void test_strikes_latch(void)
{
    rig_t r;
    rig_start(&r);
    uint64_t backoffs[8] = {0};
    int nb = 0;
    for (int strike = 0; strike < 5 && r.f.state != IRQF_LATCHED; strike++) {
        /* drive a storm until quarantined */
        while (r.f.state != IRQF_QUARANTINED && r.f.state != IRQF_LATCHED) {
            irqf_act_t a = irqf_fsm_on_irq(&r.f, r.t);
            run(&r, a, IRQF_SVC_PRODUCTIVE, true);
            r.t += US(30);
            if (r.f.state == IRQF_DEFERRED) {
                r.t = r.f.deadline_ns;
                run(&r, irqf_fsm_on_timer(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
            }
        }
        if (r.f.state == IRQF_LATCHED) {
            break;
        }
        backoffs[nb++] = r.f.deadline_ns - r.f.last_transition_ns; /* from quarantine entry */
        r.t = r.f.deadline_ns;                     /* backoff expires -> probe ok -> PROBING */
        run(&r, irqf_fsm_on_timer(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
        CHECK(r.f.state == IRQF_PROBING);
    }
    CHECK(r.f.state == IRQF_LATCHED);
    CHECK(r.f.strikes == 5u);
    CHECK(nb == 4);
    CHECK(backoffs[0] == MS(100) && backoffs[1] == MS(200) &&
          backoffs[2] == MS(400) && backoffs[3] == MS(800));
    CHECK(r.f.ctr.u1_violations == 0u);
    /* in LATCHED, IRQs and timers do nothing */
    irqf_act_t a = irqf_fsm_on_timer(&r.f, r.t + MS(1));
    CHECK(a.flags == 0u);
    /* operator reset with good probe -> PROBING, strikes cleared */
    a = irqf_fsm_on_reset(&r.f, r.t);
    CHECK(a.flags & IRQF_A_PROBE);
    a = irqf_fsm_on_probe(&r.f, r.t, true);
    CHECK(r.f.state == IRQF_PROBING && r.f.strikes == 0u);
    CHECK(a.flags & IRQF_A_LATCH_CLR);
}

static void test_probe_trial_to_armed_and_clean(void)
{
    rig_t r;
    rig_start(&r);
    /* force one quarantine via HAL error */
    run(&r, irqf_fsm_on_irq(&r.f, r.t), IRQF_SVC_HAL_ERROR, true);
    CHECK(r.f.state == IRQF_QUARANTINED && r.f.last_reason == IRQF_R_HAL_ERROR);
    r.t = r.f.deadline_ns;
    run(&r, irqf_fsm_on_timer(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
    CHECK(r.f.state == IRQF_PROBING);
    r.t = r.f.deadline_ns;                         /* 100 ms trial, no traffic */
    irqf_fsm_on_timer(&r.f, r.t);
    CHECK(r.f.state == IRQF_ARMED);
    CHECK(r.f.strikes == 1u);
    /* 60 s clean in ARMED clears strikes (via sentinel tick) */
    r.t += MS(60000);
    irqf_act_t a = irqf_fsm_on_sentinel(&r.f, r.t);
    CHECK(r.f.strikes == 0u);
    CHECK(a.flags & IRQF_A_LATCH_SAVE);
    run(&r, a, IRQF_SVC_IDLE, true);
    CHECK(r.f.ctr.u1_violations == 0u);
}

static void test_failed_probe_strikes(void)
{
    rig_t r;
    rig_start(&r);
    run(&r, irqf_fsm_on_irq(&r.f, r.t), IRQF_SVC_HAL_ERROR, true);
    r.t = r.f.deadline_ns;
    run(&r, irqf_fsm_on_timer(&r.f, r.t), IRQF_SVC_PRODUCTIVE, false);
    CHECK(r.f.state == IRQF_QUARANTINED && r.f.strikes == 2u);
    CHECK(r.f.last_reason == IRQF_R_PROBE_FAILED);
}

static void test_unproductive_stuck(void)
{
    rig_t r;
    rig_start(&r);
    /* spurious IRQs slow enough to never hold, but always unproductive */
    for (int i = 0; i < 16 && r.f.state == IRQF_ARMED; i++) {
        run(&r, irqf_fsm_on_irq(&r.f, r.t), IRQF_SVC_IDLE, true);
        r.t += MS(1);
    }
    CHECK(r.f.state == IRQF_QUARANTINED && r.f.last_reason == IRQF_R_STUCK);
}

static void test_sentinel_and_u1(void)
{
    rig_t r;
    rig_start(&r);
    /* quiet line: 100 sentinel ticks must neither quarantine nor violate U1 */
    for (int i = 0; i < 100; i++) {
        r.t += MS(50);
        run(&r, irqf_fsm_on_sentinel(&r.f, r.t), IRQF_SVC_IDLE, true);
    }
    CHECK(r.f.state == IRQF_ARMED);
    CHECK(r.f.ctr.sentinel_passes == 100u);
    CHECK(r.masks == 100 && r.unmasks == 100);
    CHECK(r.f.kmask == 0u && r.f.ctr.u1_violations == 0u);
}

static void test_n1_stale_timer(void)
{
    rig_t r;
    rig_start(&r);
    /* empty the bucket, enter DEFERRED */
    for (int i = 0; i < 5; i++) {
        run(&r, irqf_fsm_on_irq(&r.f, r.t), IRQF_SVC_PRODUCTIVE, true);
    }
    CHECK(r.f.state == IRQF_DEFERRED);
    uint64_t dl = r.f.deadline_ns;
    irqf_act_t a = irqf_fsm_on_timer(&r.f, dl - 1u);     /* early/stale pulse */
    CHECK(r.f.ctr.stale_timers == 1u);
    CHECK((a.flags & IRQF_A_ARM_TIMER) && a.deadline_ns == dl);
    CHECK(r.f.state == IRQF_DEFERRED);
    a = irqf_fsm_on_timer(&r.f, dl);
    CHECK(a.flags & IRQF_A_SERVICE);
    run(&r, a, IRQF_SVC_PRODUCTIVE, true);
    a = irqf_fsm_on_timer(&r.f, dl + 5u);                /* nothing armed: stale */
    CHECK(a.flags == 0u && r.f.ctr.stale_timers == 2u);
}

static void test_start_latched(void)
{
    irqf_cfg_t c;
    irqf_fsm_t f;
    irqf_cfg_defaults(&c);
    irqf_act_t a = irqf_fsm_start(&f, &c, 0u, 0u, 3u, false);   /* 3 crashes */
    CHECK(f.state == IRQF_LATCHED && !(a.flags & IRQF_A_UNMASK));
    a = irqf_fsm_start(&f, &c, 0u, 0u, 0u, true);
    CHECK(f.state == IRQF_LATCHED && a.flags == 0u);
}

static void test_budget(void)
{
    irqf_cfg_t c;
    uint64_t d = 0;
    irqf_cfg_defaults(&c);
    CHECK(irqf_budget_check(&c, MS(10), US(30), US(10), MS(2), &d));
    CHECK(d == US(1840));                                 /* proposal: 1.84 ms */
}

/* ---- record / CRC -------------------------------------------------------- */
static void test_record(void)
{
    CHECK(irqf_crc16("123456789", 9) == 0x29B1u);
    irqf_region_t g;
    irqf_rec_t r;
    memset(&g, 0, sizeof g);
    CHECK(irqf_rec_blank(&g));
    CHECK(!irqf_rec_load(&g, &r));
    int i0 = irqf_rec_save(&g, 0, 0, 1, 0, 100);
    int i1 = irqf_rec_save(&g, 0, 0, 2, 0, 200);
    int i2 = irqf_rec_save(&g, 1, 1, 3, 0, 300);
    CHECK(i0 != i1 && i1 != i2);
    CHECK(irqf_rec_load(&g, &r) && r.strikes == 3u && r.latched == 1u);
    /* tear the newest copy: the older one must be returned */
    g.copy[i2].strikes ^= 0xFFu;
    CHECK(irqf_rec_load(&g, &r) && r.strikes == 2u);
    g.copy[i1].crc ^= 1u;
    CHECK(!irqf_rec_load(&g, &r) && !irqf_rec_blank(&g));  /* corrupt, not blank */
    CHECK(irqf_phase_is_device_evidence(IRQF_PH_SERVICE));
    CHECK(irqf_phase_is_device_evidence(IRQF_PH_RESET));
    CHECK(!irqf_phase_is_device_evidence(IRQF_PH_IDLE));
}

static void test_tele(void)
{
    irqf_tele_t t;
    irqf_tele_data_t d, o;
    memset(&t, 0, sizeof t);                               /* a fresh shm object reads as zero */
    irqf_tele_init(&t);
    memset(&d, 0, sizeof d);
    d.irqs = 42u;
    d.state = 3u;
    irqf_tele_write(&t, &d);
    CHECK(irqf_tele_read(&t, &o, 4u) && o.irqs == 42u && o.state == 3u);
    atomic_store(&t.seq, 7u);                              /* writer "in progress" */
    CHECK(!irqf_tele_read(&t, &o, 4u));
}

/* ---- ledger -------------------------------------------------------------- */
static void test_ledger(void)
{
    irqf_ledger_t l;
    irqf_ledger_init(&l, 4u, 200000u);                    /* 20 % per CPU */
    uint32_t a = irqf_ledger_admit(&l, 1u, IRQF_CLASS_A, US(40), US(250), US(250)); /* 16 % */
    CHECK(a != 0u && irqf_ledger_util_ppm(&l, 1u) == 160000u);
    uint32_t cc = irqf_ledger_admit(&l, 1u, IRQF_CLASS_C, US(10), US(1000), US(10000)); /* 1 % */
    CHECK(cc != 0u);
    /* another A at 16 % cannot fit even after stretching C: refused, nothing changes */
    uint32_t before = irqf_ledger_util_ppm(&l, 1u);
    CHECK(irqf_ledger_admit(&l, 1u, IRQF_CLASS_A, US(40), US(250), US(250)) == 0u);
    CHECK(irqf_ledger_util_ppm(&l, 1u) == before);
    /* a 3.5 % B fits only by stretching C */
    uint32_t b = irqf_ledger_admit(&l, 1u, IRQF_CLASS_B, US(35), US(1000), US(1000));
    CHECK(b != 0u);
    CHECK(irqf_ledger_get(&l, cc)->tau_ns > US(1000));
    CHECK(irqf_ledger_get(&l, a)->tau_ns == US(250));     /* A never stretched */
    CHECK(irqf_ledger_util_ppm(&l, 1u) <= 200000u);
    /* releasing B relaxes C back */
    CHECK(irqf_ledger_release(&l, b));
    CHECK(irqf_ledger_get(&l, cc)->tau_ns == US(1000));
}

/* ---- PL011 HAL on a fake register file ---------------------------------- */
static void test_pl011_fake(void)
{
    static uint32_t regs[0x1000 / 4];
    pl011_t p;
    memset(regs, 0, sizeof regs);
    /* reset values read on the target (evidence/pi/pl011_peek_2.txt) */
    regs[PL011_FR / 4] = 0x91u;
    regs[PL011_IFLS / 4] = 0x492u;                        /* BCM2711 reset value */
    regs[PL011_CR / 4] = 0x300u;
    pl011_bind(&p, regs);
    CHECK(pl011_probe(&p));
    CHECK(pl011_setup(&p, 26u, 3u, true));                /* RAM: read-back succeeds */
    CHECK(regs[PL011_CR / 4] == (PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE | PL011_CR_LBE));
    CHECK(regs[PL011_IFLS / 4] == 0x492u);                /* upper BCM bits kept, 1/2 levels */
    regs[PL011_IFLS / 4] = 0xFFFFFFFFu;
    CHECK(!pl011_probe(&p));                              /* bus error pattern */
    regs[PL011_IFLS / 4] = 0x492u;
    pl011_source_on(&p, PL011_INT_RX | PL011_INT_RT);
    CHECK(regs[PL011_IMSC / 4] == (PL011_INT_RX | PL011_INT_RT));
    regs[PL011_MIS / 4] = 0u;
    CHECK(pl011_service(&p) == IRQF_SVC_IDLE);
    regs[PL011_MIS / 4] = 0xFFFFFFFFu;
    CHECK(pl011_service(&p) == IRQF_SVC_HAL_ERROR);
    regs[PL011_MIS / 4] = PL011_INT_RT;
    regs[PL011_FR / 4] = PL011_FR_RXFE;                   /* fake FIFO: empty */
    CHECK(pl011_service(&p) == IRQF_SVC_PRODUCTIVE);
    CHECK(regs[PL011_ICR / 4] == PL011_INT_RT);           /* cause cleared */
    regs[PL011_ICR / 4] = 0u;
    p.test_no_clear = true;
    CHECK(pl011_service(&p) == IRQF_SVC_PRODUCTIVE);
    CHECK(regs[PL011_ICR / 4] == 0u);                     /* synthetic stuck: not cleared */
    pl011_source_off(&p);
    CHECK(regs[PL011_IMSC / 4] == 0u && regs[PL011_ICR / 4] == PL011_INT_ALL);
}

#if defined(__QNX__) || defined(__unix__)
/* Mirror tri-state (fail-safe fix): absent vs valid vs corrupt vs short. */
static void test_mirror_tristate(void)
{
    char path[64];
    (void)snprintf(path, sizeof path, "/tmp/irqf_mirror_test.%d", (int)getpid());
    (void)unlink(path);
    irqf_rec_t r;
    CHECK(irqf_mirror_read(path, &r) == IRQF_MIRROR_ABSENT);

    irqf_region_t g;
    memset(&g, 0, sizeof g);
    (void)irqf_rec_save(&g, 1u, (uint8_t)IRQF_R_DEFER_LIMIT, 5u, 0u, 1234u);
    irqf_rec_t w;
    CHECK(irqf_rec_load(&g, &w));
    CHECK(irqf_mirror_save(path, &w));
    memset(&r, 0, sizeof r);
    CHECK(irqf_mirror_read(path, &r) == IRQF_MIRROR_OK);
    CHECK(r.latched == 1u && r.reason == (uint8_t)IRQF_R_DEFER_LIMIT && r.strikes == 5u);

    /* flip one byte of the stored record -> CORRUPT, never ABSENT */
    int fd = open(path, O_RDWR);
    CHECK(fd >= 0);
    if (fd >= 0) {
        uint8_t b = 0u;
        CHECK(pread(fd, &b, 1u, 12) == 1);
        b ^= 0x5Au;
        CHECK(pwrite(fd, &b, 1u, 12) == 1);
        (void)close(fd);
    }
    CHECK(irqf_mirror_read(path, &r) == IRQF_MIRROR_CORRUPT);
    CHECK(!irqf_mirror_load(path, &r));

    /* truncated file -> CORRUPT */
    CHECK(truncate(path, 7) == 0);
    CHECK(irqf_mirror_read(path, &r) == IRQF_MIRROR_CORRUPT);
    (void)unlink(path);
    printf("  mirror: absent/ok/bit-flip/truncated -> ABSENT/OK/CORRUPT/CORRUPT\n");
}
#endif
#if defined(__QNX__) || defined(__unix__)
/* Audit A1: seqlock under real concurrency. The writer publishes snapshots in
 * which every 64-bit word equals the same counter; readers on other cores must
 * never accept a snapshot with mixed words. */
static irqf_tele_t g_st;
static atomic_int g_st_stop;

static void *st_writer(void *arg)
{
    (void)arg;
    irqf_tele_data_t d;
    uint64_t w[IRQF_TELE_WORDS];
    for (uint64_t n = 1u; !atomic_load(&g_st_stop); n++) {
        for (size_t i = 0u; i < IRQF_TELE_WORDS; i++) {
            w[i] = n;
        }
        memcpy(&d, w, sizeof d);
        irqf_tele_write(&g_st, &d);
    }
    return NULL;
}

static void *st_reader(void *arg)
{
    uint64_t *res = arg;   /* [0] accepted, [1] torn-accepted, [2] last value */
    irqf_tele_data_t d;
    uint64_t w[IRQF_TELE_WORDS];
    for (int k = 0; k < 400000; k++) {
        if (irqf_tele_read(&g_st, &d, 64u)) {
            memcpy(w, &d, sizeof w);
            res[0]++;
            for (size_t i = 1u; i < IRQF_TELE_WORDS; i++) {
                if (w[i] != w[0]) {
                    res[1]++;
                    break;
                }
            }
            if (w[0] < res[2]) {
                res[1]++;      /* a reader must never go backwards either */
            }
            res[2] = w[0];
        }
    }
    return NULL;
}

static void test_tele_concurrent(void)
{
    irqf_tele_init(&g_st);
    atomic_store(&g_st_stop, 0);
    pthread_t wt, rt[3];
    uint64_t res[3][3];
    memset(res, 0, sizeof res);
    CHECK(pthread_create(&wt, NULL, st_writer, NULL) == 0);
    for (int i = 0; i < 3; i++) {
        CHECK(pthread_create(&rt[i], NULL, st_reader, res[i]) == 0);
    }
    for (int i = 0; i < 3; i++) {
        (void)pthread_join(rt[i], NULL);
    }
    atomic_store(&g_st_stop, 1);
    (void)pthread_join(wt, NULL);
    uint64_t acc = 0u, torn = 0u;
    for (int i = 0; i < 3; i++) {
        acc += res[i][0];
        torn += res[i][1];
    }
    CHECK(acc > 0u);
    CHECK(torn == 0u);
    printf("  seqlock stress: 1 writer + 3 readers, %llu snapshots accepted, %llu torn/backwards\n",
           (unsigned long long)acc, (unsigned long long)torn);
}
#endif

/* Audit L3: the crash-path quiesce is a single IMSC store. */
static void test_pl011_quiesce(void)
{
    uint32_t regs[0x200 / 4];
    memset(regs, 0, sizeof regs);
    regs[PL011_IMSC / 4u] = 0x450u;
    regs[PL011_CR / 4u] = 0x381u;
    pl011_quiesce_regs(regs);
    CHECK(regs[PL011_IMSC / 4u] == 0u);
    CHECK(regs[PL011_CR / 4u] == 0x381u);    /* nothing else touched */
}
/* E8: ledger resource-manager protocol (ownership, atomic refusal, parsing). */
static int proto(irqf_ledger_t *l, irqf_proto_client_t *c, const char *s)
{
    return irqf_proto_exec(l, c, s, strlen(s));
}

static void test_ledger_proto(void)
{
    irqf_ledger_t l;
    irqf_proto_client_t c1, c2;
    irqf_ledger_init(&l, 4u, 200000u);
    irqf_proto_client_init(&c1);
    irqf_proto_client_init(&c2);

    CHECK(proto(&l, &c1, "admit 1 A 40000 250000 250000\n") == 0);
    CHECK(irqf_ledger_util_ppm(&l, 1u) == 160000u && c1.n == 1u);
    uint32_t id1 = c1.ids[0];
    CHECK(strncmp(c1.last, "ok admit", 8) == 0);

    /* refusal changes nothing and is reported as EBUSY */
    CHECK(proto(&l, &c2, "admit 1 A 40000 250000 250000") == EBUSY);
    CHECK(irqf_ledger_util_ppm(&l, 1u) == 160000u && c2.n == 0u);

    /* only the owning descriptor may release */
    char cmd[64];
    (void)snprintf(cmd, sizeof cmd, "release %u", (unsigned)id1);
    CHECK(proto(&l, &c2, cmd) == ENOENT);
    CHECK(irqf_ledger_util_ppm(&l, 1u) == 160000u);

    /* malformed input is rejected without side effects */
    CHECK(proto(&l, &c1, "admit 9 A 1 2 3") == EINVAL);        /* cpu out of range */
    CHECK(proto(&l, &c1, "admit 1 X 1 2 3") == EINVAL);        /* class */
    CHECK(proto(&l, &c1, "admit 1 A 1 2") == EINVAL);          /* missing field */
    CHECK(proto(&l, &c1, "admit 1 A 1 5 4") == EINVAL);        /* tau_max < tau */
    CHECK(proto(&l, &c1, "admit 1 A 99999999999999999999999 1 1") == EINVAL);   /* overflow */
    CHECK(proto(&l, &c1, "admit 1 A 1 2 3 junk") == EINVAL);
    CHECK(proto(&l, &c1, "admitx 1 A 1 2 3") == EINVAL);
    CHECK(proto(&l, &c1, "") == EINVAL);
    CHECK(c1.n == 1u && irqf_ledger_util_ppm(&l, 1u) == 160000u);

    /* per-descriptor limit */
    unsigned ok = 0u;
    for (int i = 0; i < 12; i++) {
        if (proto(&l, &c2, "admit 0 C 1000 1000000 1000000") == 0) {
            ok++;
        }
    }
    CHECK(ok == IRQF_PROTO_MAX_OWNED && c2.n == IRQF_PROTO_MAX_OWNED);
    CHECK(proto(&l, &c2, "admit 0 C 1000 1000000 1000000") == ENOSPC);

    /* the owner releases explicitly; closing releases the rest */
    CHECK(proto(&l, &c1, cmd) == 0 && irqf_ledger_util_ppm(&l, 1u) == 0u);
    CHECK(irqf_ledger_util_ppm(&l, 0u) == 8000u);
    CHECK(irqf_proto_client_close(&l, &c2) == IRQF_PROTO_MAX_OWNED);
    CHECK(irqf_ledger_util_ppm(&l, 0u) == 0u);

    char out[512];
    size_t n = irqf_proto_render(&l, &c1, out, sizeof out);
    CHECK(n > 0u && n < sizeof out && strstr(out, "cpu1 util_ppm=0 cap_ppm=200000") != NULL);
    CHECK(irqf_proto_render(&l, &c1, out, 8u) == 7u && out[7] == '\0');   /* truncation is safe */
}
/* ---- RC1 audit regressions ----------------------------------------------- */

/* L-a: huge costs must not wrap to a small utilisation; L-g: ids never 0. */
static void test_ledger_overflow_and_ids(void)
{
    irqf_ledger_t l;
    irqf_proto_client_t c;
    irqf_ledger_init(&l, 2u, 200000u);
    irqf_proto_client_init(&c);
    /* 2e13 ns: cost * 1e6 overflows uint64_t; before the fix this wrapped and
     * could be admitted. The protocol now refuses it ... */
    CHECK(proto(&l, &c, "admit 0 A 20000000000000 30000000000000 30000000000000") == EINVAL);
    /* ... and the arithmetic treats it as a full CPU (refused under a 20 % cap) */
    CHECK(irqf_ledger_admit(&l, 0u, IRQF_CLASS_A, 20000000000000ull, 30000000000000ull,
                            30000000000000ull) == 0u);
    CHECK(irqf_ledger_util_ppm(&l, 0u) == 0u);
    /* exact at the bound: 1 s per 10 s = 10 % */
    uint32_t big = irqf_ledger_admit(&l, 0u, IRQF_CLASS_A, 1000000000ull, IRQF_LEDGER_MAX_NS,
                                     IRQF_LEDGER_MAX_NS);
    CHECK(big != 0u && irqf_ledger_util_ppm(&l, 0u) == 100000u);
    CHECK(irqf_ledger_release(&l, big));
    /* id wrap: the id after UINT32_MAX is never 0 and never one in use */
    l.next_id = UINT32_MAX;
    uint32_t i1 = irqf_ledger_admit(&l, 1u, IRQF_CLASS_C, 1000u, 1000000u, 1000000u);
    uint32_t i2 = irqf_ledger_admit(&l, 1u, IRQF_CLASS_C, 1000u, 1000000u, 1000000u);
    CHECK(i1 == UINT32_MAX && i2 != 0u && i2 != i1);
    l.next_id = i2;                                       /* force a collision attempt */
    uint32_t i3 = irqf_ledger_admit(&l, 1u, IRQF_CLASS_C, 1000u, 1000000u, 1000000u);
    CHECK(i3 != 0u && i3 != i1 && i3 != i2);
}

/* R3: the record has no unspecified padding: every byte that reaches the mirror
 * file is defined. A2/heartbeat: region layout is pinned. */
static void test_record_layout(void)
{
    irqf_region_t g;
    memset(&g, 0xA5, sizeof g);                           /* garbage everywhere */
    memset(&g.copy, 0, sizeof g.copy);
    int i = irqf_rec_save(&g, 1u, 2u, 3u, 4u, 5u);
    CHECK(sizeof(irqf_rec_t) == 32u);
    CHECK(g.copy[i].pad == 0u && g.copy[i].pad2 == 0u);
    irqf_rec_t r;
    CHECK(irqf_rec_load(&g, &r) && r.pad2 == 0u && r.reason == 2u && r.crashes == 4u);
    CHECK(offsetof(irqf_region_t, heartbeat) == 72u);
}

/* A4: re-initialising telemetry is a seqlock write: the sequence keeps
 * increasing (stays even when done) and the payload reads back as zero. */
static void test_tele_reinit(void)
{
    irqf_tele_t t;
    irqf_tele_data_t d, o;
    memset(&t, 0, sizeof t);
    irqf_tele_init(&t);
    memset(&d, 0, sizeof d);
    d.irqs = 99u;
    irqf_tele_write(&t, &d);
    uint32_t s_before = atomic_load(&t.seq);
    irqf_tele_init(&t);                                   /* driver restart, monitor still mapped */
    uint32_t s_after = atomic_load(&t.seq);
    CHECK((s_after & 1u) == 0u && s_after > s_before);
    CHECK(irqf_tele_read(&t, &o, 4u) && o.irqs == 0u);
    atomic_store(&t.seq, 9u);                             /* writer died mid-write */
    irqf_tele_init(&t);
    CHECK((atomic_load(&t.seq) & 1u) == 0u && irqf_tele_read(&t, &o, 4u));
}

/* SPSC ring: order, wrap, full, empty. */
static void test_ring_basic(void)
{
    static irqf_ring_t r;
    uint8_t in[300], out[300];
    irqf_ring_init(&r);
    CHECK(irqf_ring_count(&r) == 0u && irqf_ring_get(&r, out, 10u) == 0u);
    for (unsigned i = 0u; i < sizeof in; i++) {
        in[i] = (uint8_t)i;
    }
    size_t moved = 0u;
    int ok = 1;
    for (int round = 0; round < 40; round++) {          /* 12000 bytes: wraps ~3 times */
        CHECK(irqf_ring_put(&r, in, sizeof in) == sizeof in);
        CHECK(irqf_ring_get(&r, out, sizeof out) == sizeof out);
        ok &= memcmp(in, out, sizeof in) == 0;
        moved += sizeof in;
    }
    CHECK(ok && moved == 12000u);
    size_t put = 0u;
    while (irqf_ring_put(&r, in, sizeof in) != 0u) {
        put = irqf_ring_count(&r);
    }
    CHECK(put == IRQF_RING_SIZE && irqf_ring_count(&r) == IRQF_RING_SIZE);   /* full: refuses */
    CHECK(irqf_ring_put(&r, in, 1u) == 0u);
    CHECK(irqf_ring_get(&r, out, 1u) == 1u && irqf_ring_put(&r, in, 5u) == 1u);   /* exactly one free */
}

/* HAL data path on the fake register file: RX into the ring, drops counted
 * (never blocks), TX pump stops at FIFO full and arms the TX interrupt. */
static void test_pl011_datapath(void)
{
    static uint32_t regs[0x1000 / 4];
    static irqf_ring_t rx, tx;
    pl011_t p;
    memset(regs, 0, sizeof regs);
    irqf_ring_init(&rx);
    irqf_ring_init(&tx);
    pl011_bind(&p, regs);
    p.rx = &rx;
    p.tx = &tx;
    pl011_source_on(&p, PL011_INT_RX | PL011_INT_RT);
    regs[PL011_MIS / 4] = PL011_INT_RX;
    regs[PL011_FR / 4] = 0u;                              /* fake FIFO never empties */
    regs[PL011_DR / 4] = 'Z';
    CHECK(pl011_service(&p) == IRQF_SVC_PRODUCTIVE);
    CHECK(irqf_ring_count(&rx) == 32u && p.rx_bytes == 32u);   /* bounded drain: one FIFO */
    uint8_t b = 0u;
    CHECK(irqf_ring_get(&rx, &b, 1u) == 1u && b == 'Z');
    for (int i = 0; i < 200; i++) {                      /* client stops reading */
        (void)pl011_service(&p);
    }
    CHECK(irqf_ring_count(&rx) == IRQF_RING_SIZE && p.rx_drops > 0u);
    CHECK(p.rx_bytes == p.rx_drops + IRQF_RING_SIZE + 1u);    /* every byte accounted for */
    /* TX: FIFO has room -> everything moves, no TX interrupt needed */
    const uint8_t msg[5] = { 'h', 'e', 'l', 'l', 'o' };
    CHECK(irqf_ring_put(&tx, msg, 5u) == 5u);
    regs[PL011_FR / 4] = 0u;
    CHECK(pl011_tx_pump(&p) == 5u && regs[PL011_DR / 4] == 'o' && p.tx_bytes == 5u);
    CHECK((regs[PL011_IMSC / 4] & PL011_INT_TX) == 0u);
    /* FIFO full with data pending -> nothing written, TX interrupt armed */
    CHECK(irqf_ring_put(&tx, msg, 3u) == 3u);
    regs[PL011_FR / 4] = PL011_FR_TXFF;
    CHECK(pl011_tx_pump(&p) == 0u && (regs[PL011_IMSC / 4] & PL011_INT_TX) != 0u);
    /* source off (quarantine) -> the pump never re-arms TX */
    pl011_source_off(&p);
    CHECK(pl011_tx_pump(&p) == 0u && regs[PL011_IMSC / 4] == 0u);
    /* without rings the HAL behaves as before (count only) */
    pl011_bind(&p, regs);
    CHECK(p.rx == NULL && p.tx == NULL && pl011_tx_pump(&p) == 0u);
}

#if defined(__QNX__) || defined(__unix__)
/* SPSC ring under real concurrency: 1 producer, 1 consumer, 8 MiB of a
 * position-dependent pattern; every byte must arrive once, in order. */
static irqf_ring_t g_cr;
static void *cr_producer(void *arg)
{
    (void)arg;
    uint8_t buf[97];
    uint64_t pos = 0u;
    const uint64_t total = 8u * 1024u * 1024u;
    while (pos < total) {
        size_t n = sizeof buf;
        if (total - pos < n) {
            n = (size_t)(total - pos);
        }
        for (size_t i = 0u; i < n; i++) {
            buf[i] = (uint8_t)((pos + i) * 131u + ((pos + i) >> 9));
        }
        size_t put = 0u;
        while (put < n) {
            put += irqf_ring_put(&g_cr, buf + put, n - put);
        }
        pos += n;
    }
    return NULL;
}
static void test_ring_concurrent(void)
{
    irqf_ring_init(&g_cr);
    pthread_t pt;
    CHECK(pthread_create(&pt, NULL, cr_producer, NULL) == 0);
    uint8_t buf[61];
    uint64_t pos = 0u, bad = 0u;
    const uint64_t total = 8u * 1024u * 1024u;
    while (pos < total) {
        size_t n = irqf_ring_get(&g_cr, buf, sizeof buf);
        for (size_t i = 0u; i < n; i++) {
            if (buf[i] != (uint8_t)((pos + i) * 131u + ((pos + i) >> 9))) {
                bad++;
            }
        }
        pos += n;
    }
    (void)pthread_join(pt, NULL);
    CHECK(bad == 0u && pos == total && irqf_ring_count(&g_cr) == 0u);
    printf("  ring stress: 1 producer + 1 consumer, %llu bytes, %llu wrong\n",
           (unsigned long long)pos, (unsigned long long)bad);
}
#endif

/* ======================= RC2 regression tests ============================= */

/* Governor audit G1-G3: saturating time and budget arithmetic. */
static void test_gov_rc2_overflow(void)
{
    irqf_cfg_t c;
    irqf_cfg_defaults(&c);
    c.backoff_min_ns = 1ull << 63;
    c.backoff_max_ns = UINT64_MAX;
    irqf_fsm_t f;
    (void)irqf_fsm_start(&f, &c, 1000u, 1u, 0u, false);      /* one strike on record */
    irqf_act_t a = irqf_fsm_on_irq(&f, 2000u);
    CHECK(a.flags & IRQF_A_SERVICE);
    a = irqf_fsm_on_serviced(&f, 2000u, IRQF_SVC_HAL_ERROR);  /* strike 2 */
    CHECK(f.state == IRQF_QUARANTINED && f.strikes == 2u);
    CHECK(a.flags & IRQF_A_ARM_TIMER);
    CHECK(a.deadline_ns == UINT64_MAX);                       /* G1: was 2^63*2 -> 0 -> now */
    uint64_t demand = 0u;
    irqf_cfg_t b;
    irqf_cfg_defaults(&b);
    CHECK(!irqf_budget_check(&b, 10000000u, UINT64_MAX / 2u, UINT64_MAX / 2u + 5u, 2000000u, &demand));
    CHECK(demand == UINT64_MAX);                              /* G3: no wrap to a small demand */
    b.tau_ns = 0u;
    CHECK(!irqf_budget_check(&b, 10000000u, 1u, 1u, 2000000u, &demand));
    irqf_bucket_t k;
    CHECK(irqf_bucket_init(&k, 1000u, 1u, UINT64_MAX - 10u));
    CHECK(irqf_bucket_take(&k, UINT64_MAX - 10u));
    CHECK(irqf_bucket_next_token(&k, UINT64_MAX - 10u) == UINT64_MAX);   /* G2 */
}

/* Late timer in DEFERRED still serves with a token; stale pulse after stop. */
static void test_gov_rc2_late_and_stale(void)
{
    rig_t r;
    rig_start(&r);
    irqf_act_t a = {0u, 0u};
    for (int i = 0; i < 4; i++) {                 /* consume the burst at t = 0 */
        a = irqf_fsm_on_irq(&r.f, 0u);
        CHECK(a.flags & IRQF_A_SERVICE);
        (void)run(&r, a, IRQF_SVC_PRODUCTIVE, true);
    }
    a = irqf_fsm_on_irq(&r.f, 0u);                /* no token: hold */
    CHECK(r.f.state == IRQF_DEFERRED && (a.flags & IRQF_A_ARM_TIMER));
    uint64_t dl = a.deadline_ns;
    a = irqf_fsm_on_timer(&r.f, dl + MS(5));       /* 5 ms late (tick-bound platform) */
    CHECK(a.flags & IRQF_A_SERVICE);
    CHECK(r.f.state == IRQF_ARMED);
    (void)run(&r, a, IRQF_SVC_PRODUCTIVE, true);
    CHECK(r.f.ctr.u1_violations == 0u && r.f.kmask == 0u);
    (void)irqf_fsm_on_stop(&r.f, MS(10));
    uint64_t stale0 = r.f.ctr.stale_timers;
    a = irqf_fsm_on_timer(&r.f, MS(11));          /* pulse already queued before the stop */
    CHECK(a.flags == 0u && r.f.ctr.stale_timers == stale0 + 1u);
}

static void test_ledger_store_codec(void)
{
    irqf_ledger_t l, d;
    irqf_ledger_init(&l, 4u, 200000u);
    uint32_t a = irqf_ledger_admit(&l, 1u, IRQF_CLASS_A, 40000u, 250000u, 250000u);
    uint32_t b = irqf_ledger_admit(&l, 2u, IRQF_CLASS_C, 10000u, 100000u, 400000u);
    CHECK(a != 0u && b != 0u);
    CHECK(irqf_ledger_set_owner(&l, a, 1234, false));
    CHECK(irqf_ledger_set_owner(&l, b, 5678, false));
    static uint8_t buf[IRQF_LSTORE_SIZE];
    CHECK(irqf_lstore_encode(&l, 7u, 99u, buf, sizeof buf) == IRQF_LSTORE_SIZE);
    CHECK(irqf_lstore_encode(&l, 7u, 99u, buf, sizeof buf - 1u) == 0u);
    uint64_t seq = 0u, boot = 0u;
    CHECK(irqf_lstore_decode(buf, sizeof buf, &d, &seq, &boot) == IRQF_LS_OK);
    CHECK(seq == 7u && boot == 99u && d.ncpu == 4u && d.next_id == l.next_id);
    const irqf_ledger_entry_t *e = irqf_ledger_get(&d, a);
    CHECK(e != NULL && e->cpu == 1u && e->cls == IRQF_CLASS_A && e->cost_ns == 40000u &&
          e->tau_ns == 250000u && e->owner_pid == 1234 && !e->orphan);
    CHECK(irqf_ledger_util_ppm(&d, 1u) == irqf_ledger_util_ppm(&l, 1u));
    CHECK(irqf_ledger_util_ppm(&d, 2u) == irqf_ledger_util_ppm(&l, 2u));
    /* corruption / truncation / version / magic */
    static uint8_t x[IRQF_LSTORE_SIZE];
    memcpy(x, buf, sizeof x);
    x[200] ^= 0x01u;
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_BADCRC);
    CHECK(irqf_lstore_decode(buf, sizeof buf - 1u, &d, &seq, &boot) == IRQF_LS_SHORT);
    CHECK(irqf_lstore_decode(buf, 5u, &d, &seq, &boot) == IRQF_LS_SHORT);
    memcpy(x, buf, sizeof x);
    x[4] = 2u;
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_BADVERSION);
    memcpy(x, buf, sizeof x);
    x[0] ^= 0xFFu;
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_BADMAGIC);
    /* well-formed CRC but impossible contents are rejected too */
    irqf_ledger_t bad = l;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (bad.e[i].used && bad.e[i].id == a) {
            bad.e[i].cpu = 7u;                           /* ncpu is 4 */
        }
    }
    CHECK(irqf_lstore_encode(&bad, 1u, 1u, x, sizeof x) == IRQF_LSTORE_SIZE);
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_INVALID);
    bad = l;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (bad.e[i].used && bad.e[i].id == b) {
            bad.e[i].id = a;                             /* duplicate id */
        }
    }
    CHECK(irqf_lstore_encode(&bad, 1u, 1u, x, sizeof x) == IRQF_LSTORE_SIZE);
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_INVALID);
    bad = l;
    for (int i = 0; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        if (bad.e[i].used && bad.e[i].id == a) {
            bad.e[i].tau_ns = bad.e[i].tau_max_ns + 1u; /* tau above tau_max */
        }
    }
    CHECK(irqf_lstore_encode(&bad, 1u, 1u, x, sizeof x) == IRQF_LSTORE_SIZE);
    CHECK(irqf_lstore_decode(x, sizeof x, &d, &seq, &boot) == IRQF_LS_INVALID);
    CHECK(irqf_crc32("123456789", 9u) == 0xCBF43926u);    /* CRC-32 check value */
}

#if defined(__QNX__) || defined(__unix__)
static void corrupt_file(const char *path, long off, int truncate_to)
{
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        CHECK(0);
        return;
    }
    if (truncate_to >= 0) {
        CHECK(ftruncate(fd, (off_t)truncate_to) == 0);
    } else {
        uint8_t c = 0u;
        CHECK(pread(fd, &c, 1u, (off_t)off) == 1);
        c ^= 0x40u;
        CHECK(pwrite(fd, &c, 1u, (off_t)off) == 1);
    }
    (void)close(fd);
}

static void test_ledger_store_files(void)
{
    char dir[64], pa[96], pb[96];
    snprintf(dir, sizeof dir, "/tmp/irqf_lstore_%d", (int)getpid());
    snprintf(pa, sizeof pa, "%s/ledger.A", dir);
    snprintf(pb, sizeof pb, "%s/ledger.B", dir);
    CHECK(mkdir(dir, 0700) == 0);
    irqf_ledger_t l, d;
    uint64_t seq = 0u, boot = 0u;
    irqf_lstore_report_t rep;
    irqf_ledger_init(&l, 2u, 200000u);
    CHECK(irqf_lstore_load(dir, &d, &seq, &boot, &rep) == IRQF_LS_ABSENT && rep.chosen == -1);
    uint32_t id1 = irqf_ledger_admit(&l, 0u, IRQF_CLASS_A, 40000u, 250000u, 250000u);
    CHECK(irqf_lstore_save(dir, &l, 1u, 5u) == 0);             /* seq 1 -> slot B */
    uint32_t id2 = irqf_ledger_admit(&l, 1u, IRQF_CLASS_B, 40000u, 250000u, 500000u);
    CHECK(irqf_lstore_save(dir, &l, 2u, 5u) == 0);             /* seq 2 -> slot A */
    CHECK(irqf_lstore_load(dir, &d, &seq, &boot, &rep) == IRQF_LS_OK);
    CHECK(seq == 2u && rep.chosen == 0 && irqf_ledger_get(&d, id2) != NULL);
    CHECK(access(pa, F_OK) == 0 && access(pb, F_OK) == 0);
    char tmpn[112];
    snprintf(tmpn, sizeof tmpn, "%s.tmp", pa);
    CHECK(access(tmpn, F_OK) != 0);                            /* no temp file left */
    corrupt_file(pa, 300, -1);                                  /* newest corrupted */
    CHECK(irqf_lstore_load(dir, &d, &seq, &boot, &rep) == IRQF_LS_OK);
    CHECK(seq == 1u && rep.chosen == 1 && rep.st[0] == IRQF_LS_BADCRC);
    CHECK(irqf_ledger_get(&d, id1) != NULL && irqf_ledger_get(&d, id2) == NULL);
    corrupt_file(pb, 0, 700);                                   /* older truncated too */
    CHECK(irqf_lstore_load(dir, &d, &seq, &boot, &rep) != IRQF_LS_OK && rep.chosen == -1);
    CHECK(rep.st[1] == IRQF_LS_SHORT);
    CHECK(irqf_lstore_save(dir, &l, 3u, 5u) == 0);             /* a new save recovers */
    CHECK(irqf_lstore_load(dir, &d, &seq, &boot, &rep) == IRQF_LS_OK && seq == 3u && rep.chosen == 1);
    (void)unlink(pa);
    (void)unlink(pb);
    CHECK(rmdir(dir) == 0);
}
#endif

static void test_ledger_adopt(void)
{
    irqf_ledger_t l;
    irqf_ledger_init(&l, 2u, 200000u);
    irqf_proto_client_t c1, c2, c3;
    irqf_proto_client_init(&c1);
    irqf_proto_client_init(&c2);
    irqf_proto_client_init(&c3);
    const char *cmd = "admit 1 A 40000 250000 250000";
    CHECK(irqf_proto_exec_as(&l, &c1, cmd, strlen(cmd), 4242) == 0);
    uint32_t id = c1.ids[0];
    CHECK(irqf_ledger_get(&l, id)->owner_pid == 4242);
    uint32_t u = irqf_ledger_util_ppm(&l, 1u);
    /* simulate a ledger restart: entry restored as an orphan, descriptor gone */
    uint32_t g0 = l.gen;
    CHECK(irqf_ledger_set_owner(&l, id, 4242, true));
    CHECK(l.gen != g0);
    CHECK(irqf_ledger_find_orphan(&l, 4242, 1u, IRQF_CLASS_A, 40000u, 250000u, 250000u) == id);
    CHECK(irqf_ledger_find_orphan(&l, 4243, 1u, IRQF_CLASS_A, 40000u, 250000u, 250000u) == 0u);
    CHECK(irqf_ledger_find_orphan(&l, 4242, 1u, IRQF_CLASS_A, 40001u, 250000u, 250000u) == 0u);
    /* another process cannot take the reserved budget: 160000 + 160000 > 200000 */
    CHECK(irqf_proto_exec_as(&l, &c3, cmd, strlen(cmd), 7777) == EBUSY);
    /* the owner re-admits the same load: adopted, not counted twice */
    CHECK(irqf_proto_exec_as(&l, &c2, cmd, strlen(cmd), 4242) == 0);
    CHECK(strncmp(c2.last, "ok adopt", 8u) == 0 && c2.ids[0] == id && c2.n == 1u);
    CHECK(irqf_ledger_util_ppm(&l, 1u) == u && !irqf_ledger_get(&l, id)->orphan);
    CHECK(irqf_proto_client_close(&l, &c2) == 1u && irqf_ledger_util_ppm(&l, 1u) == 0u);
    CHECK(irqf_ledger_find_orphan(&l, 0, 1u, IRQF_CLASS_A, 40000u, 250000u, 250000u) == 0u);
}

static void test_sup_policy(void)
{
    CHECK(irqf_sup_classify(true, 0, false, false) == IRQF_SUP_END_NORMAL);
    CHECK(irqf_sup_classify(true, 3, false, false) == IRQF_SUP_END_GUARD_GAVE_UP);
    CHECK(irqf_sup_classify(true, 2, false, false) == IRQF_SUP_END_CONFIG);
    CHECK(irqf_sup_classify(true, 1, false, false) == IRQF_SUP_END_FAILURE);
    CHECK(irqf_sup_classify(false, 0, true, false) == IRQF_SUP_END_SIGNAL);
    CHECK(irqf_sup_classify(false, 0, true, true) == IRQF_SUP_END_HANG);
    CHECK(!irqf_sup_is_failure(IRQF_SUP_END_GUARD_GAVE_UP) && irqf_sup_is_failure(IRQF_SUP_END_HANG));
    irqf_sup_policy_t p;
    irqf_sup_policy_defaults(&p);
    p.max_failures = 2u;
    p.backoff_min_ns = MS(200);
    p.backoff_max_ns = MS(1000);
    irqf_sup_fsm_t f;
    uint64_t t = MS(1);
    irqf_sup_init(&f, &p, t);
    irqf_sup_on_started(&f, t);
    CHECK(f.state == IRQF_SUP_RUNNING);
    CHECK(irqf_sup_on_end(&f, IRQF_SUP_END_SIGNAL, t + MS(10)) == IRQF_SUP_RECOVERING);
    CHECK(irqf_sup_on_recovered(&f, t + MS(10)) == IRQF_SUP_BACKOFF);
    CHECK(!irqf_sup_restart_due(&f, t + MS(209)));
    CHECK(irqf_sup_restart_due(&f, t + MS(210)) && f.state == IRQF_SUP_STARTING);
    irqf_sup_on_started(&f, t + MS(210));
    CHECK(irqf_sup_on_end(&f, IRQF_SUP_END_HANG, t + MS(300)) == IRQF_SUP_RECOVERING);
    CHECK(irqf_sup_on_recovered(&f, t + MS(300)) == IRQF_SUP_BACKOFF);
    CHECK(f.restart_at_ns == t + MS(700));                     /* doubled to 400 ms */
    CHECK(irqf_sup_restart_due(&f, t + MS(700)));
    irqf_sup_on_started(&f, t + MS(700));
    irqf_sup_on_end(&f, IRQF_SUP_END_FAILURE, t + MS(800));   /* 3rd failure > max 2 */
    CHECK(irqf_sup_on_recovered(&f, t + MS(800)) == IRQF_SUP_GAVE_UP);
    CHECK(!irqf_sup_restart_due(&f, t + MS(99999)));           /* never restarts after giving up */
    /* non-failures stop without restart; a long clean run resets the budget */
    irqf_sup_init(&f, &p, t);
    irqf_sup_on_started(&f, t);
    CHECK(irqf_sup_on_end(&f, IRQF_SUP_END_GUARD_GAVE_UP, t + MS(5)) == IRQF_SUP_STOPPED);
    irqf_sup_init(&f, &p, t);
    irqf_sup_on_started(&f, t);
    irqf_sup_on_end(&f, IRQF_SUP_END_SIGNAL, t + MS(5));
    irqf_sup_on_recovered(&f, t + MS(5));
    CHECK(irqf_sup_restart_due(&f, t + MS(205)));
    irqf_sup_on_started(&f, t + MS(205));
    irqf_sup_on_end(&f, IRQF_SUP_END_SIGNAL, t + MS(205) + p.window_ns);   /* ran a full window */
    CHECK(f.failures == 1u);
    CHECK(irqf_sup_on_recovered(&f, t + MS(206) + p.window_ns) == IRQF_SUP_BACKOFF);
    CHECK(f.restart_at_ns == t + MS(206) + p.window_ns + MS(200)); /* back-off reset */
    irqf_sup_on_stop(&f);
    CHECK(f.state == IRQF_SUP_STOPPED);
}

static void test_stats(void)
{
    static irqf_stats_t s;
    irqf_stats_sum_t r;
    irqf_stats_init(&s);
    CHECK(!irqf_stats_summary(&s, &r));
    for (unsigned i = 100u; i >= 1u; i--) {
        irqf_stats_add(&s, (uint64_t)i * 1000u);          /* 1..100 us, reverse order */
    }
    CHECK(irqf_stats_summary(&s, &r));
    CHECK(r.n == 100u && r.min_us == 1.0 && r.max_us == 100.0 && r.mean_us == 50.5);
    CHECK(r.p50_us == 50.0 && r.p95_us == 95.0 && r.p99_us == 99.0);
    irqf_stats_init(&s);
    for (unsigned i = 0u; i < 5000u; i++) {
        irqf_stats_add(&s, 7u);
    }
    irqf_stats_add(&s, 10000000000ull);                   /* 10 s: clipped in kept array */
    CHECK(irqf_stats_summary(&s, &r) && r.n == 5001u && r.kept == IRQF_STATS_CAP && r.max_us == 1e7);
}

static void test_pl011_format(void)
{
    pl011_format_t f = { 115200u, 8u, 'N', 1u, false };
    uint32_t w = 0u, ib, fb, lc, fl;
    CHECK(pl011_format_encode(&f, PL011_UARTCLK_HZ, &w));
    pl011_format_unpack(w, &ib, &fb, &lc, &fl);
    CHECK(ib == 26u && fb == 3u && lc == (PL011_LCRH_FEN | PL011_LCRH_WLEN8) && fl == 0u);
    pl011_format_t g = { 9600u, 7u, 'E', 2u, true };
    CHECK(pl011_format_encode(&g, PL011_UARTCLK_HZ, &w));
    pl011_format_unpack(w, &ib, &fb, &lc, &fl);
    CHECK(ib == 312u && fb == 32u);
    CHECK(lc == (PL011_LCRH_FEN | (2u << 5) | PL011_LCRH_PEN | PL011_LCRH_EPS | PL011_LCRH_STP2));
    CHECK(fl == (PL011_CR_RTSEN | PL011_CR_CTSEN));
    pl011_format_t o = { 19200u, 8u, 'O', 1u, false };
    CHECK(pl011_format_encode(&o, PL011_UARTCLK_HZ, &w));
    pl011_format_unpack(w, &ib, &fb, &lc, &fl);
    CHECK((lc & PL011_LCRH_PEN) && !(lc & PL011_LCRH_EPS));
    pl011_format_t bad = f;
    bad.baud = 0u;
    CHECK(!pl011_format_encode(&bad, PL011_UARTCLK_HZ, &w));
    bad = f; bad.baud = 40u;                                 /* divisor > 65535 */
    CHECK(!pl011_format_encode(&bad, PL011_UARTCLK_HZ, &w));
    bad = f; bad.data_bits = 9u;
    CHECK(!pl011_format_encode(&bad, PL011_UARTCLK_HZ, &w));
    bad = f; bad.parity = 'M';
    CHECK(!pl011_format_encode(&bad, PL011_UARTCLK_HZ, &w));
    bad = f; bad.stop_bits = 3u;
    CHECK(!pl011_format_encode(&bad, PL011_UARTCLK_HZ, &w));
    /* programming sequence on the fake register file */
    static uint32_t regs[0x1000 / 4];
    memset(regs, 0, sizeof regs);
    pl011_t p;
    pl011_bind(&p, regs);
    regs[PL011_CR / 4] = PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE | PL011_CR_LBE;
    regs[PL011_IMSC / 4] = 0x450u;
    CHECK(pl011_format_encode(&g, PL011_UARTCLK_HZ, &w));
    CHECK(pl011_set_format(&p, w));
    CHECK(regs[PL011_IBRD / 4] == 312u && regs[PL011_FBRD / 4] == 32u);
    CHECK(regs[PL011_LCRH / 4] ==
          (PL011_LCRH_FEN | (2u << 5) | PL011_LCRH_PEN | PL011_LCRH_EPS | PL011_LCRH_STP2));
    CHECK(regs[PL011_CR / 4] == (PL011_CR_UARTEN | PL011_CR_TXE | PL011_CR_RXE | PL011_CR_LBE |
                                 PL011_CR_RTSEN | PL011_CR_CTSEN));
    CHECK(regs[PL011_IMSC / 4] == 0x450u);                   /* I3: IMSC not touched */
    CHECK(!pl011_set_format(&p, w & ~(1u << 31)));           /* not valid: refused */
}

int main(void)
{
    printf("IRQ-Fence host tests\n");
    test_bucket_bound();
    test_bucket_g2_and_clock();
    test_stuck_source_quarantine();
    test_stuck_source_coarse_timer();
    test_strikes_latch();
    test_probe_trial_to_armed_and_clean();
    test_failed_probe_strikes();
    test_unproductive_stuck();
    test_sentinel_and_u1();
    test_n1_stale_timer();
    test_start_latched();
    test_budget();
    test_record();
#if defined(__QNX__) || defined(__unix__)
    test_mirror_tristate();
#endif
    test_tele();
#if defined(__QNX__) || defined(__unix__)
    test_tele_concurrent();
#endif
    test_pl011_quiesce();
    test_ledger();
    test_ledger_proto();
    test_pl011_fake();
    test_ledger_overflow_and_ids();
    test_record_layout();
    test_tele_reinit();
    test_ring_basic();
    test_pl011_datapath();
#if defined(__QNX__) || defined(__unix__)
    test_ring_concurrent();
#endif
    /* RC2 */
    test_gov_rc2_overflow();
    test_gov_rc2_late_and_stale();
    test_ledger_store_codec();
#if defined(__QNX__) || defined(__unix__)
    test_ledger_store_files();
#endif
    test_ledger_adopt();
    test_sup_policy();
    test_stats();
    test_pl011_format();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
