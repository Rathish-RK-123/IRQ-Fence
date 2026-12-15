/* irqf_host.c - see irqf_host.h. QNX Neutrino. */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <unistd.h>
#include "../../telemetry/irqf_mirror.h"
#include "irqf_host.h"
#include "irqf_qnx_compat.h"

#define SENTINEL_NS 50000000L

/* ---- env ops ------------------------------------------------------------- */
static uint64_t h_now(void *ctx) { (void)ctx; return irqf_qnx_now_ns(); }

static void h_arm(void *ctx, uint64_t deadline)
{
    irqf_host_t *h = ctx;
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec = (time_t)(deadline / 1000000000ull);
    it.it_value.tv_nsec = (long)(deadline % 1000000000ull);
#if IRQF_QNX_HAVE_TIMER_PRECISE
    if (h->precise && timer_settime(h->tid, TIMER_ABSTIME | TIMER_PRECISE, &it, NULL) == 0) {
        return;
    }
    h->precise = false;      /* not permitted: tick timers (DD-04r tolerates them) */
#endif
    (void)timer_settime(h->tid, TIMER_ABSTIME, &it, NULL);
}

static void h_disarm(void *ctx)
{
    irqf_host_t *h = ctx;
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    (void)timer_settime(h->tid, 0, &it, NULL);
}

static void h_save(void *ctx, const irqf_fsm_t *f)
{
    irqf_host_t *h = ctx;
    irqf_rec_t r;
    (void)irqf_rec_save(h->region, f->state == IRQF_LATCHED, (uint8_t)f->last_reason,
                        (uint16_t)f->strikes, (uint16_t)f->crashes, irqf_qnx_now_ns());
    if (irqf_rec_load(h->region, &r) && !irqf_mirror_save(h->cfg.mirror, &r)) {
        fprintf(stderr, "%s: warning: mirror save to %s failed: %s\n", h->cfg.tag, h->cfg.mirror, strerror(errno));
    }
}

static void h_phase(void *ctx, uint8_t p)
{
    irqf_host_t *h = ctx;
    atomic_store_explicit(&h->region->phase, p, memory_order_release);
}

/* ---- helpers ------------------------------------------------------------- */
static void *map_shm(const char *name, size_t sz, mode_t mode)
{
    int fd = shm_open(name, O_RDWR | O_CREAT, mode);
    if (fd < 0) {
        return NULL;
    }
    if (ftruncate(fd, (off_t)sz) != 0) {
        close(fd);
        return NULL;
    }
    void *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? NULL : p;
}

static void publish(irqf_host_t *h)
{
    if (h->tele == NULL) {
        return;
    }
    const irqf_fsm_t *f = &h->gov.fsm;
    irqf_tele_data_t d;
    memset(&d, 0, sizeof d);
    d.state = (uint8_t)f->state;
    d.strikes = (uint8_t)f->strikes;
    d.crashes = (uint16_t)f->crashes;
    d.reason = (uint32_t)f->last_reason;
    d.t_ns = irqf_qnx_now_ns();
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
    irqf_tele_write(h->tele, &d);
}

static void *sig_main(void *arg)
{
    irqf_host_t *h = arg;
    int sig = 0;
    while (sigwait(&h->sigs, &sig) == 0) {
        int code = sig == SIGHUP ? IRQF_HOST_CODE_RESET :
                   sig == SIGUSR1 ? IRQF_HOST_CODE_RECOVER : IRQF_HOST_CODE_STOP;
        (void)MsgSendPulse(h->coid, -1, code, 0);
        if (code == IRQF_HOST_CODE_STOP) {
            break;
        }
    }
    return NULL;
}

/* ---- public ------------------------------------------------------------- */
int irqf_host_init(irqf_host_t *h, const irqf_host_cfg_t *cfg)
{
    memset(h, 0, sizeof *h);
    h->cfg = *cfg;
    h->chid = h->coid = -1;
    const char *tag = cfg->tag;
    if (cfg->shm_name == NULL || cfg->shm_name[0] != '/' || cfg->mirror == NULL) {
        fprintf(stderr, "%s: shm name (starting with '/') and mirror path are required\n", tag);
        return -1;
    }
    irqf_qnx_caps_t caps;
    irqf_qnx_caps_probe(&caps);
    char why[256];
    if (!irqf_qnx_require(&caps, IRQF_QNEED_SYNTH, why, sizeof why)) {
        fprintf(stderr, "%s: QNX capabilities %s not starting\n", tag, why);
        return -1;
    }
    h->precise = (caps.caps & IRQF_QCAP_TIMER_PRECISE) != 0u;

    /* L-50 fix: default disposition first, so an inherited SIG_IGN cannot
     * swallow the signals before sigwait() sees them. */
    int sl[] = { SIGTERM, SIGINT, SIGHUP, SIGUSR1 };
    sigemptyset(&h->sigs);
    for (unsigned i = 0; i < sizeof sl / sizeof sl[0]; i++) {
        (void)signal(sl[i], SIG_DFL);
        sigaddset(&h->sigs, sl[i]);
    }
    pthread_sigmask(SIG_BLOCK, &h->sigs, NULL);

    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = cfg->prio;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0 && !cfg->quiet) {
        fprintf(stderr, "%s: warning: could not set SCHED_FIFO %d\n", tag, cfg->prio);
    }
    int chflags = 0;
#if IRQF_QNX_HAVE_CHF_PRIVATE
    chflags |= _NTO_CHF_PRIVATE;
#endif
    h->chid = ChannelCreate(chflags);
    if (h->chid == -1) {
        perror("ChannelCreate");
        return -1;
    }
    h->coid = ConnectAttach(0, 0, h->chid, _NTO_SIDE_CHANNEL, 0);
    if (h->coid == -1) {
        perror("ConnectAttach");
        ChannelDestroy(h->chid);
        return -1;
    }
    if (pthread_create(&h->sig_thread, NULL, sig_main, h) != 0) {
        fprintf(stderr, "%s: cannot start the signal thread\n", tag);
        return -1;
    }
    h->region = map_shm(cfg->shm_name, sizeof(irqf_region_t), 0600);
    if (h->region == NULL) {
        fprintf(stderr, "%s: shared memory %s: %s\n", tag, cfg->shm_name, strerror(errno));
        return -1;
    }
    char tn[128];
    snprintf(tn, sizeof tn, "%s.tele", cfg->shm_name);
    h->tele = map_shm(tn, sizeof(irqf_tele_t), 0640);
    if (h->tele != NULL) {
        irqf_tele_init(h->tele);
    }
    struct sigevent tev, sev;
    SIGEV_PULSE_INIT(&tev, h->coid, cfg->prio, IRQF_HOST_CODE_TIMER, 0);
    SIGEV_PULSE_INIT(&sev, h->coid, cfg->prio, IRQF_HOST_CODE_SENTINEL, 0);
    if (timer_create(CLOCK_MONOTONIC, &tev, &h->tid) == -1 ||
        timer_create(CLOCK_MONOTONIC, &sev, &h->sid) == -1) {
        perror("timer_create");
        return -1;
    }
    atomic_store_explicit(&h->region->phase, IRQF_PH_START, memory_order_release);

    /* Record: shared memory first, then the disk mirror; corrupt -> LATCHED. */
    irqf_rec_t rec;
    memset(&rec, 0, sizeof rec);
    bool have = irqf_rec_load(h->region, &rec);
    bool shm_bad = !have && !irqf_rec_blank(h->region);
    irqf_mirror_st_t ms = IRQF_MIRROR_ABSENT;
    if (!have) {
        ms = irqf_mirror_read(cfg->mirror, &rec);
        have = ms == IRQF_MIRROR_OK;
    }
    if (have) {
        h->strikes = rec.strikes;
        h->crashes = rec.crashes;
        h->latched = rec.latched != 0u;
        h->why = (irqf_reason_t)rec.reason;
    } else if (shm_bad || ms == IRQF_MIRROR_CORRUPT) {
        h->latched = true;
        h->why = IRQF_R_RECORD_CORRUPT;
        fprintf(stderr, "%s: record CORRUPT (%s); starting LATCHED\n", tag, shm_bad ? "shm" : cfg->mirror);
    }
    h->env.now = h_now;
    h->env.arm = h_arm;
    h->env.disarm = h_disarm;
    h->env.save = h_save;
    h->env.phase = h_phase;
    return 0;
}

void irqf_host_abort(irqf_host_t *h)
{
    if (h->region != NULL) {
        atomic_store_explicit(&h->region->phase, IRQF_PH_STOPPED, memory_order_release);
    }
}

int irqf_host_run(irqf_host_t *h, const irqf_line_ops_t *line, void *line_ctx,
                  const irqf_dev_ops_t *dev, void *dev_ctx)
{
    const char *tag = h->cfg.tag;
    irqf_gov_t *g = &h->gov;
    h->t_start = irqf_qnx_now_ns();
    if (!irqf_gov_start(g, &h->cfg.cfg, line, line_ctx, dev, dev_ctx, &h->env, h,
                        h->strikes, h->crashes, h->latched, h->why)) {
        fprintf(stderr, "%s: governor refused the operation tables (a required operation is missing)\n", tag);
        if (line != NULL && line->detach != NULL) {
            line->detach(line_ctx);
        }
        irqf_host_abort(h);
        return 1;
    }
    if (h->why == IRQF_R_RECORD_CORRUPT) {
        h_save(h, &g->fsm);                    /* replace the corrupt record */
    }
    fprintf(stderr, "%s: device=%s tau=%" PRIu64 "us B=%u state=%s strikes=%u precise_timer=%d\n",
            tag, dev->name, h->cfg.cfg.tau_ns / 1000u, h->cfg.cfg.burst,
            irqf_state_name(g->fsm.state), g->fsm.strikes, (int)h->precise);
    struct itimerspec per;
    memset(&per, 0, sizeof per);
    per.it_value.tv_nsec = SENTINEL_NS;
    per.it_interval.tv_nsec = SENTINEL_NS;
    (void)timer_settime(h->sid, 0, &per, NULL);
    uint64_t stop_at = h->cfg.duration_s > 0 ? h->t_start + (uint64_t)h->cfg.duration_s * 1000000000ull : 0u;
    irqf_state_t last = g->fsm.state;
    publish(h);

    while (!g->detached) {
        struct _pulse p;
        if (MsgReceivePulse(h->chid, &p, sizeof p, NULL) == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("MsgReceivePulse");
            irqf_gov_event(g, IRQF_GEV_STOP, IRQF_R_NONE, false);
            break;
        }
        atomic_fetch_add_explicit(&h->region->heartbeat, 1u, memory_order_relaxed);
        switch (p.code) {
        case IRQF_HOST_CODE_IRQ:      irqf_gov_event(g, IRQF_GEV_IRQ, IRQF_R_NONE, false); break;
        case IRQF_HOST_CODE_TIMER:    irqf_gov_event(g, IRQF_GEV_TIMER, IRQF_R_NONE, false); break;
        case IRQF_HOST_CODE_SENTINEL:
            irqf_gov_event(g, IRQF_GEV_SENTINEL, IRQF_R_NONE, false);
            if (stop_at != 0u && irqf_qnx_now_ns() >= stop_at) {
                irqf_gov_event(g, IRQF_GEV_STOP, IRQF_R_NONE, false);
            }
            break;
        case IRQF_HOST_CODE_RESET:    irqf_gov_event(g, IRQF_GEV_RESET, IRQF_R_NONE, false); break;
        case IRQF_HOST_CODE_RECOVER:  irqf_gov_event(g, IRQF_GEV_RECOVER, IRQF_R_NONE, false); break;
        case IRQF_HOST_CODE_STOP:     irqf_gov_event(g, IRQF_GEV_STOP, IRQF_R_NONE, false); break;
        default:
            if (p.code >= IRQF_HOST_CODE_USER && h->user != NULL) {
                h->user(h, p.code, p.value.sival_int, h->user_ctx);
            }
            break;
        }
        publish(h);
        if (g->fsm.state != last && g->fsm.state != IRQF_DEFERRED) {
            if (!h->cfg.quiet || g->fsm.state == IRQF_LATCHED) {
                printf("%s: t=%.3f ms -> %s strikes=%u reason=%d irqs=%" PRIu64 " passes=%" PRIu64
                       " holds=%" PRIu64 "\n", tag, (double)(irqf_qnx_now_ns() - h->t_start) / 1e6,
                       irqf_state_name(g->fsm.state), g->fsm.strikes, (int)g->fsm.last_reason,
                       g->fsm.ctr.irqs, g->fsm.ctr.passes, g->fsm.ctr.holds);
            }
            if ((g->fsm.state == IRQF_QUARANTINED || g->fsm.state == IRQF_LATCHED) && g->contain_n > 0u) {
                printf("%s: contained (mask + source off) %.3f ms after the first refused interrupt of the episode\n",
                       tag, (double)g->contain_last_ns / 1e6);
            }
            last = g->fsm.state;
        }
    }
    atomic_store_explicit(&h->region->phase, IRQF_PH_STOPPED, memory_order_release);
    const irqf_fsm_t *f = &g->fsm;
    printf("%s: final state=%s strikes=%u crashes=%u reason=%d irqs=%" PRIu64 " passes=%" PRIu64
           " holds=%" PRIu64 " quarantines=%" PRIu64 " probes=%" PRIu64 " sentinel=%" PRIu64
           " u1_viol=%" PRIu64 " svc_n=%" PRIu64 " svc_max_us=%.1f probe_fail=%" PRIu64
           " contain_max_ms=%.3f precise_timer=%d\n",
           tag, irqf_state_name(f->state), f->strikes, f->crashes, (int)f->last_reason, f->ctr.irqs,
           f->ctr.passes, f->ctr.holds, f->ctr.quarantines, f->ctr.probes, f->ctr.sentinel_passes,
           f->ctr.u1_violations, g->svc_n, (double)g->svc_ns_max / 1e3, g->probe_fail,
           (double)g->contain_max_ns / 1e6, (int)h->precise);
    timer_delete(h->tid);
    timer_delete(h->sid);
    return 0;
}
