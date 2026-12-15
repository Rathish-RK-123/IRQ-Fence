/* irqf_sup_fsm.c - supervision policy (pure C11); see irqf_sup.h */
#include "irqf_sup.h"

void irqf_sup_policy_defaults(irqf_sup_policy_t *p)
{
    p->max_failures = 5u;
    p->window_ns = 60000000000ull;      /* 60 s */
    p->backoff_min_ns = 200000000ull;   /* 200 ms */
    p->backoff_max_ns = 5000000000ull;  /* 5 s */
}

void irqf_sup_init(irqf_sup_fsm_t *f, const irqf_sup_policy_t *p, uint64_t now_ns)
{
    f->pol = *p;
    f->state = IRQF_SUP_STARTING;
    f->failures = 0u;
    f->window_start_ns = now_ns;
    f->backoff_ns = p->backoff_min_ns;
    f->restart_at_ns = 0u;
    f->started_ns = now_ns;
}

irqf_sup_end_t irqf_sup_classify(bool exited, int exit_code, bool signaled, bool hang_killed)
{
    if (hang_killed) {
        return IRQF_SUP_END_HANG;
    }
    if (signaled) {
        return IRQF_SUP_END_SIGNAL;
    }
    if (exited) {
        switch (exit_code) {
        case 0:  return IRQF_SUP_END_NORMAL;
        case 2:  return IRQF_SUP_END_CONFIG;
        case 3:  return IRQF_SUP_END_GUARD_GAVE_UP;
        default: return IRQF_SUP_END_FAILURE;
        }
    }
    return IRQF_SUP_END_FAILURE;
}

bool irqf_sup_is_failure(irqf_sup_end_t e)
{
    return e == IRQF_SUP_END_FAILURE || e == IRQF_SUP_END_SIGNAL || e == IRQF_SUP_END_HANG;
}

const char *irqf_sup_state_name(irqf_sup_state_t s)
{
    switch (s) {
    case IRQF_SUP_STARTING:   return "STARTING";
    case IRQF_SUP_RUNNING:    return "RUNNING";
    case IRQF_SUP_RECOVERING: return "RECOVERING";
    case IRQF_SUP_BACKOFF:    return "BACKOFF";
    case IRQF_SUP_STOPPED:    return "STOPPED";
    case IRQF_SUP_GAVE_UP:    return "GAVE_UP";
    default:                  return "?";
    }
}

const char *irqf_sup_end_name(irqf_sup_end_t e)
{
    switch (e) {
    case IRQF_SUP_END_NORMAL:        return "normal stop (exit 0)";
    case IRQF_SUP_END_GUARD_GAVE_UP: return "guard gave up on the driver (exit 3)";
    case IRQF_SUP_END_CONFIG:        return "guard usage error (exit 2)";
    case IRQF_SUP_END_FAILURE:       return "guard failure (exit code)";
    case IRQF_SUP_END_SIGNAL:        return "guard killed by a signal";
    case IRQF_SUP_END_HANG:          return "guard hang (heartbeat lost)";
    default:                         return "?";
    }
}

void irqf_sup_on_started(irqf_sup_fsm_t *f, uint64_t now_ns)
{
    if (f->state == IRQF_SUP_STARTING) {
        f->state = IRQF_SUP_RUNNING;
        f->started_ns = now_ns;
    }
}

irqf_sup_state_t irqf_sup_on_end(irqf_sup_fsm_t *f, irqf_sup_end_t e, uint64_t now_ns)
{
    if (f->state == IRQF_SUP_STOPPED || f->state == IRQF_SUP_GAVE_UP) {
        return f->state;
    }
    if (!irqf_sup_is_failure(e)) {
        f->state = IRQF_SUP_STOPPED;      /* normal, config or the guard's own give-up */
        return f->state;
    }
    /* A guard that ran cleanly for a whole window starts a fresh budget. */
    if (now_ns - f->started_ns >= f->pol.window_ns) {
        f->failures = 0u;
        f->window_start_ns = now_ns;
        f->backoff_ns = f->pol.backoff_min_ns;
    } else if (now_ns - f->window_start_ns >= f->pol.window_ns) {
        f->failures = 0u;
        f->window_start_ns = now_ns;
    }
    f->failures++;
    f->state = IRQF_SUP_RECOVERING;
    return f->state;
}

irqf_sup_state_t irqf_sup_on_recovered(irqf_sup_fsm_t *f, uint64_t now_ns)
{
    if (f->state != IRQF_SUP_RECOVERING) {
        return f->state;
    }
    if (f->failures > f->pol.max_failures) {
        f->state = IRQF_SUP_GAVE_UP;
        return f->state;
    }
    f->restart_at_ns = now_ns + f->backoff_ns;
    f->backoff_ns = (f->backoff_ns >= f->pol.backoff_max_ns / 2u) ? f->pol.backoff_max_ns
                                                                  : f->backoff_ns * 2u;
    f->state = IRQF_SUP_BACKOFF;
    return f->state;
}

bool irqf_sup_restart_due(irqf_sup_fsm_t *f, uint64_t now_ns)
{
    if (f->state == IRQF_SUP_BACKOFF && now_ns >= f->restart_at_ns) {
        f->state = IRQF_SUP_STARTING;
        return true;
    }
    return false;
}

void irqf_sup_on_stop(irqf_sup_fsm_t *f)
{
    if (f->state != IRQF_SUP_GAVE_UP) {
        f->state = IRQF_SUP_STOPPED;
    }
}
