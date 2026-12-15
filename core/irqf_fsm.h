/*
 * irqf_fsm.h - IRQ-Fence containment state machine (proposal section 3).
 *
 * Pure C11 and side-effect free: every entry point takes the current time and
 * returns an action set. The platform layer (qnx/irqf_drv.c) carries out the
 * actions. This is what makes the policy host-testable without hardware.
 *
 * States: ARMED, DEFERRED, QUARANTINED, PROBING, LATCHED, STOPPING.
 *
 * Kernel-mask accounting (U1): the FSM tracks how many kernel masks are
 * outstanding on the line. An interrupt event or a sentinel mask adds one; an
 * UNMASK action removes one. The FSM never emits UNMASK when none is
 * outstanding; any attempt is counted in ctr.u1_violations (should stay 0).
 */
#ifndef IRQF_FSM_H
#define IRQF_FSM_H

#include <stdbool.h>
#include <stdint.h>
#include "irqf_bucket.h"

typedef enum {
    IRQF_ARMED = 0,
    IRQF_DEFERRED,
    IRQF_QUARANTINED,
    IRQF_PROBING,
    IRQF_LATCHED,
    IRQF_STOPPING
} irqf_state_t;

/* Result of one service pass, reported by the HAL. */
typedef enum {
    IRQF_SVC_PRODUCTIVE = 0, /* the source had a cause and work was done */
    IRQF_SVC_IDLE,           /* no cause found: an unproductive pass */
    IRQF_SVC_HAL_ERROR       /* impossible register value / reserved cause */
} irqf_svc_t;

/* Why the line was quarantined or latched (stored in the latch record). */
typedef enum {
    IRQF_R_NONE = 0,
    IRQF_R_DEFER_LIMIT,   /* k_defer holds within hold_window_ns (DD-04r) */
    IRQF_R_STUCK,         /* stuck_limit unproductive passes */
    IRQF_R_HAL_ERROR,
    IRQF_R_PROBE_FAILED,
    IRQF_R_CRASHES,       /* crash_limit device-evidence crashes (I1) */
    IRQF_R_RECORD_CORRUPT,
    IRQF_R_OPERATOR,
    /* Driver-integration reasons (framework API 2). Appended: the RC2 values
     * above are unchanged and the RC2 driver never produces these. */
    IRQF_R_SVC_TIMEOUT,      /* a SERVICE/PROBE directive was not reported in time */
    IRQF_R_HEARTBEAT,        /* the driver missed its liveness lease */
    IRQF_R_DRIVER_STORM,     /* the driver itself reported a storm */
    IRQF_R_DEVICE_TIMEOUT,   /* the driver reported that its device did not respond */
    IRQF_R_DIRECTIVE_FAILED, /* the driver could not carry out a directive */
    IRQF_R_CONTRACT          /* repeated integration-protocol violations */
} irqf_reason_t;

/* Action flags returned to the platform layer. Executed in this bit order. */
enum {
    IRQF_A_MASK       = 1u << 0, /* sentinel: mask the line before a governed pass (I5) */
    IRQF_A_SOURCE_OFF = 1u << 1, /* HAL: disable all device interrupt causes */
    IRQF_A_PROBE      = 1u << 2, /* HAL: probe + reset device, then call irqf_fsm_on_probe() */
    IRQF_A_SERVICE    = 1u << 3, /* HAL: one service pass, then call irqf_fsm_on_serviced() */
    IRQF_A_SOURCE_ON  = 1u << 4, /* HAL: re-enable device interrupt causes */
    IRQF_A_UNMASK     = 1u << 5, /* kernel: InterruptUnmask() exactly once */
    IRQF_A_ARM_TIMER  = 1u << 6, /* program the one-shot timer at act.deadline_ns */
    IRQF_A_DISARM     = 1u << 7, /* cancel the one-shot timer */
    IRQF_A_LATCH_SAVE = 1u << 8, /* persist the latch record (strikes/reason) */
    IRQF_A_LATCH_CLR  = 1u << 9, /* persist a cleared record (operator reset) */
    IRQF_A_DETACH     = 1u << 10 /* InterruptDetach(); driver is stopping */
};

typedef struct {
    uint32_t flags;
    uint64_t deadline_ns; /* valid with IRQF_A_ARM_TIMER */
} irqf_act_t;

typedef struct {
    uint64_t tau_ns;          /* default 250 us */
    uint32_t burst;           /* default 4 */
    uint32_t k_defer;         /* holds within hold_window_ns before quarantine, default 8 */
    uint64_t hold_window_ns;  /* default 20 ms (DD-04r: windowed, not consecutive) */
    uint32_t stuck_limit;     /* consecutive unproductive passes, default 16 */
    uint64_t backoff_min_ns;  /* default 100 ms */
    uint64_t backoff_max_ns;  /* default 5 s */
    uint64_t probe_ns;        /* PROBING trial length, default 100 ms */
    uint64_t clean_ns;        /* clean time in ARMED that clears strikes, default 60 s */
    uint32_t max_strikes;     /* strike that latches, default 5 */
    uint32_t crash_limit;     /* device-evidence crashes that latch, default 3 */
} irqf_cfg_t;

typedef struct {
    uint64_t irqs;            /* interrupt events received */
    uint64_t passes;          /* service passes granted (tokens taken) */
    uint64_t holds;           /* entries into DEFERRED (G1: counted, not reported) */
    uint64_t quarantines;
    uint64_t probes;
    uint64_t stale_timers;    /* N1: pulses that did not match the armed deadline */
    uint64_t early_timers;    /* G2: timer fired but no token yet; re-armed */
    uint64_t unproductive;
    uint64_t sentinel_passes; /* I5 */
    uint64_t u1_violations;   /* must stay 0 */
} irqf_ctr_t;

typedef struct {
    irqf_cfg_t    cfg;
    irqf_state_t  state;
    irqf_bucket_t bucket;
    uint32_t      kmask;         /* outstanding kernel masks: 0 or 1 */
    bool          in_service;    /* a SERVICE action is outstanding */
    uint32_t      hold_count;    /* holds in the current window */
    uint64_t      hold_win_start_ns;
    uint32_t      unprod_run;    /* consecutive unproductive passes */
    uint32_t      strikes;
    uint32_t      crashes;
    irqf_reason_t last_reason;
    uint64_t      deadline_ns;   /* armed one-shot deadline, 0 = none */
    uint64_t      armed_since_ns;
    uint64_t      last_transition_ns;
    irqf_state_t  resume_state;  /* where DEFERRED returns to: ARMED or PROBING */
    uint64_t      probe_end_ns;  /* end of the PROBING trial, 0 = not probing */
    bool          sentinel_pass; /* current SERVICE was started by the I5 sentinel */
    irqf_ctr_t    ctr;
} irqf_fsm_t;

void irqf_cfg_defaults(irqf_cfg_t *cfg);

/*
 * G4: call after the interrupt is attached masked and the source is disabled
 * and the persistent record has been read. strikes/crashes/latched come from
 * that record. Returns the start-up actions (SOURCE_ON + UNMASK if ARMED).
 * At start the kernel mask from the NO_UNMASK attach is assumed outstanding.
 */
irqf_act_t irqf_fsm_start(irqf_fsm_t *f, const irqf_cfg_t *cfg, uint64_t now_ns,
                          uint32_t strikes, uint32_t crashes, bool latched);

irqf_act_t irqf_fsm_on_irq(irqf_fsm_t *f, uint64_t now_ns);
irqf_act_t irqf_fsm_on_serviced(irqf_fsm_t *f, uint64_t now_ns, irqf_svc_t r);
irqf_act_t irqf_fsm_on_timer(irqf_fsm_t *f, uint64_t now_ns);
irqf_act_t irqf_fsm_on_probe(irqf_fsm_t *f, uint64_t now_ns, bool ok);
irqf_act_t irqf_fsm_on_sentinel(irqf_fsm_t *f, uint64_t now_ns);
irqf_act_t irqf_fsm_on_reset(irqf_fsm_t *f, uint64_t now_ns);
irqf_act_t irqf_fsm_on_stop(irqf_fsm_t *f, uint64_t now_ns);

/*
 * Framework extension (QNX-native framework, see docs/QNX_NATIVE_ARCHITECTURE.md).
 * Both are new entry points; no existing transition changed.
 *
 * on_fault: an external fault notification (driver-reported HAL fault, operator
 * quarantine request, a driver that died while a service pass was outstanding).
 * ARMED/DEFERRED/PROBING -> quarantine with reason 'why' (one strike, normal
 * backoff). With latch=true the line goes to LATCHED at once. QUARANTINED +
 * latch -> LATCHED. LATCHED/STOPPING: no change (already contained).
 *
 * on_recover: a recovery request. QUARANTINED -> probe now (instead of waiting
 * for the backoff timer). LATCHED -> same as on_reset (operator RESET). Other
 * states: no change. The probe result comes back through irqf_fsm_on_probe().
 */
irqf_act_t irqf_fsm_on_fault(irqf_fsm_t *f, uint64_t now_ns, irqf_reason_t why, bool latch);
irqf_act_t irqf_fsm_on_recover(irqf_fsm_t *f, uint64_t now_ns);

const char *irqf_state_name(irqf_state_t s);

/* Worst-case service demand in one window (proposal start-up check):
 * (burst + floor(window/tau) + 2) * (c + c_o) <= budget. */
bool irqf_budget_check(const irqf_cfg_t *cfg, uint64_t window_ns, uint64_t c_ns,
                       uint64_t c_o_ns, uint64_t budget_ns, uint64_t *demand_ns);

#endif
