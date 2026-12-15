/*
 * irqf_gov.h - portable governor executor for an OWNED line (framework core).
 *
 * Pure C11. Carries out FSM action sets (core/irqf_fsm.h) in the fixed order
 * mask -> source off -> probe -> service -> source on -> unmask -> timers ->
 * persist -> detach, through three operation tables that the platform layer
 * and a device module supply:
 *
 *   irqf_line_ops_t  the interrupt event source: a QNX kernel interrupt
 *                    (fw/qnx/irqf_qnx_line.c) or a synthetic source for tests
 *                    (fw/qnx/irqf_synth_line.c)
 *   irqf_dev_ops_t   the device: bounded service pass, cause control, probe.
 *                    Reference modules: adapters/mock (software device) and
 *                    adapters/rpi4_pl011 (PL011 UART)
 *   irqf_env_ops_t   time, one-shot timer, record persistence, run phase
 *
 * Nothing here knows a register, a vector number or an OS call, so a new
 * device needs only a new irqf_dev_ops_t: the core is not modified.
 */
#ifndef IRQF_GOV_H
#define IRQF_GOV_H

#include <stdbool.h>
#include <stdint.h>
#include "irqf_fsm.h"

typedef struct {
    int  (*mask)(void *ctx);
    int  (*unmask)(void *ctx);
    void (*detach)(void *ctx);
} irqf_line_ops_t;

typedef struct {
    const char *name;
    void       (*source_off)(void *ctx);
    void       (*source_on)(void *ctx);
    bool       (*probe)(void *ctx);          /* probe + reset; true = healthy */
    irqf_svc_t (*service)(void *ctx);        /* one bounded service pass */
} irqf_dev_ops_t;

typedef struct {
    uint64_t (*now)(void *ctx);
    void     (*arm)(void *ctx, uint64_t deadline_ns);
    void     (*disarm)(void *ctx);
    void     (*save)(void *ctx, const irqf_fsm_t *f);   /* persist strikes/latch */
    void     (*phase)(void *ctx, uint8_t phase);        /* IRQF_PH_*; may be NULL */
} irqf_env_ops_t;

typedef enum {
    IRQF_GEV_IRQ = 0, IRQF_GEV_TIMER, IRQF_GEV_SENTINEL, IRQF_GEV_RESET,
    IRQF_GEV_RECOVER, IRQF_GEV_STOP, IRQF_GEV_FAULT
} irqf_gev_t;

typedef struct {
    irqf_fsm_t fsm;
    const irqf_line_ops_t *line; void *line_ctx;
    const irqf_dev_ops_t  *dev;  void *dev_ctx;
    const irqf_env_ops_t  *env;  void *env_ctx;
    bool     detached;
    /* accounting */
    uint64_t svc_n, svc_ns_sum, svc_ns_max;
    uint64_t probe_n, probe_fail, saves, masks, unmasks;
    /* Containment latency = mask + source-off time minus the start of the
     * episode: the first interrupt the token bucket refused (or, in PROBING,
     * the first interrupt of the trial). A deferral more than hold_window_ns
     * after the previous one starts a new episode, so admitted traffic before
     * a storm is not counted. */
    uint64_t episode_ns, last_defer_ns;
    uint64_t contain_n, contain_last_ns, contain_max_ns;
} irqf_gov_t;

/* Validates the operation tables (every entry except env->phase is required:
 * a missing operation is refused, never silently skipped) and starts the FSM
 * with the persisted counters. The line must be attached masked and the
 * device's causes off (G4). Returns false if an operation is missing. */
bool irqf_gov_start(irqf_gov_t *g, const irqf_cfg_t *cfg,
                    const irqf_line_ops_t *line, void *line_ctx,
                    const irqf_dev_ops_t *dev, void *dev_ctx,
                    const irqf_env_ops_t *env, void *env_ctx,
                    uint32_t strikes, uint32_t crashes, bool latched, irqf_reason_t why);

/* Feed one event; executes all resulting actions (including follow-ups from
 * service and probe results). 'why'/'latch' are used by IRQF_GEV_FAULT only. */
void irqf_gov_event(irqf_gov_t *g, irqf_gev_t ev, irqf_reason_t why, bool latch);

#endif
