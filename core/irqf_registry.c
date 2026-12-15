/* irqf_registry.c - see irqf_registry.h. Portable C11, no OS calls. */
#include <string.h>
#include "irqf_registry.h"

/* ---- helpers ------------------------------------------------------------- */

static irqf_reg_slot_t *slot_of(irqf_registry_t *r, uint32_t h)
{
    uint32_t i = irqf_reg_handle_idx(h);
    if (i >= IRQF_REG_MAX || !r->s[i].used || r->s[i].gen != (h >> 8)) {
        return NULL;
    }
    return &r->s[i];
}

static const irqf_reg_slot_t *cslot_of(const irqf_registry_t *r, uint32_t h)
{
    uint32_t i = irqf_reg_handle_idx(h);
    if (i >= IRQF_REG_MAX || !r->s[i].used || r->s[i].gen != (h >> 8)) {
        return NULL;
    }
    return &r->s[i];
}

static uint32_t handle_of(const irqf_registry_t *r, const irqf_reg_slot_t *s)
{
    return (s->gen << 8) | (uint32_t)(s - r->s);
}

/* An owned slot for a mutating driver call, or an error code. */
static int own(irqf_registry_t *r, uint64_t caller, uint32_t h, irqf_reg_slot_t **out)
{
    irqf_reg_slot_t *s = slot_of(r, h);
    if (s == NULL) {
        return IRQF_E_NOENT;
    }
    if (!s->live || s->owner != caller) {
        return IRQF_E_PERM;
    }
    *out = s;
    return IRQF_OK;
}

static bool name_ok(const char *n)
{
    size_t len = 0u;
    while (len < IRQF_NAME_MAX && n[len] != '\0') {
        len++;                        /* strnlen is POSIX, not ISO C11 */
    }
    if (len == 0u || len >= IRQF_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

/* FSM action flags -> driver directives, filtered by what the driver can do. */
static uint32_t to_directives(const irqf_reg_slot_t *s, uint32_t f)
{
    uint32_t d = 0u;
    if ((f & IRQF_A_MASK) && (s->dcaps & IRQF_DCAP_MASK_LINE)) {
        d |= IRQF_D_MASK;
    }
    if ((f & IRQF_A_SOURCE_OFF) && (s->dcaps & IRQF_DCAP_SOURCE_CTL)) {
        d |= IRQF_D_SOURCE_OFF;
    }
    if (f & IRQF_A_PROBE) {
        d |= IRQF_D_PROBE;
    }
    if (f & IRQF_A_SERVICE) {
        d |= IRQF_D_SERVICE;
    }
    if ((f & IRQF_A_SOURCE_ON) && (s->dcaps & IRQF_DCAP_SOURCE_CTL)) {
        d |= IRQF_D_SOURCE_ON;
    }
    if ((f & IRQF_A_UNMASK) && (s->dcaps & IRQF_DCAP_MASK_LINE)) {
        d |= IRQF_D_UNMASK;
    }
    return d;
}

/* ---- API 2: fault history ---------------------------------------------- */
static void hist_add(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now, uint32_t kind, uint32_t detail)
{
    irqf_hist_t *e = &s->life.h[s->life.n % IRQF_HIST_MAX];
    e->t_ns = now;
    e->kind = kind;
    e->reason = (uint32_t)s->fsm.last_reason;
    e->state = (uint32_t)s->fsm.state;
    e->detail = detail;
    s->life.n++;
    if (r->env.hist != NULL) {
        r->env.hist(r->env.ctx, handle_of(r, s), s->req.name, e);
    }
}

/* Record state changes that matter to an operator (DEFERRED is a normal,
 * transient admission hold and is not recorded). */
static void note_state(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now)
{
    irqf_state_t st = s->fsm.state;
    if (st == IRQF_DEFERRED || st == s->seen_state) {
        return;
    }
    irqf_state_t was = s->seen_state;
    s->seen_state = st;
    switch (st) {
    case IRQF_QUARANTINED: hist_add(r, s, now, IRQF_H_QUARANTINED, 0u); break;
    case IRQF_LATCHED:     hist_add(r, s, now, IRQF_H_LATCHED, 0u); break;
    case IRQF_PROBING:     hist_add(r, s, now, IRQF_H_PROBING, 0u); break;
    case IRQF_ARMED:
        if (was == IRQF_QUARANTINED || was == IRQF_LATCHED || was == IRQF_PROBING) {
            s->life.recoveries++;
            hist_add(r, s, now, IRQF_H_RECOVERED, (uint32_t)was);
        }
        break;
    default:
        break;
    }
}

static void persist(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now)
{
    irqf_rec_t rec;
    (void)irqf_rec_save(&s->rec, s->fsm.state == IRQF_LATCHED, (uint8_t)s->fsm.last_reason,
                        (uint16_t)s->fsm.strikes, (uint16_t)s->fsm.crashes, now);
    if (r->env.save != NULL && irqf_rec_load(&s->rec, &rec)) {
        (void)r->env.save(r->env.ctx, s->req.name, &rec);
    }
}

/*
 * Carry out the framework side of an FSM action set (persistence; timers are
 * the FSM's own deadline_ns) and return the driver side as directives. A
 * driver without IRQF_DCAP_PROBE cannot probe: the probe is then completed
 * here as 'ok', so the PROBING trial (re-enable, watch for probe_ns) is the
 * test - the same rule as before, without a register-level check.
 */
static uint32_t apply(irqf_registry_t *r, irqf_reg_slot_t *s, irqf_act_t a, uint64_t now)
{
    uint32_t d = 0u;
    for (int guard = 0; a.flags != 0u && guard < 4; guard++) {
        if (a.flags & (IRQF_A_LATCH_SAVE | IRQF_A_LATCH_CLR)) {
            persist(r, s, now);
        }
        uint32_t dd = to_directives(s, a.flags);
        if ((dd & IRQF_D_PROBE) && !(s->dcaps & IRQF_DCAP_PROBE)) {
            d |= dd & ~(uint32_t)IRQF_D_PROBE;
            a = irqf_fsm_on_probe(&s->fsm, now, true);
            continue;
        }
        if (dd & IRQF_D_PROBE) {
            s->probe_pending = true;
        }
        d |= dd;
        break;
    }
    if (d & (IRQF_D_SERVICE | IRQF_D_PROBE)) {
        s->work_since_ns = now;       /* service-timeout reference (API 2) */
    }
    note_state(r, s, now);
    return d;
}

static void enqueue(irqf_registry_t *r, irqf_reg_slot_t *s, uint32_t d)
{
    if (d == 0u) {
        return;
    }
    if (s->qn == IRQF_REG_QLEN) {
        s->dropped++;      /* the driver does not poll: it is reported, not trusted */
        return;
    }
    s->q[(s->qh + s->qn) % IRQF_REG_QLEN] = d;
    s->qn++;
    if (r->env.notify != NULL && (s->dcaps & IRQF_DCAP_NOTIFY)) {
        r->env.notify(r->env.ctx, handle_of(r, s));
    }
}

/* API 2: a driver-reported storm and a device timeout have reasons of their
 * own, so they are never confused with a storm the token bucket detected
 * (DEFER_LIMIT) or with a failed probe. */
static irqf_reason_t fault_reason(uint32_t kind)
{
    switch (kind) {
    case IRQF_FAULT_STORM:    return IRQF_R_DRIVER_STORM;
    case IRQF_FAULT_OPERATOR: return IRQF_R_OPERATOR;
    case IRQF_FAULT_TIMEOUT:  return IRQF_R_DEVICE_TIMEOUT;
    default:                  return IRQF_R_HAL_ERROR;
    }
}

static uint32_t fault_hist_kind(uint64_t caller, uint32_t kind)
{
    if (caller == IRQF_CALLER_OPERATOR || kind == IRQF_FAULT_OPERATOR) {
        return IRQF_H_OPERATOR;
    }
    return kind == IRQF_FAULT_STORM ? IRQF_H_DRIVER_STORM : IRQF_H_DEVICE_FAULT;
}

/* OBSERVED mode: advisory strike (nothing is enforced). */
static uint32_t obs_strike(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now, irqf_reason_t why, bool latch)
{
    irqf_fsm_t *f = &s->fsm;
    if (f->state == IRQF_LATCHED) {
        return 0u;
    }
    f->strikes = latch ? f->cfg.max_strikes : f->strikes + 1u;
    f->last_reason = why;
    f->ctr.quarantines++;
    f->last_transition_ns = now;
    if (f->strikes >= f->cfg.max_strikes) {
        f->state = IRQF_LATCHED;
    } else {
        f->state = IRQF_QUARANTINED;
        s->obs_until_ns = now + f->cfg.backoff_min_ns;
    }
    persist(r, s, now);
    note_state(r, s, now);
    return IRQF_D_ADVISORY | IRQF_D_MASK | IRQF_D_SOURCE_OFF;
}

/* Integration-level fault the service detected itself (API 2): record the
 * cause, then quarantine (or latch). The directives are queued: the driver
 * did not ask, and it may not be running. */
static void contain(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now, uint32_t kind,
                    irqf_reason_t why, bool latch, uint32_t detail)
{
    hist_add(r, s, now, kind, detail);
    uint32_t d;
    if (s->mode == IRQF_MODE_OBSERVED) {
        d = obs_strike(r, s, now, why, latch);
    } else {
        s->probe_pending = false;
        d = apply(r, s, irqf_fsm_on_fault(&s->fsm, now, why, latch), now);
    }
    enqueue(r, s, d);
}

/* Any report from the owner renews its liveness lease. */
static void touch(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now)
{
    s->last_report_ns = now;
    if (s->hb_late) {
        s->hb_late = false;
        hist_add(r, s, now, IRQF_H_HEARTBEAT_RESUMED, 0u);
    }
}

/* own() + lease renewal, for every report of the owner. */
static int own_t(irqf_registry_t *r, uint64_t caller, uint32_t h, uint64_t now, irqf_reg_slot_t **out)
{
    int e = own(r, caller, h, out);
    if (e == IRQF_OK) {
        touch(r, *out, now);
    }
    return e;
}

/* A report that breaks the protocol; IRQF_PROTO_LIMIT in a row quarantine. */
static int violation(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now)
{
    s->proto_violations++;
    if (++s->proto_run >= IRQF_PROTO_LIMIT) {
        s->proto_run = 0u;
        contain(r, s, now, IRQF_H_CONTRACT, IRQF_R_CONTRACT, false, 0u);
    }
    return IRQF_E_PROTO;
}

/* ---- public ------------------------------------------------------------- */

void irqf_reg_init(irqf_registry_t *r, uint32_t scaps, const irqf_reg_env_t *env,
                   uint32_t ncpu, uint32_t cap_ppm, uint64_t now_ns)
{
    memset(r, 0, sizeof *r);
    r->scaps = scaps & IRQF_SCAP_KNOWN;
    if (env != NULL) {
        r->env = *env;
    }
    if ((r->scaps & IRQF_SCAP_CPU_BUDGET) && ncpu > 0u && ncpu <= IRQF_LEDGER_MAX_CPUS && cap_ppm > 0u) {
        irqf_ledger_init(&r->ledger, ncpu, cap_ppm);
        r->ledger_on = true;
    } else {
        r->scaps &= ~(uint32_t)IRQF_SCAP_CPU_BUDGET;   /* not offered if not configured */
    }
    if (r->env.notify == NULL) {
        r->scaps &= ~(uint32_t)IRQF_SCAP_NOTIFY;
    }
    r->next_sentinel_ns = now_ns + IRQF_SENTINEL_NS;
}

static void make_cfg(const irqf_reg_req_t *q, irqf_cfg_t *c)
{
    irqf_cfg_defaults(c);
    if (q->tau_ns)         c->tau_ns = q->tau_ns;
    if (q->burst)          c->burst = q->burst;
    if (q->k_defer)        c->k_defer = q->k_defer;
    if (q->hold_window_ns) c->hold_window_ns = q->hold_window_ns;
    if (q->stuck_limit)    c->stuck_limit = q->stuck_limit;
    if (q->max_strikes)    c->max_strikes = q->max_strikes;
    if (q->backoff_min_ns) c->backoff_min_ns = q->backoff_min_ns;
    if (q->backoff_max_ns) c->backoff_max_ns = q->backoff_max_ns;
    if (q->probe_ns)       c->probe_ns = q->probe_ns;
}

int irqf_reg_register(irqf_registry_t *r, uint64_t caller, const irqf_reg_req_t *req,
                      uint64_t now_ns, irqf_reg_rep_t *rep)
{
    return irqf_reg_register_id(r, caller, 0u, IRQF_UID_UNKNOWN, req, now_ns, rep);
}

void irqf_reg_seed(irqf_registry_t *r, uint32_t seed)
{
    r->instance = seed != 0u ? seed : 1u;
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        if (!r->s[i].used) {
            r->s[i].gen = seed & 0xFFFFFFu;  /* first handle of this instance: gen seed+1 */
        }
    }
}

int irqf_reg_register_id(irqf_registry_t *r, uint64_t caller, uint32_t pid, uint32_t uid,
                         const irqf_reg_req_t *req, uint64_t now_ns, irqf_reg_rep_t *rep)
{
    memset(rep, 0, sizeof *rep);
#define FAIL(e) do { rep->status = (e); return (e); } while (0)
    if (req->api_version != IRQF_API_VERSION) {
        FAIL(IRQF_E_VERSION);
    }
    if (!name_ok(req->name) || (req->flags & ~IRQF_RF_KNOWN) != 0u || req->cls > 2u) {
        FAIL(IRQF_E_INVAL);
    }
    /* Capability negotiation: unknown bits and unoffered services are refused. */
    if ((req->dcaps & ~IRQF_DCAP_KNOWN) != 0u || (req->want_scaps & ~IRQF_SCAP_KNOWN) != 0u) {
        FAIL(IRQF_E_NOTSUP);
    }
    if ((req->want_scaps & ~r->scaps) != 0u) {
        FAIL(IRQF_E_NOTSUP);
    }
    uint32_t mode = req->mode;
    if (mode == IRQF_MODE_OWNED) {
        FAIL(IRQF_E_NOTSUP);          /* the service never takes over a driver's interrupt */
    }
    if (mode != IRQF_MODE_DRIVER_MANAGED && mode != IRQF_MODE_OBSERVED) {
        FAIL(IRQF_E_INVAL);
    }
    if (mode == IRQF_MODE_DRIVER_MANAGED) {
        bool contain = (req->dcaps & (IRQF_DCAP_MASK_LINE | IRQF_DCAP_SOURCE_CTL)) != 0u;
        bool report  = (req->dcaps & (IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION)) ==
                       (IRQF_DCAP_SVC_REPORT | IRQF_DCAP_ADMISSION);
        if (!contain || !report) {
            if (!(req->flags & IRQF_RF_ALLOW_DEGRADE)) {
                FAIL(IRQF_E_NOTSUP);  /* cannot enforce: refuse rather than pretend */
            }
            mode = IRQF_MODE_OBSERVED;
        }
    }
    if (mode == IRQF_MODE_OBSERVED &&
        (req->want_scaps & (IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE)) != 0u) {
        FAIL(IRQF_E_NOTSUP);          /* enforcement wanted but not possible */
    }
    /* Liveness (API 2): offered only with IRQF_SCAP_HEALTH; a lease needs a
     * driver that declares it can keep one. */
    if (req->heartbeat_ns != 0u || req->svc_timeout_ns != 0u) {
        if (!(r->scaps & IRQF_SCAP_HEALTH)) {
            FAIL(IRQF_E_NOTSUP);
        }
        if ((req->heartbeat_ns != 0u && req->heartbeat_ns < IRQF_LIVENESS_MIN_NS) ||
            (req->svc_timeout_ns != 0u && req->svc_timeout_ns < IRQF_LIVENESS_MIN_NS) ||
            (req->heartbeat_ns != 0u && !(req->dcaps & IRQF_DCAP_HEARTBEAT))) {
            FAIL(IRQF_E_INVAL);
        }
    }
    irqf_cfg_t cfg;
    make_cfg(req, &cfg);
    if (cfg.tau_ns == 0u || cfg.burst == 0u || cfg.k_defer == 0u || cfg.max_strikes == 0u ||
        cfg.backoff_min_ns == 0u || cfg.backoff_max_ns < cfg.backoff_min_ns) {
        FAIL(IRQF_E_INVAL);
    }

    /* Same name: a live owner keeps it; a dead owner's slot is adopted. */
    irqf_reg_slot_t *s = NULL;
    uint32_t h0;
    bool adopt = false;
    if (irqf_reg_lookup(r, req->name, &h0) == IRQF_OK) {
        s = &r->s[irqf_reg_handle_idx(h0)];
        if (s->live) {
            FAIL(IRQF_E_EXIST);
        }
        if (s->owner_uid != IRQF_UID_UNKNOWN && uid != IRQF_UID_UNKNOWN && uid != 0u && uid != s->owner_uid) {
            FAIL(IRQF_E_PERM);        /* identity: only the same user (or root) takes over a dead registration */
        }
        adopt = true;
    }
    if (s == NULL) {
        for (uint32_t i = 0; i < IRQF_REG_MAX && s == NULL; i++) {
            if (!r->s[i].used) {
                s = &r->s[i];
            }
        }
        for (uint32_t i = 0; i < IRQF_REG_MAX && s == NULL; i++) {
            if (!r->s[i].live) {
                s = &r->s[i];     /* evict a dead registration; its record stays in the store */
            }
        }
        if (s == NULL) {
            FAIL(IRQF_E_NOSPC);
        }
    }

    /* Per-CPU budget admission before anything can generate load (I2). */
    uint32_t lid = 0u;
    if (req->want_scaps & IRQF_SCAP_CPU_BUDGET) {
        if (req->cpu >= r->ledger.ncpu || req->cost_ns == 0u) {
            FAIL(IRQF_E_INVAL);
        }
        lid = irqf_ledger_admit(&r->ledger, req->cpu, (irqf_class_t)req->cls, req->cost_ns,
                                cfg.tau_ns, cfg.tau_ns);
        if (lid == 0u) {
            FAIL(IRQF_E_BUDGET);
        }
    }

    /* Restore the persistent record (fail safe: corrupt -> LATCHED). */
    uint32_t strikes = 0u, crashes = 0u;
    bool latched = false;
    irqf_reason_t why = IRQF_R_NONE;
    if (adopt) {
        strikes = s->fsm.strikes;
        crashes = s->fsm.crashes;
        latched = s->fsm.state == IRQF_LATCHED;
        why = s->fsm.last_reason;
    } else if (r->env.load != NULL) {
        irqf_rec_t rec;
        irqf_store_st_t st = r->env.load(r->env.ctx, req->name, &rec);
        if (st == IRQF_STORE_OK && irqf_rec_valid(&rec)) {
            strikes = rec.strikes;
            crashes = rec.crashes;
            latched = rec.latched != 0u;
            why = (irqf_reason_t)rec.reason;
        } else if (st != IRQF_STORE_ABSENT) {
            latched = true;
            why = IRQF_R_RECORD_CORRUPT;
        }
    }

    uint32_t gen = (s->gen + 1u) & 0xFFFFFFu;
    irqf_region_t keep_rec = s->rec;
    uint64_t keep_dropped = s->dropped;
    irqf_reg_life_t keep_life = s->life;
    memset(s, 0, sizeof *s);
    s->used = true;
    s->live = true;
    s->gen = gen == 0u ? 1u : gen;
    s->owner = caller;
    s->owner_pid = pid;
    s->owner_uid = uid;
    s->req = *req;
    s->req.name[IRQF_NAME_MAX - 1u] = '\0';
    s->mode = mode;
    s->dcaps = req->dcaps;
    if (req->heartbeat_ns == 0u) {
        s->dcaps &= ~(uint32_t)IRQF_DCAP_HEARTBEAT;   /* declared but no lease asked: not used */
    }
    s->ledger_id = lid;
    s->last_report_ns = now_ns;
    if (adopt) {
        s->rec = keep_rec;
        s->dropped = keep_dropped;
        s->life = keep_life;
    }
    s->life.registrations++;
    s->scaps = r->scaps & (IRQF_SCAP_ACCOUNTING | IRQF_SCAP_TELEMETRY | IRQF_SCAP_LATCH | IRQF_SCAP_HEALTH);
    if (mode == IRQF_MODE_DRIVER_MANAGED) {
        s->scaps |= r->scaps & (IRQF_SCAP_ADMISSION | IRQF_SCAP_QUARANTINE);
    }
    if (s->dcaps & IRQF_DCAP_NOTIFY) {
        s->scaps |= r->scaps & IRQF_SCAP_NOTIFY;
    }
    if (lid != 0u) {
        s->scaps |= IRQF_SCAP_CPU_BUDGET;
    }

    irqf_act_t a = irqf_fsm_start(&s->fsm, &cfg, now_ns, strikes, crashes, latched);
    if (latched && why != IRQF_R_NONE) {
        s->fsm.last_reason = why;
    }
    (void)irqf_bucket_init(&s->obs_bucket, cfg.tau_ns, cfg.burst, now_ns);
    s->seen_state = s->fsm.state;
    hist_add(r, s, now_ns, IRQF_H_REGISTERED, adopt ? 1u : 0u);
    uint32_t d = 0u;
    if (mode == IRQF_MODE_DRIVER_MANAGED) {
        d = apply(r, s, a, now_ns);
    } else if (a.flags & IRQF_A_LATCH_SAVE) {
        persist(r, s, now_ns);
    }
    if (why == IRQF_R_RECORD_CORRUPT) {
        persist(r, s, now_ns);      /* replace the corrupt record with a valid LATCHED one */
    }
    rep->status = IRQF_OK;
    rep->handle = handle_of(r, s);
    rep->mode = mode;
    rep->dcaps = s->dcaps;
    rep->scaps = s->scaps;
    rep->state = (uint32_t)s->fsm.state;
    rep->directives = d;
    rep->reason = (uint32_t)s->fsm.last_reason;
    return IRQF_OK;
#undef FAIL
}

int irqf_reg_unregister(irqf_registry_t *r, uint64_t caller, uint32_t handle)
{
    irqf_reg_slot_t *s;
    int e = own(r, caller, handle, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (s->ledger_id != 0u && r->ledger_on) {
        (void)irqf_ledger_release(&r->ledger, s->ledger_id);
    }
    persist(r, s, s->fsm.last_transition_ns);   /* keep strikes/latch for the next registration */
    memset(s->q, 0, sizeof s->q);
    uint32_t gen = s->gen;
    memset(s, 0, sizeof *s);
    s->gen = gen;                               /* old handles stay stale */
    return IRQF_OK;
}

int irqf_reg_event(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (s->mode == IRQF_MODE_OBSERVED) {
        irqf_fsm_t *f = &s->fsm;
        f->ctr.irqs++;
        if (irqf_bucket_take(&s->obs_bucket, now_ns)) {
            f->ctr.passes++;
            return 0;
        }
        f->ctr.holds++;
        s->unadmitted++;
        if (s->obs_holds == 0u || now_ns - s->obs_win_ns > f->cfg.hold_window_ns) {
            s->obs_win_ns = now_ns;
            s->obs_holds = 0u;
        }
        if (++s->obs_holds >= f->cfg.k_defer && f->state == IRQF_ARMED) {
            s->obs_holds = 0u;
            return (int)obs_strike(r, s, now_ns, IRQF_R_DEFER_LIMIT, false);
        }
        return 0;
    }
    return (int)apply(r, s, irqf_fsm_on_irq(&s->fsm, now_ns), now_ns);
}

int irqf_reg_service_done(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                          uint64_t now_ns, uint32_t result, uint64_t dur_ns)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (result > IRQF_SVC_RES_HAL_ERROR) {
        return IRQF_E_INVAL;
    }
    s->svc_reports++;
    s->svc_ns_total += dur_ns;
    if (dur_ns > s->svc_ns_max) {
        s->svc_ns_max = dur_ns;
    }
    if (s->req.cost_ns != 0u && dur_ns > s->req.cost_ns) {
        s->over_cost++;
    }
    if (s->mode == IRQF_MODE_OBSERVED) {
        if (result == IRQF_SVC_RES_HAL_ERROR) {
            return (int)obs_strike(r, s, now_ns, IRQF_R_HAL_ERROR, false);
        }
        return 0;
    }
    if (!s->fsm.in_service) {
        if (s->late_svc) {            /* its directive timed out: accounted, not a violation */
            s->late_svc = false;
            s->life.late_reports++;
            hist_add(r, s, now_ns, IRQF_H_LATE_REPORT, IRQF_D_SERVICE);
            return 0;
        }
        return violation(r, s, now_ns);   /* no SERVICE directive outstanding */
    }
    s->proto_run = 0u;
    return (int)apply(r, s, irqf_fsm_on_serviced(&s->fsm, now_ns, (irqf_svc_t)result), now_ns);
}

int irqf_reg_probe_done(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                        uint64_t now_ns, bool ok)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (s->mode != IRQF_MODE_DRIVER_MANAGED || !s->probe_pending) {
        if (s->late_probe) {
            s->late_probe = false;
            s->life.late_reports++;
            hist_add(r, s, now_ns, IRQF_H_LATE_REPORT, IRQF_D_PROBE);
            return 0;
        }
        return violation(r, s, now_ns);
    }
    s->proto_run = 0u;
    s->probe_pending = false;
    return (int)apply(r, s, irqf_fsm_on_probe(&s->fsm, now_ns, ok), now_ns);
}

int irqf_reg_fault(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                   uint64_t now_ns, uint32_t kind, bool latch)
{
    irqf_reg_slot_t *s = NULL;
    int e;
    if (caller == IRQF_CALLER_OPERATOR) {
        s = slot_of(r, handle);
        e = s != NULL ? IRQF_OK : IRQF_E_NOENT;
    } else {
        e = own_t(r, caller, handle, now_ns, &s);
    }
    if (e != IRQF_OK) {
        return e;
    }
    if (kind < IRQF_FAULT_HAL || kind > IRQF_FAULT_OPERATOR) {
        return IRQF_E_INVAL;
    }
    s->faults++;
    hist_add(r, s, now_ns, fault_hist_kind(caller, kind), kind == IRQF_FAULT_OPERATOR ? 1u : kind);
    if (s->mode == IRQF_MODE_OBSERVED) {
        return (int)obs_strike(r, s, now_ns, fault_reason(kind), latch);
    }
    s->probe_pending = false;
    uint32_t d = apply(r, s, irqf_fsm_on_fault(&s->fsm, now_ns, fault_reason(kind), latch), now_ns);
    if (caller == IRQF_CALLER_OPERATOR || !s->live) {
        enqueue(r, s, d);             /* the driver did not ask: deliver asynchronously */
        return 0;
    }
    return (int)d;
}

int irqf_reg_health(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                    uint64_t now_ns, uint32_t health, uint32_t code)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (health > IRQF_HEALTH_FAILED) {
        return IRQF_E_INVAL;          /* DEAD is set by the service only */
    }
    if (health != s->health) {
        hist_add(r, s, now_ns, IRQF_H_HEALTH, health);
    }
    s->health = health;
    s->health_code = code;
    if (health == IRQF_HEALTH_FAILED) {
        return irqf_reg_fault(r, caller, handle, now_ns, IRQF_FAULT_HAL, false);
    }
    return 0;
}

int irqf_reg_quarantine(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                        uint64_t now_ns, bool latch)
{
    return irqf_reg_fault(r, caller, handle, now_ns, IRQF_FAULT_OPERATOR, latch);
}

int irqf_reg_recover(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns)
{
    irqf_reg_slot_t *s = NULL;
    int e;
    if (caller == IRQF_CALLER_OPERATOR) {
        s = slot_of(r, handle);
        e = s != NULL ? IRQF_OK : IRQF_E_NOENT;
    } else {
        e = own(r, caller, handle, &s);
    }
    if (e != IRQF_OK) {
        return e;
    }
    if (!s->live) {
        return IRQF_E_STATE;          /* nobody to carry out a probe */
    }
    if (s->mode == IRQF_MODE_OBSERVED) {
        if (s->fsm.state == IRQF_QUARANTINED || s->fsm.state == IRQF_LATCHED) {
            hist_add(r, s, now_ns, IRQF_H_OPERATOR, 2u);
            bool was_latched = s->fsm.state == IRQF_LATCHED;
            s->fsm.state = IRQF_ARMED;
            if (was_latched) {
                s->fsm.strikes = 0u;
                s->fsm.crashes = 0u;
                s->fsm.last_reason = IRQF_R_NONE;
            }
            persist(r, s, now_ns);
            note_state(r, s, now_ns);
        }
        return IRQF_D_ADVISORY;
    }
    if (s->fsm.state != IRQF_QUARANTINED && s->fsm.state != IRQF_LATCHED) {
        return IRQF_E_STATE;
    }
    hist_add(r, s, now_ns, IRQF_H_OPERATOR, 2u);
    s->probe_pending = false;         /* a recover supersedes an unanswered probe */
    uint32_t d = apply(r, s, irqf_fsm_on_recover(&s->fsm, now_ns), now_ns);
    if (caller == IRQF_CALLER_OPERATOR) {
        enqueue(r, s, d);
        return 0;
    }
    return (int)d;
}

int irqf_reg_poll(irqf_registry_t *r, uint64_t caller, uint32_t handle)
{
    irqf_reg_slot_t *s;
    int e = own(r, caller, handle, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (s->qn == 0u) {
        return 0;
    }
    uint32_t d = s->q[s->qh];
    s->qh = (s->qh + 1u) % IRQF_REG_QLEN;
    s->qn--;
    return (int)d;
}

int irqf_reg_heartbeat(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    s->life.heartbeats++;
    return 0;
}

int irqf_reg_directive_failed(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                              uint64_t now_ns, uint32_t dirs, uint32_t code)
{
    irqf_reg_slot_t *s;
    int e = own_t(r, caller, handle, now_ns, &s);
    if (e != IRQF_OK) {
        return e;
    }
    if (dirs == 0u || (dirs & ~(uint32_t)IRQF_D_ALL) != 0u) {
        return IRQF_E_INVAL;
    }
    s->life.directive_failures++;
    s->health_code = code;
    hist_add(r, s, now_ns, IRQF_H_DIRECTIVE_FAILED, dirs);
    if (s->mode == IRQF_MODE_OBSERVED) {
        return 0;                     /* nothing was directed, nothing enforced */
    }
    irqf_act_t a;
    if (dirs & (IRQF_D_MASK | IRQF_D_SOURCE_OFF)) {
        /* The source cannot be contained by its owner: latch (fail safe). */
        s->probe_pending = false;
        a = irqf_fsm_on_fault(&s->fsm, now_ns, IRQF_R_DIRECTIVE_FAILED, true);
    } else if ((dirs & IRQF_D_PROBE) && s->probe_pending) {
        s->probe_pending = false;
        a = irqf_fsm_on_probe(&s->fsm, now_ns, false);
    } else if ((dirs & IRQF_D_SERVICE) && s->fsm.in_service) {
        a = irqf_fsm_on_serviced(&s->fsm, now_ns, IRQF_SVC_HAL_ERROR);
    } else {
        s->probe_pending = false;
        a = irqf_fsm_on_fault(&s->fsm, now_ns, IRQF_R_DIRECTIVE_FAILED, false);
    }
    return (int)apply(r, s, a, now_ns);
}

int irqf_reg_history(const irqf_registry_t *r, uint32_t handle, irqf_hist_t *out,
                     uint32_t max, uint32_t *n)
{
    const irqf_reg_slot_t *s = cslot_of(r, handle);
    if (s == NULL) {
        return IRQF_E_NOENT;
    }
    uint32_t have = s->life.n < IRQF_HIST_MAX ? s->life.n : IRQF_HIST_MAX;
    uint32_t k = have < max ? have : max;
    uint32_t first = s->life.n - k;  /* the newest k entries, oldest first */
    for (uint32_t i = 0; i < k; i++) {
        out[i] = s->life.h[(first + i) % IRQF_HIST_MAX];
    }
    *n = k;
    return IRQF_OK;
}

int irqf_reg_tele(const irqf_registry_t *r, uint32_t handle, uint64_t now_ns, irqf_reg_tele_t *o)
{
    const irqf_reg_slot_t *s = cslot_of(r, handle);
    if (s == NULL) {
        return IRQF_E_NOENT;
    }
    memset(o, 0, sizeof *o);
    memcpy(o->name, s->req.name, IRQF_NAME_MAX);
    o->handle = handle;
    o->mode = s->mode;
    o->state = (uint32_t)s->fsm.state;
    o->reason = (uint32_t)s->fsm.last_reason;
    o->strikes = s->fsm.strikes;
    o->crashes = s->fsm.crashes;
    o->health = s->live ? s->health : (uint32_t)IRQF_HEALTH_DEAD;
    o->health_code = s->health_code;
    o->dcaps = s->dcaps;
    o->scaps = s->scaps;
    o->pending = s->qn;
    o->events = s->fsm.ctr.irqs;
    o->passes = s->fsm.ctr.passes;
    o->holds = s->fsm.ctr.holds;
    o->quarantines = s->fsm.ctr.quarantines;
    o->probes = s->fsm.ctr.probes;
    o->svc_reports = s->svc_reports;
    o->svc_ns_total = s->svc_ns_total;
    o->svc_ns_max = s->svc_ns_max;
    o->over_cost = s->over_cost;
    o->proto_violations = s->proto_violations;
    o->unadmitted = s->unadmitted;
    o->faults = s->faults;
    o->dropped = s->dropped;
    o->t_ns = now_ns;
    o->live = s->live ? 1u : 0u;
    o->owner_pid = s->owner_pid;
    o->owner_uid = s->owner_uid;
    o->hist_n = s->life.n;
    o->heartbeats = s->life.heartbeats;
    o->hb_missed = s->life.hb_missed;
    o->svc_timeouts = s->life.svc_timeouts;
    o->directive_failures = s->life.directive_failures;
    o->disconnects = s->life.disconnects;
    o->recoveries = s->life.recoveries;
    o->registrations = s->life.registrations;
    o->late_reports = s->life.late_reports;
    o->hb_age_ns = (s->live && s->req.heartbeat_ns != 0u && now_ns > s->last_report_ns) ?
                   now_ns - s->last_report_ns : 0u;
    return IRQF_OK;
}

int irqf_reg_lookup(const irqf_registry_t *r, const char *name, uint32_t *handle)
{
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        const irqf_reg_slot_t *s = &r->s[i];
        if (s->used && strncmp(s->req.name, name, IRQF_NAME_MAX) == 0) {
            *handle = handle_of(r, s);
            return IRQF_OK;
        }
    }
    return IRQF_E_NOENT;
}

void irqf_reg_info(const irqf_registry_t *r, irqf_svc_info_t *o)
{
    memset(o, 0, sizeof *o);
    o->api_version = IRQF_API_VERSION;
    o->scaps = r->scaps;
    o->reg_max = IRQF_REG_MAX;
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        o->reg_used += r->s[i].used ? 1u : 0u;
    }
    o->os_version = r->os_version;
    o->sentinel_ms = (uint32_t)(IRQF_SENTINEL_NS / 1000000ull);
    o->instance = r->instance;
}

void irqf_reg_owner_gone(irqf_registry_t *r, uint64_t owner, uint64_t now_ns)
{
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        irqf_reg_slot_t *s = &r->s[i];
        if (!s->used || !s->live || s->owner != owner) {
            continue;
        }
        /* The service sees only the connection go away. Holding SERVICE or
         * PROBE at that moment is device evidence (a crash while touching the
         * device); otherwise it is recorded as a disconnect. */
        bool crash = s->mode == IRQF_MODE_DRIVER_MANAGED && (s->fsm.in_service || s->probe_pending);
        s->life.disconnects++;
        hist_add(r, s, now_ns, crash ? IRQF_H_DRIVER_CRASH : IRQF_H_DISCONNECT, 0u);
        s->live = false;
        s->qn = 0u;
        s->qh = 0u;
        if (s->ledger_id != 0u && r->ledger_on) {
            (void)irqf_ledger_release(&r->ledger, s->ledger_id);
            s->ledger_id = 0u;
        }
        if (s->mode == IRQF_MODE_DRIVER_MANAGED && (s->fsm.in_service || s->probe_pending)) {
            /* I1: died while touching the device -> device evidence */
            s->fsm.crashes++;
            s->probe_pending = false;
            s->fsm.in_service = false;
            bool latch = s->fsm.crashes >= s->fsm.cfg.crash_limit;
            irqf_act_t a = irqf_fsm_on_fault(&s->fsm, now_ns, IRQF_R_CRASHES, latch);
            if (latch && s->fsm.state == IRQF_LATCHED) {
                s->fsm.last_reason = IRQF_R_CRASHES;
            }
            (void)a;
        }
        s->fsm.deadline_ns = 0u;      /* no timers for a registration without a driver */
        s->hb_late = false;
        s->late_svc = false;
        s->late_probe = false;
        persist(r, s, now_ns);
        note_state(r, s, now_ns);
    }
}

uint64_t irqf_reg_next_deadline(const irqf_registry_t *r)
{
    uint64_t d = r->next_sentinel_ns;
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        const irqf_reg_slot_t *s = &r->s[i];
        if (!s->used || !s->live) {
            continue;
        }
        uint64_t x = s->mode == IRQF_MODE_DRIVER_MANAGED ? s->fsm.deadline_ns :
                     (s->fsm.state == IRQF_QUARANTINED ? s->obs_until_ns : 0u);
        if (x != 0u && x < d) {
            d = x;
        }
        if (s->req.heartbeat_ns != 0u && !s->hb_late) {
            x = s->last_report_ns + s->req.heartbeat_ns;
            if (x < d) {
                d = x;
            }
        }
        if (s->req.svc_timeout_ns != 0u && (s->fsm.in_service || s->probe_pending)) {
            x = s->work_since_ns + s->req.svc_timeout_ns;
            if (x < d) {
                d = x;
            }
        }
    }
    return d;
}

/* API 2 liveness checks of one live registration. */
static void liveness(irqf_registry_t *r, irqf_reg_slot_t *s, uint64_t now)
{
    if (s->req.svc_timeout_ns != 0u && (s->fsm.in_service || s->probe_pending) &&
        now - s->work_since_ns >= s->req.svc_timeout_ns) {
        s->life.svc_timeouts++;
        if (s->probe_pending) {
            /* An unanswered probe is a failed probe: strike, backoff or latch. */
            s->late_probe = true;
            s->probe_pending = false;
            hist_add(r, s, now, IRQF_H_SVC_TIMEOUT, IRQF_D_PROBE);
            enqueue(r, s, apply(r, s, irqf_fsm_on_probe(&s->fsm, now, false), now));
        } else {
            s->late_svc = true;
            contain(r, s, now, IRQF_H_SVC_TIMEOUT, IRQF_R_SVC_TIMEOUT, false, IRQF_D_SERVICE);
        }
    }
    if (s->req.heartbeat_ns != 0u && !s->hb_late && now - s->last_report_ns >= s->req.heartbeat_ns) {
        s->hb_late = true;
        s->life.hb_missed++;
        contain(r, s, now, IRQF_H_HEARTBEAT_MISSED, IRQF_R_HEARTBEAT, false, 0u);
    }
}

void irqf_reg_tick(irqf_registry_t *r, uint64_t now_ns)
{
    bool sentinel = now_ns >= r->next_sentinel_ns;
    if (sentinel) {
        r->next_sentinel_ns = now_ns + IRQF_SENTINEL_NS;
    }
    for (uint32_t i = 0; i < IRQF_REG_MAX; i++) {
        irqf_reg_slot_t *s = &r->s[i];
        if (!s->used || !s->live) {
            continue;
        }
        liveness(r, s, now_ns);
        if (s->mode == IRQF_MODE_OBSERVED) {
            if (s->fsm.state == IRQF_QUARANTINED && now_ns >= s->obs_until_ns) {
                s->fsm.state = IRQF_ARMED;          /* advisory quarantine over */
                s->fsm.last_transition_ns = now_ns;
                note_state(r, s, now_ns);
                enqueue(r, s, IRQF_D_ADVISORY | IRQF_D_SOURCE_ON | IRQF_D_UNMASK);
            }
            continue;
        }
        if (s->fsm.deadline_ns != 0u && now_ns >= s->fsm.deadline_ns) {
            enqueue(r, s, apply(r, s, irqf_fsm_on_timer(&s->fsm, now_ns), now_ns));
        }
        /* The sentinel (I5) needs a driver that can mask and is woken. */
        if (sentinel && s->qn == 0u && (s->dcaps & IRQF_DCAP_NOTIFY) && (s->dcaps & IRQF_DCAP_MASK_LINE)) {
            enqueue(r, s, apply(r, s, irqf_fsm_on_sentinel(&s->fsm, now_ns), now_ns));
        }
    }
}
