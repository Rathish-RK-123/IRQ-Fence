/* irqf_fsm.c - see irqf_fsm.h. Portable C11, no OS calls. */
#include <string.h>
#include "irqf_fsm.h"

#define MS(x) ((uint64_t)(x) * 1000000ull)
#define US(x) ((uint64_t)(x) * 1000ull)

void irqf_cfg_defaults(irqf_cfg_t *cfg)
{
    cfg->tau_ns = US(250);
    cfg->burst = 4u;
    cfg->k_defer = 8u;          /* DD-04: value not given by the proposal */
    cfg->hold_window_ns = MS(20); /* DD-04r: see DESIGN_DECISIONS.md */
    cfg->stuck_limit = 16u;     /* DD-04: value not given by the proposal */
    cfg->backoff_min_ns = MS(100);
    cfg->backoff_max_ns = MS(5000);
    cfg->probe_ns = MS(100);
    cfg->clean_ns = MS(60000);
    cfg->max_strikes = 5u;
    cfg->crash_limit = 3u;
}

const char *irqf_state_name(irqf_state_t s)
{
    switch (s) {
    case IRQF_ARMED:       return "ARMED";
    case IRQF_DEFERRED:    return "DEFERRED";
    case IRQF_QUARANTINED: return "QUARANTINED";
    case IRQF_PROBING:     return "PROBING";
    case IRQF_LATCHED:     return "LATCHED";
    case IRQF_STOPPING:    return "STOPPING";
    default:               return "?";
    }
}

/* ---- helpers ------------------------------------------------------------- */

static void enter(irqf_fsm_t *f, irqf_state_t s, uint64_t now)
{
    if (f->state != s) {
        f->last_transition_ns = now;
    }
    if (s == IRQF_ARMED && f->state != IRQF_ARMED) {
        f->armed_since_ns = now;
    }
    f->state = s;
}

/* U1: every UNMASK consumes exactly one outstanding kernel mask. */
static void do_unmask(irqf_fsm_t *f, irqf_act_t *a)
{
    if (f->kmask == 0u) {
        f->ctr.u1_violations++;
        return;
    }
    f->kmask--;
    a->flags |= IRQF_A_UNMASK;
}

static void do_arm(irqf_fsm_t *f, irqf_act_t *a, uint64_t deadline)
{
    if (deadline == 0u) {
        deadline = 1u; /* 0 means "not armed" */
    }
    f->deadline_ns = deadline;
    a->flags |= IRQF_A_ARM_TIMER;
    a->flags &= ~(uint32_t)IRQF_A_DISARM;
    a->deadline_ns = deadline;
}

static void do_disarm(irqf_fsm_t *f, irqf_act_t *a)
{
    if (f->deadline_ns != 0u) {
        f->deadline_ns = 0u;
        a->flags |= IRQF_A_DISARM;
    }
}

/* RC2 audit G1: saturating add for deadlines (now + interval must never wrap
 * to a time in the past, which would fire a backoff or probe at once). */
static uint64_t sat_add(uint64_t a, uint64_t b)
{
    return (b > UINT64_MAX - a) ? UINT64_MAX : a + b;
}

static uint64_t backoff_for(const irqf_cfg_t *c, uint32_t strikes)
{
    uint64_t b = c->backoff_min_ns;
    for (uint32_t i = 1u; i < strikes && b < c->backoff_max_ns; i++) {
        /* DD-05: doubling law 100,200,400,800,1600 ms ... capped.
         * RC2 audit G1: b *= 2 wrapped to 0 for b >= 2^63 (immediate probe). */
        b = (b > c->backoff_max_ns / 2u) ? c->backoff_max_ns : b * 2u;
    }
    return (b > c->backoff_max_ns) ? c->backoff_max_ns : b;
}

/* 60 s clean in ARMED clears strikes and crash counters. */
static void clean_check(irqf_fsm_t *f, irqf_act_t *a, uint64_t now)
{
    if (f->state == IRQF_ARMED && (f->strikes != 0u || f->crashes != 0u) &&
        now >= f->armed_since_ns && now - f->armed_since_ns >= f->cfg.clean_ns) {
        f->strikes = 0u;
        f->crashes = 0u;
        f->last_reason = IRQF_R_NONE;
        f->armed_since_ns = now;
        a->flags |= IRQF_A_LATCH_SAVE; /* persist the cleared counters */
    }
}

static void quarantine(irqf_fsm_t *f, irqf_act_t *a, uint64_t now, irqf_reason_t why)
{
    do_disarm(f, a);
    f->in_service = false;
    f->sentinel_pass = false;
    f->probe_end_ns = 0u;
    f->hold_count = 0u;
    f->unprod_run = 0u;
    f->strikes++;
    f->last_reason = why;
    f->ctr.quarantines++;
    a->flags |= IRQF_A_SOURCE_OFF | IRQF_A_LATCH_SAVE;

    /* The line stays masked for the whole quarantine. Normally the kernel
     * mask from the triggering event is still outstanding; if not, take one. */
    if (f->kmask == 0u) {
        f->kmask = 1u;
        a->flags |= IRQF_A_MASK;
    }

    if (f->strikes >= f->cfg.max_strikes) {
        enter(f, IRQF_LATCHED, now);
        return;
    }
    enter(f, IRQF_QUARANTINED, now);
    do_arm(f, a, sat_add(now, backoff_for(&f->cfg, f->strikes)));
}

/* A governed pass: serve only with a token (G2), otherwise hold (DEFERRED). */
static void governed_pass(irqf_fsm_t *f, irqf_act_t *a, uint64_t now)
{
    if (irqf_bucket_take(&f->bucket, now)) {
        f->ctr.passes++;
        f->in_service = true;
        a->flags |= IRQF_A_SERVICE;
        return;
    }
    f->ctr.holds++;                 /* G1: counted, not reported */
    /* DD-04r: count holds in a window. A 'consecutive holds' rule never fired on
     * the Pi (evidence/hw/S1_synthetic_stuck_source.txt): with a 1 ms timer tick,
     * late token timers let ~4 token passes interleave each hold. */
    if (f->hold_count == 0u || now - f->hold_win_start_ns > f->cfg.hold_window_ns) {
        f->hold_win_start_ns = now;
        f->hold_count = 0u;
    }
    f->hold_count++;
    if (f->hold_count >= f->cfg.k_defer) {
        quarantine(f, a, now, IRQF_R_DEFER_LIMIT);
        return;
    }
    f->resume_state = f->state;     /* ARMED or PROBING */
    enter(f, IRQF_DEFERRED, now);
    do_arm(f, a, irqf_bucket_next_token(&f->bucket, now));
}

/* ---- entry points -------------------------------------------------------- */

irqf_act_t irqf_fsm_start(irqf_fsm_t *f, const irqf_cfg_t *cfg, uint64_t now_ns,
                          uint32_t strikes, uint32_t crashes, bool latched)
{
    irqf_act_t a = {0u, 0u};
    memset(f, 0, sizeof *f);
    f->cfg = *cfg;
    (void)irqf_bucket_init(&f->bucket, cfg->tau_ns, cfg->burst, now_ns);
    f->kmask = 1u;          /* G4: attached with NO_UNMASK, so the line starts masked */
    f->strikes = strikes;
    f->crashes = crashes;
    f->state = IRQF_ARMED;  /* provisional, corrected below */
    f->last_transition_ns = now_ns;
    f->armed_since_ns = now_ns;

    if (latched || crashes >= cfg->crash_limit || strikes >= cfg->max_strikes) {
        f->last_reason = latched ? IRQF_R_OPERATOR : IRQF_R_CRASHES;
        f->state = IRQF_LATCHED;
        if (!latched) {
            a.flags |= IRQF_A_LATCH_SAVE;
        }
        return a;           /* stays masked, source stays off */
    }
    a.flags |= IRQF_A_SOURCE_ON;
    do_unmask(f, &a);
    return a;
}

irqf_act_t irqf_fsm_on_irq(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};
    f->ctr.irqs++;
    f->kmask++;             /* the kernel masked the line when it delivered the event */
    clean_check(f, &a, now_ns);

    if ((f->state == IRQF_ARMED || f->state == IRQF_PROBING) && !f->in_service) {
        f->sentinel_pass = false;
        governed_pass(f, &a, now_ns);
    }
    /* Any other state already holds the line masked; nothing more to do. */
    return a;
}

irqf_act_t irqf_fsm_on_serviced(irqf_fsm_t *f, uint64_t now_ns, irqf_svc_t r)
{
    irqf_act_t a = {0u, 0u};
    if (!f->in_service) {
        return a;
    }
    f->in_service = false;
    bool sentinel = f->sentinel_pass;
    f->sentinel_pass = false;

    if (r == IRQF_SVC_HAL_ERROR) {
        quarantine(f, &a, now_ns, IRQF_R_HAL_ERROR);
        return a;
    }
    if (r == IRQF_SVC_IDLE && !sentinel) { /* an idle sentinel pass is not evidence */
        f->ctr.unproductive++;
        f->unprod_run++;
        if (f->unprod_run >= f->cfg.stuck_limit) {
            quarantine(f, &a, now_ns, IRQF_R_STUCK);
            return a;
        }
    } else if (r == IRQF_SVC_PRODUCTIVE) {
        f->unprod_run = 0u;
    }

    if (f->state == IRQF_PROBING) {
        if (now_ns >= f->probe_end_ns) {
            f->probe_end_ns = 0u;
            do_disarm(f, &a);
            enter(f, IRQF_ARMED, now_ns);
        } else if (f->deadline_ns != f->probe_end_ns) {
            do_arm(f, &a, f->probe_end_ns);
        }
    }
    do_unmask(f, &a);
    return a;
}

irqf_act_t irqf_fsm_on_timer(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};

    /* N1: deadline matching. A pulse with nothing armed is stale. */
    if (f->deadline_ns == 0u) {
        f->ctr.stale_timers++;
        return a;
    }
    /* A pulse before the armed deadline (stale pulse from an earlier arming,
     * or an early/rounded expiry) is counted and the deadline re-armed. */
    if (now_ns < f->deadline_ns) {
        f->ctr.stale_timers++;
        do_arm(f, &a, f->deadline_ns);
        return a;
    }
    f->deadline_ns = 0u;

    switch (f->state) {
    case IRQF_DEFERRED:
        if (irqf_bucket_take(&f->bucket, now_ns)) {
            f->ctr.passes++;
            enter(f, f->resume_state, now_ns);
            f->in_service = true;
            a.flags |= IRQF_A_SERVICE;
        } else {            /* G2: never serve without a token */
            f->ctr.early_timers++;
            do_arm(f, &a, irqf_bucket_next_token(&f->bucket, now_ns));
        }
        break;
    case IRQF_QUARANTINED:
        f->ctr.probes++;
        a.flags |= IRQF_A_PROBE;
        break;
    case IRQF_PROBING:
        if (now_ns >= f->probe_end_ns) {   /* trial ended cleanly */
            f->probe_end_ns = 0u;
            enter(f, IRQF_ARMED, now_ns);
        }
        break;
    default:
        f->ctr.stale_timers++;
        break;
    }
    return a;
}

irqf_act_t irqf_fsm_on_probe(irqf_fsm_t *f, uint64_t now_ns, bool ok)
{
    irqf_act_t a = {0u, 0u};
    if (f->state != IRQF_QUARANTINED && f->state != IRQF_LATCHED) {
        return a;
    }
    if (!ok) {
        if (f->state == IRQF_QUARANTINED) {
            quarantine(f, &a, now_ns, IRQF_R_PROBE_FAILED);
        }
        return a;   /* a failed operator reset leaves the line latched */
    }
    if (f->state == IRQF_LATCHED) {   /* operator RESET succeeded */
        f->strikes = 0u;
        f->crashes = 0u;
        f->last_reason = IRQF_R_NONE;
        a.flags |= IRQF_A_LATCH_CLR;
    }
    irqf_bucket_reset(&f->bucket, now_ns);
    f->hold_count = 0u;
    f->unprod_run = 0u;
    f->probe_end_ns = sat_add(now_ns, f->cfg.probe_ns);
    enter(f, IRQF_PROBING, now_ns);
    do_arm(f, &a, f->probe_end_ns);
    a.flags |= IRQF_A_SOURCE_ON;
    do_unmask(f, &a);
    return a;
}

irqf_act_t irqf_fsm_on_sentinel(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};
    clean_check(f, &a, now_ns);
    /* I5: only when ARMED, idle and unmasked. Mask first, then a normal
     * governed pass (N2); the UNMASK after it pairs with this mask (U1). */
    if (f->state == IRQF_ARMED && !f->in_service && f->kmask == 0u) {
        f->kmask = 1u;
        a.flags |= IRQF_A_MASK;
        f->ctr.sentinel_passes++;
        f->sentinel_pass = true;
        governed_pass(f, &a, now_ns);
        if (!(a.flags & IRQF_A_SERVICE)) {
            f->sentinel_pass = false;
        }
    }
    return a;
}

irqf_act_t irqf_fsm_on_reset(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};
    (void)now_ns;
    if (f->state == IRQF_LATCHED) {
        f->ctr.probes++;
        a.flags |= IRQF_A_PROBE;   /* result comes back through irqf_fsm_on_probe() */
    }
    return a;
}

irqf_act_t irqf_fsm_on_stop(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};
    do_disarm(f, &a);
    f->in_service = false;
    enter(f, IRQF_STOPPING, now_ns);
    a.flags |= IRQF_A_SOURCE_OFF | IRQF_A_DETACH;
    return a;
}

irqf_act_t irqf_fsm_on_fault(irqf_fsm_t *f, uint64_t now_ns, irqf_reason_t why, bool latch)
{
    irqf_act_t a = {0u, 0u};
    switch (f->state) {
    case IRQF_ARMED:
    case IRQF_DEFERRED:
    case IRQF_PROBING:
        if (latch && f->strikes + 1u < f->cfg.max_strikes) {
            f->strikes = f->cfg.max_strikes - 1u;   /* the strike below latches */
        }
        quarantine(f, &a, now_ns, why);
        break;
    case IRQF_QUARANTINED:
        if (latch) {
            do_disarm(f, &a);
            if (f->strikes < f->cfg.max_strikes) {
                f->strikes = f->cfg.max_strikes;
            }
            f->last_reason = why;
            enter(f, IRQF_LATCHED, now_ns);
            a.flags |= IRQF_A_LATCH_SAVE;
        }
        break;
    default:            /* LATCHED, STOPPING: already contained */
        break;
    }
    return a;
}

irqf_act_t irqf_fsm_on_recover(irqf_fsm_t *f, uint64_t now_ns)
{
    irqf_act_t a = {0u, 0u};
    if (f->state == IRQF_QUARANTINED) {
        do_disarm(f, &a);
        f->ctr.probes++;
        a.flags |= IRQF_A_PROBE;
    } else if (f->state == IRQF_LATCHED) {
        a = irqf_fsm_on_reset(f, now_ns);
    }
    return a;
}

bool irqf_budget_check(const irqf_cfg_t *cfg, uint64_t window_ns, uint64_t c_ns,
                       uint64_t c_o_ns, uint64_t budget_ns, uint64_t *demand_ns)
{
    if (cfg->tau_ns == 0u) {
        return false;
    }
    uint64_t n = (uint64_t)cfg->burst + window_ns / cfg->tau_ns + 2u;
    /* RC2 audit G3: c + c_o and n * (c + c_o) could wrap and pass the check */
    uint64_t c = sat_add(c_ns, c_o_ns);
    uint64_t d = (c != 0u && n > UINT64_MAX / c) ? UINT64_MAX : n * c;
    if (demand_ns != 0) {
        *demand_ns = d;
    }
    return d <= budget_ns;
}
