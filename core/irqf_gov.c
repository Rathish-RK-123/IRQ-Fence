/* irqf_gov.c - see irqf_gov.h. Portable C11, no OS calls. */
#include <string.h>
#include "irqf_gov.h"
#include "../telemetry/irqf_record.h"   /* IRQF_PH_* */

static void phase(irqf_gov_t *g, uint8_t p)
{
    if (g->env->phase != NULL) {
        g->env->phase(g->env_ctx, p);
    }
}

static void run(irqf_gov_t *g, irqf_act_t a)
{
    while (a.flags != 0u) {
        irqf_act_t next = {0u, 0u};
        irqf_fsm_t *f = &g->fsm;
        if (a.flags & IRQF_A_MASK) {
            (void)g->line->mask(g->line_ctx);
            g->masks++;
        }
        if (a.flags & IRQF_A_SOURCE_OFF) {
            g->dev->source_off(g->dev_ctx);
            if ((f->state == IRQF_QUARANTINED || f->state == IRQF_LATCHED) && g->episode_ns != 0u) {
                uint64_t d = g->env->now(g->env_ctx) - g->episode_ns;    /* containment latency */
                g->contain_n++;
                g->contain_last_ns = d;
                g->contain_max_ns = d > g->contain_max_ns ? d : g->contain_max_ns;
                g->episode_ns = 0u;
            }
        }
        if (a.flags & IRQF_A_PROBE) {
            phase(g, IRQF_PH_RESET);
            bool ok = g->dev->probe(g->dev_ctx);
            phase(g, IRQF_PH_IDLE);
            g->probe_n++;
            g->probe_fail += ok ? 0u : 1u;
            next = irqf_fsm_on_probe(f, g->env->now(g->env_ctx), ok);
        }
        if (a.flags & IRQF_A_SERVICE) {
            phase(g, IRQF_PH_SERVICE);
            uint64_t t0 = g->env->now(g->env_ctx);
            irqf_svc_t r = g->dev->service(g->dev_ctx);
            uint64_t t1 = g->env->now(g->env_ctx);
            phase(g, IRQF_PH_IDLE);
            g->svc_n++;
            g->svc_ns_sum += t1 - t0;
            g->svc_ns_max = (t1 - t0) > g->svc_ns_max ? (t1 - t0) : g->svc_ns_max;
            next = irqf_fsm_on_serviced(f, t1, r);
        }
        if (a.flags & IRQF_A_SOURCE_ON) {
            g->dev->source_on(g->dev_ctx);
        }
        if (a.flags & IRQF_A_UNMASK) {
            (void)g->line->unmask(g->line_ctx);
            g->unmasks++;
        }
        if (a.flags & IRQF_A_ARM_TIMER) {
            g->env->arm(g->env_ctx, a.deadline_ns);
        } else if (a.flags & IRQF_A_DISARM) {
            g->env->disarm(g->env_ctx);
        }
        if (a.flags & (IRQF_A_LATCH_SAVE | IRQF_A_LATCH_CLR)) {
            g->env->save(g->env_ctx, f);
            g->saves++;
        }
        if (a.flags & IRQF_A_DETACH) {
            g->dev->source_off(g->dev_ctx);
            g->line->detach(g->line_ctx);
            g->detached = true;
        }
        a = next;
    }
}

bool irqf_gov_start(irqf_gov_t *g, const irqf_cfg_t *cfg,
                    const irqf_line_ops_t *line, void *line_ctx,
                    const irqf_dev_ops_t *dev, void *dev_ctx,
                    const irqf_env_ops_t *env, void *env_ctx,
                    uint32_t strikes, uint32_t crashes, bool latched, irqf_reason_t why)
{
    memset(g, 0, sizeof *g);
    if (line == NULL || dev == NULL || env == NULL ||
        line->mask == NULL || line->unmask == NULL || line->detach == NULL ||
        dev->source_off == NULL || dev->source_on == NULL || dev->probe == NULL ||
        dev->service == NULL || env->now == NULL || env->arm == NULL ||
        env->disarm == NULL || env->save == NULL || cfg->tau_ns == 0u || cfg->burst == 0u) {
        return false;
    }
    g->line = line; g->line_ctx = line_ctx;
    g->dev = dev;   g->dev_ctx = dev_ctx;
    g->env = env;   g->env_ctx = env_ctx;
    irqf_act_t a = irqf_fsm_start(&g->fsm, cfg, env->now(env_ctx), strikes, crashes, latched);
    if (latched && why != IRQF_R_NONE) {
        g->fsm.last_reason = why;
    }
    phase(g, IRQF_PH_IDLE);
    run(g, a);
    return true;
}

void irqf_gov_event(irqf_gov_t *g, irqf_gev_t ev, irqf_reason_t why, bool latch)
{
    if (g->detached) {
        return;
    }
    uint64_t t = g->env->now(g->env_ctx);
    irqf_act_t a = {0u, 0u};
    switch (ev) {
    case IRQF_GEV_IRQ: {
        irqf_state_t before = g->fsm.state;
        a = irqf_fsm_on_irq(&g->fsm, t);
        irqf_state_t after = g->fsm.state;
        bool refused = after != IRQF_ARMED || before == IRQF_PROBING;
        if (refused) {
            if (g->episode_ns == 0u || t - g->last_defer_ns > g->fsm.cfg.hold_window_ns) {
                g->episode_ns = t;            /* a new episode starts here */
            }
            g->last_defer_ns = t;
        }
        break;
    }
    case IRQF_GEV_TIMER:    a = irqf_fsm_on_timer(&g->fsm, t); break;
    case IRQF_GEV_SENTINEL: a = irqf_fsm_on_sentinel(&g->fsm, t); break;
    case IRQF_GEV_RESET:    a = irqf_fsm_on_reset(&g->fsm, t); break;
    case IRQF_GEV_RECOVER:  a = irqf_fsm_on_recover(&g->fsm, t); break;
    case IRQF_GEV_STOP:     a = irqf_fsm_on_stop(&g->fsm, t); break;
    case IRQF_GEV_FAULT:    a = irqf_fsm_on_fault(&g->fsm, t, why, latch); break;
    default: break;
    }
    run(g, a);
}
