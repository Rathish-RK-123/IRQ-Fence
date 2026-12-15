/* irqf_svc_server.c - see irqf_svc_server.h. QNX Neutrino. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syspage.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../include/irqf/irqf_names.h"
#include "../../telemetry/irqf_mirror.h"
#include "irqf_proto.h"
#include "irqf_qnx_compat.h"
#include "irqf_svc_server.h"

#define CODE_TICK (_PULSE_CODE_MINAVAIL + 0)
#define CODE_STOP (_PULSE_CODE_MINAVAIL + 1)

_Static_assert(IRQF_MSG_TYPE > _IO_MAX, "IRQ-Fence message type must lie above the I/O message range");

/* ---- registry environment ---------------------------------------------- */
static void rec_path(const irqf_svcd_t *s, const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/%s.rec", s->cfg.state_dir, name);
}

static irqf_store_st_t st_load(void *ctx, const char *name, irqf_rec_t *out)
{
    irqf_svcd_t *s = ctx;
    char p[256];
    rec_path(ctx, name, p, sizeof p);
    switch (irqf_mirror_read(p, out)) {
    case IRQF_MIRROR_OK:
        return IRQF_STORE_OK;
    case IRQF_MIRROR_ABSENT:
        /* A record that should exist but does not is a LOST record, not a new
         * registration: fail safe (the registry starts it LATCHED). */
        if (irqf_sidx_has(&s->idx, name) || s->idx.status == IRQF_SIDX_LOST) {
            s->index_failsafe++;
            fprintf(stderr, "irqf-svcd: record of '%s' is MISSING (%s): treated as corrupt -> LATCHED\n", name,
                    s->idx.status == IRQF_SIDX_LOST ? "state index lost" : "the state index lists it");
            return IRQF_STORE_CORRUPT;
        }
        return IRQF_STORE_ABSENT;
    default:
        return IRQF_STORE_CORRUPT;
    }
}

static bool st_save(void *ctx, const char *name, const irqf_rec_t *r)
{
    irqf_svcd_t *s = ctx;
    char p[256];
    rec_path(ctx, name, p, sizeof p);
    /* Written BEFORE the reply that announces the new state: an acknowledged
     * quarantine/latch is on disk (fsync + rename + directory fsync). The cost
     * is paid inside the single receive loop and is measured here. */
    uint64_t t0 = irqf_qnx_now_ns();
    bool ok = irqf_mirror_save(p, r);
    uint64_t dt = irqf_qnx_now_ns() - t0;
    s->persist_writes++;
    s->persist_ns_total += dt;
    if (dt > s->persist_ns_max) {
        s->persist_ns_max = dt;
    }
    if (!ok) {
        fprintf(stderr, "irqf-svcd: warning: cannot save %s: %s\n", p, strerror(errno));
    } else if (!irqf_sidx_add(&s->idx, name)) {
        fprintf(stderr, "irqf-svcd: warning: cannot add '%s' to the state index\n", name);
    }
    return ok;
}

static void st_notify(void *ctx, uint32_t handle)
{
    irqf_svcd_t *s = ctx;
    uint32_t i = irqf_reg_handle_idx(handle);
    if (i < IRQF_REG_MAX && s->notify[i].armed) {
        if (MsgDeliverEvent(s->notify[i].rcvid, &s->notify[i].ev) == -1) {
            s->notify[i].armed = false;     /* client gone or event revoked */
            s->notify_failed++;
        } else {
            s->notifies_sent++;
        }
    }
}

/* Fault history -> log. Every integration fault is logged; routine entries
 * (registration, health, probing, heartbeat resumed) only with -v. */
static void st_hist(void *ctx, uint32_t handle, const char *name, const irqf_hist_t *e)
{
    irqf_svcd_t *s = ctx;
    s->hist_events++;
    bool routine = e->kind == IRQF_H_REGISTERED || e->kind == IRQF_H_HEALTH || e->kind == IRQF_H_PROBING ||
                   e->kind == IRQF_H_HEARTBEAT_RESUMED;
    if (s->cfg.verbose || !routine) {
        fprintf(stderr, "irqf-svcd: [%s 0x%x] %s state=%s reason=%s detail=0x%x\n", name, handle,
                irqf_hist_str(e->kind), irqf_state_str(e->state), irqf_reason_str(e->reason), e->detail);
    }
}

static void rearm(irqf_svcd_t *s)
{
    uint64_t d = irqf_reg_next_deadline(&s->reg);
    struct itimerspec it;
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec = (time_t)(d / 1000000000ull);
    it.it_value.tv_nsec = (long)(d % 1000000000ull);
    if (it.it_value.tv_sec == 0 && it.it_value.tv_nsec == 0) {
        it.it_value.tv_nsec = 1;
    }
    (void)timer_settime(s->tid, TIMER_ABSTIME, &it, NULL);
}

/* ---- public ------------------------------------------------------------- */
int irqf_svc_init(irqf_svcd_t *s, const irqf_svc_cfg_t *cfg)
{
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    if (s->cfg.name == NULL) {
        s->cfg.name = IRQF_SVC_DEFAULT_NAME;
    }
    if (s->cfg.state_dir == NULL) {
        fprintf(stderr, "irqf-svcd: a state directory is required\n");
        return -1;
    }
    irqf_qnx_caps_t caps;
    irqf_qnx_caps_probe(&caps);
    char why[256];
    if (!irqf_qnx_require(&caps, IRQF_QNEED_SERVICE, why, sizeof why)) {
        fprintf(stderr, "irqf-svcd: QNX capabilities %s not starting\n", why);
        return -1;
    }
    if (mkdir(s->cfg.state_dir, 0700) != 0 && errno != EEXIST) {
        fprintf(stderr, "irqf-svcd: state directory %s: %s\n", s->cfg.state_dir, strerror(errno));
        return -1;
    }
    /* One instance per name: a second service would split the registrations
     * (and their fault records) between two registries. */
    int probe = name_open(s->cfg.name, 0);
    if (probe != -1) {
        name_close(probe);
        fprintf(stderr, "irqf-svcd: '%s' is already served by another instance: not starting\n", s->cfg.name);
        return -1;
    }
    char msg[300];
    if (!irqf_sidx_load(&s->idx, s->cfg.state_dir, s->cfg.strict_state, msg, sizeof msg)) {
        fprintf(stderr, "irqf-svcd: %s\n", msg);
        return -1;
    }
    if (msg[0] != '\0') {
        fprintf(stderr, "irqf-svcd: %s\n", msg);
    }
    s->stat_cc = calloc(IRQF_SVC_STAT_RING, sizeof *s->stat_cc);
    s->att = name_attach(NULL, s->cfg.name, 0);
    if (s->att == NULL) {
        fprintf(stderr, "irqf-svcd: name_attach(%s): %s\n", s->cfg.name, strerror(errno));
        return -1;
    }
    s->coid = ConnectAttach(0, 0, s->att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, s->coid, SIGEV_PULSE_PRIO_INHERIT, CODE_TICK, 0);
    if (s->coid == -1 || timer_create(CLOCK_MONOTONIC, &ev, &s->tid) == -1) {
        fprintf(stderr, "irqf-svcd: timer: %s\n", strerror(errno));
        name_detach(s->att, 0);
        return -1;
    }
    irqf_reg_env_t env = { st_load, st_save, st_notify, s, st_hist };
    irqf_reg_init(&s->reg, cfg->scaps, &env, cfg->ncpu, cfg->cap_ppm, irqf_qnx_now_ns());
    s->reg.os_version = (uint32_t)_NTO_VERSION;
    /* Instance number: handles of a previous instance become stale (restart). */
    uint64_t cc = ClockCycles() ^ irqf_qnx_now_ns();
    irqf_reg_seed(&s->reg, (uint32_t)(cc ^ (cc >> 32)) ^ ((uint32_t)getpid() << 8));
    if ((cfg->scaps & IRQF_SCAP_CPU_BUDGET) && !(s->reg.scaps & IRQF_SCAP_CPU_BUDGET)) {
        fprintf(stderr, "irqf-svcd: CPU budget requested without a valid ncpu/cap: not offered\n");
    }
    return 0;
}

void irqf_svc_stop(irqf_svcd_t *s)
{
    (void)MsgSendPulse(s->coid, -1, CODE_STOP, 0);
}

void irqf_svc_fini(irqf_svcd_t *s)
{
    timer_delete(s->tid);
    ConnectDetach(s->coid);
    name_detach(s->att, 0);
    free(s->stat_cc);
    s->stat_cc = NULL;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

void irqf_svc_stats(const irqf_svcd_t *s, irqf_svc_stats_t *o)
{
    memset(o, 0, sizeof *o);
    uint32_t n = s->stat_n < IRQF_SVC_STAT_RING ? s->stat_n : IRQF_SVC_STAT_RING;
    if (s->stat_cc == NULL || n == 0u) {
        return;
    }
    uint32_t *v = malloc(n * sizeof *v);
    if (v == NULL) {
        return;
    }
    memcpy(v, s->stat_cc, n * sizeof *v);
    qsort(v, n, sizeof *v, cmp_u32);
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
#define NS(c) ((uint64_t)(c) * 1000000000ull / cps)
    o->n = n;
    o->min = NS(v[0]);
    o->p50 = NS(v[(n - 1u) / 2u]);
    o->p95 = NS(v[(uint32_t)((uint64_t)(n - 1u) * 95u / 100u)]);
    o->p99 = NS(v[(uint32_t)((uint64_t)(n - 1u) * 99u / 100u)]);
    o->max = NS(v[n - 1u]);
#undef NS
    free(v);
}

static bool owns(const irqf_svcd_t *s, uint64_t caller, uint32_t h)
{
    uint32_t i = irqf_reg_handle_idx(h);
    const irqf_reg_slot_t *x = i < IRQF_REG_MAX ? &s->reg.s[i] : NULL;
    return x != NULL && x->used && x->live && x->gen == (h >> 8) && x->owner == caller;
}

static bool is_root(int scoid)
{
    struct _client_info ci;
    return ConnectClientInfo(scoid, &ci, 0) != -1 && ci.cred.euid == 0;
}

/* Identity of the process behind a connection (API 2). */
static void identity(int scoid, uint32_t *pid, uint32_t *uid)
{
    struct _client_info ci;
    if (ConnectClientInfo(scoid, &ci, 0) != -1) {
        *pid = (uint32_t)ci.pid;
        *uid = (uint32_t)ci.cred.euid;
    } else {
        *pid = 0u;
        *uid = IRQF_UID_UNKNOWN;
    }
}

static uint32_t pending_of(const irqf_svcd_t *s, uint32_t h)
{
    uint32_t i = irqf_reg_handle_idx(h);
    return (i < IRQF_REG_MAX && s->reg.s[i].used && s->reg.s[i].gen == (h >> 8)) ? s->reg.s[i].qn : 0u;
}

typedef union {
    uint16_t type;
    struct _pulse pulse;
    irqf_msg_hdr_t h;
    irqf_msg_register_t reg;
    irqf_msg_lookup_t lk;
    irqf_msg_notify_t nt;
} svc_msg_t;

static void reply(rcvid_t rcvid, int st, uint32_t dir, uint32_t pend, const void *data, size_t n, uint32_t count)
{
    irqf_msg_rep_t r = { st, dir, pend, count };
    iov_t iov[2];
    SETIOV(&iov[0], &r, sizeof r);
    SETIOV(&iov[1], (void *)(uintptr_t)data, n);   /* iov_t is not const; the data is only read */
    (void)MsgReplyv(rcvid, EOK, iov, data != NULL ? 2 : 1);
}

int irqf_svc_serve(irqf_svcd_t *s)
{
    static irqf_reg_tele_t list[IRQF_REG_MAX];
    int running = 1;
    rearm(s);
    while (running) {
        svc_msg_t m;
        struct _msg_info info;
        rcvid_t rcvid = MsgReceive(s->att->chid, &m, sizeof m, &info);
        uint64_t cc0 = ClockCycles();
        uint64_t now = irqf_qnx_now_ns();
        if (rcvid == -1) {
            if (errno == EINTR) {
                continue;
            }
            perror("irqf-svcd: MsgReceive");
            return -1;
        }
        if (rcvid == 0) {
            switch (m.pulse.code) {
            case _PULSE_CODE_DISCONNECT:
                s->disconnects++;
                irqf_reg_owner_gone(&s->reg, (uint64_t)m.pulse.scoid, now);
                for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
                    if (!s->reg.s[i].used || !s->reg.s[i].live) {
                        s->notify[i].armed = false;
                    }
                }
                ConnectDetach(m.pulse.scoid);
                break;
            case CODE_TICK:
                irqf_reg_tick(&s->reg, now);
                break;
            case CODE_STOP:
                running = 0;
                break;
            default:
                break;
            }
            rearm(s);
            continue;
        }
        if (m.type == _IO_CONNECT) {               /* name_open() */
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (m.type > _IO_BASE && m.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        if (m.type != IRQF_MSG_TYPE || info.msglen < (ssize_t)sizeof(irqf_msg_hdr_t)) {
            MsgError(rcvid, EINVAL);
            continue;
        }
        s->msgs++;
        uint64_t caller = (uint64_t)info.scoid;
        uint32_t h = m.h.handle;
        int st;
        switch (m.h.op) {
        case IRQF_OP_INFO: {
            irqf_svc_info_t inf;
            irqf_reg_info(&s->reg, &inf);
            reply(rcvid, IRQF_OK, 0u, 0u, &inf, sizeof inf, 0u);
            break;
        }
        case IRQF_OP_REGISTER: {
            irqf_reg_rep_t rr;
            if (info.msglen < (ssize_t)sizeof(irqf_msg_register_t)) {
                MsgError(rcvid, EINVAL);
                break;
            }
            uint32_t pid, uid;
            identity(info.scoid, &pid, &uid);
            st = irqf_reg_register_id(&s->reg, caller, pid, uid, &m.reg.req, now, &rr);
            if (st == IRQF_OK) {
                s->notify[irqf_reg_handle_idx(rr.handle)].armed = false;
            }
            if (s->cfg.verbose) {
                fprintf(stderr, "irqf-svcd: register '%.*s' mode %u dcaps 0x%x by scoid %d -> %d\n",
                        (int)IRQF_NAME_MAX, m.reg.req.name, m.reg.req.mode, m.reg.req.dcaps, info.scoid, st);
            }
            reply(rcvid, st, 0u, 0u, &rr, sizeof rr, 0u);
            break;
        }
        case IRQF_OP_UNREGISTER:
            st = irqf_reg_unregister(&s->reg, caller, h);
            if (st == IRQF_OK) {
                s->notify[irqf_reg_handle_idx(h)].armed = false;
            }
            reply(rcvid, st, 0u, 0u, NULL, 0u, 0u);
            break;
        case IRQF_OP_EVENT:
            st = irqf_reg_event(&s->reg, caller, h, now);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_SERVICE_DONE:
            st = irqf_reg_service_done(&s->reg, caller, h, now, m.h.b, m.h.a);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_PROBE_DONE:
            st = irqf_reg_probe_done(&s->reg, caller, h, now, m.h.b != 0u);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_FAULT:
            st = irqf_reg_fault(&s->reg, caller, h, now, m.h.b, m.h.c != 0u);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_HEALTH:
            st = irqf_reg_health(&s->reg, caller, h, now, m.h.b, m.h.c);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_QUARANTINE:
        case IRQF_OP_RECOVER: {
            uint64_t who = caller;
            if (!owns(s, caller, h) && is_root(info.scoid)) {
                who = IRQF_CALLER_OPERATOR;        /* root may act on any registration */
            }
            st = m.h.op == IRQF_OP_QUARANTINE ? irqf_reg_quarantine(&s->reg, who, h, now, m.h.c != 0u)
                                              : irqf_reg_recover(&s->reg, who, h, now);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        }
        case IRQF_OP_POLL:
            st = irqf_reg_poll(&s->reg, caller, h);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_TELE: {
            irqf_reg_tele_t t;
            st = irqf_reg_tele(&s->reg, h, now, &t);
            reply(rcvid, st, 0u, 0u, st == IRQF_OK ? &t : NULL, st == IRQF_OK ? sizeof t : 0u, 0u);
            break;
        }
        case IRQF_OP_LOOKUP: {
            uint32_t lh = 0u;
            if (info.msglen < (ssize_t)sizeof(irqf_msg_lookup_t)) {
                MsgError(rcvid, EINVAL);
                break;
            }
            m.lk.name[IRQF_NAME_MAX - 1u] = '\0';
            st = irqf_reg_lookup(&s->reg, m.lk.name, &lh);
            reply(rcvid, st, lh, 0u, NULL, 0u, 0u);
            break;
        }
        case IRQF_OP_NOTIFY:
            if (info.msglen < (ssize_t)sizeof(irqf_msg_notify_t)) {
                MsgError(rcvid, EINVAL);
                break;
            }
            if (!owns(s, caller, h)) {
                reply(rcvid, IRQF_E_PERM, 0u, 0u, NULL, 0u, 0u);
                break;
            }
            if (!(s->reg.scaps & IRQF_SCAP_NOTIFY)) {
                reply(rcvid, IRQF_E_NOTSUP, 0u, 0u, NULL, 0u, 0u);
                break;
            }
            s->notify[irqf_reg_handle_idx(h)].rcvid = rcvid;
            s->notify[irqf_reg_handle_idx(h)].ev = m.nt.ev;
            s->notify[irqf_reg_handle_idx(h)].armed = true;
            reply(rcvid, IRQF_OK, 0u, pending_of(s, h), NULL, 0u, 0u);
            if (pending_of(s, h) != 0u) {
                st_notify(s, h);                   /* something is already waiting */
            }
            break;
        case IRQF_OP_LIST: {
            uint32_t n = 0u;
            for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
                if (s->reg.s[i].used) {
                    (void)irqf_reg_tele(&s->reg, (s->reg.s[i].gen << 8) | i, now, &list[n++]);
                }
            }
            reply(rcvid, IRQF_OK, 0u, 0u, n ? list : NULL, n * sizeof list[0], n);
            break;
        }
        case IRQF_OP_HEARTBEAT:
            st = irqf_reg_heartbeat(&s->reg, caller, h, now);
            reply(rcvid, st < 0 ? st : IRQF_OK, 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_DIRECTIVE_FAILED:
            st = irqf_reg_directive_failed(&s->reg, caller, h, now, m.h.b, m.h.c);
            reply(rcvid, st < 0 ? st : IRQF_OK, st > 0 ? (uint32_t)st : 0u, pending_of(s, h), NULL, 0u, 0u);
            break;
        case IRQF_OP_HISTORY: {
            irqf_hist_t hb[IRQF_HIST_MAX];
            uint32_t n = 0u;
            st = irqf_reg_history(&s->reg, h, hb, IRQF_HIST_MAX, &n);
            reply(rcvid, st, 0u, 0u, (st == IRQF_OK && n) ? hb : NULL, n * sizeof hb[0], n);
            break;
        }
        default:
            reply(rcvid, IRQF_E_INVAL, 0u, 0u, NULL, 0u, 0u);
            break;
        }
        rearm(s);
        if (s->stat_cc != NULL) {   /* receive -> reply sent (incl. any record fsync) */
            uint64_t d = ClockCycles() - cc0;
            s->stat_cc[s->stat_n % IRQF_SVC_STAT_RING] = d > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)d;
            s->stat_n++;
        }
    }
    return 0;
}
