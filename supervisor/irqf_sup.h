/*
 * irqf_sup.h - irqf-supervisor (RC2): supervision of irqf-guard.
 *
 * Hierarchy:  irqf-supervisor -> irqf-guard -> devc-irqf -> PL011 / vector 153
 *
 * The supervisor restarts the GUARD when the guard dies or stops beating; the
 * guard (unchanged policy) restarts the DRIVER and is the only writer of device
 * evidence (crash counts in the latch record). The supervisor never writes the
 * latch record: guard failures are PROCESS evidence and never latch the line.
 *
 * Shared status region (shm, created by the supervisor, -S name to the guard):
 * the guard publishes its pid, the current driver pid and a heartbeat (every
 * 20 ms); the supervisor publishes its state and counters (read with -q).
 *
 * The policy below is pure C11 (unit-tested in tests/test_core.c). It is an
 * explicit state machine with a bounded failure budget, so the supervisor and
 * the guard can never restart each other in an unbounded loop:
 *   - only the supervisor restarts the guard; the guard never restarts the
 *     supervisor;
 *   - at most max_failures guard failures inside window_ns, then GAVE_UP;
 *   - exponential back-off between restarts (min..max), reset after a guard
 *     has run cleanly for window_ns.
 */
#ifndef IRQF_SUP_H
#define IRQF_SUP_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define IRQF_SUP_MAGIC   0x50555349u   /* "ISUP" */
#define IRQF_SUP_VERSION 1u

typedef enum {
    IRQF_SUP_STARTING = 0,   /* (re)spawning the guard */
    IRQF_SUP_RUNNING,        /* guard alive and beating */
    IRQF_SUP_RECOVERING,     /* guard failed: cleaning up an orphaned driver */
    IRQF_SUP_BACKOFF,        /* waiting before the next guard start */
    IRQF_SUP_STOPPED,        /* orderly end (driver stopped, guard gave up, or SIGTERM) */
    IRQF_SUP_GAVE_UP         /* guard failure budget exhausted */
} irqf_sup_state_t;

/* How a guard run ended, from the guard's wait status (and the hang flag). */
typedef enum {
    IRQF_SUP_END_NORMAL = 0,     /* exit 0: driver stopped in order; nothing to restart */
    IRQF_SUP_END_GUARD_GAVE_UP,  /* exit 3: the GUARD's driver-restart limit; a device/driver
                                    decision the supervisor must respect (no restart) */
    IRQF_SUP_END_CONFIG,         /* exit 2: usage error; restarting cannot help */
    IRQF_SUP_END_FAILURE,        /* other exit code: guard failure */
    IRQF_SUP_END_SIGNAL,         /* killed by a signal: guard failure */
    IRQF_SUP_END_HANG            /* supervisor killed it after a missed heartbeat */
} irqf_sup_end_t;

typedef struct {
    uint32_t magic, version;
    _Atomic uint64_t guard_hb;       /* guard: incremented at least every 20 ms */
    _Atomic int32_t  guard_pid;      /* guard: its own pid */
    _Atomic int32_t  driver_pid;     /* guard: current driver pid, 0 when none */
    _Atomic uint32_t state;          /* supervisor: irqf_sup_state_t */
    _Atomic uint32_t guard_starts, guard_failures, guard_hangs, orphan_stops, orphan_kills;
    _Atomic int32_t  last_end;       /* supervisor: irqf_sup_end_t of the last guard run */
} irqf_sup_region_t;

typedef struct {
    unsigned max_failures;     /* guard failures tolerated inside window_ns */
    uint64_t window_ns;
    uint64_t backoff_min_ns, backoff_max_ns;
} irqf_sup_policy_t;

typedef struct {
    irqf_sup_policy_t pol;
    irqf_sup_state_t  state;
    unsigned          failures;       /* inside the current window */
    uint64_t          window_start_ns;
    uint64_t          backoff_ns;     /* next back-off */
    uint64_t          restart_at_ns;
    uint64_t          started_ns;     /* current guard start */
} irqf_sup_fsm_t;

void             irqf_sup_policy_defaults(irqf_sup_policy_t *p);
void             irqf_sup_init(irqf_sup_fsm_t *f, const irqf_sup_policy_t *p, uint64_t now_ns);
irqf_sup_end_t   irqf_sup_classify(bool exited, int exit_code, bool signaled, bool hang_killed);
bool             irqf_sup_is_failure(irqf_sup_end_t e);
const char      *irqf_sup_state_name(irqf_sup_state_t s);
const char      *irqf_sup_end_name(irqf_sup_end_t e);
/* The guard was spawned. */
void             irqf_sup_on_started(irqf_sup_fsm_t *f, uint64_t now_ns);
/* The guard ended. Moves to STOPPED, GAVE_UP or BACKOFF (restart_at_ns set).
 * A failure always passes through RECOVERING first; the caller cleans up the
 * orphaned driver and then calls irqf_sup_on_recovered(). */
irqf_sup_state_t irqf_sup_on_end(irqf_sup_fsm_t *f, irqf_sup_end_t e, uint64_t now_ns);
irqf_sup_state_t irqf_sup_on_recovered(irqf_sup_fsm_t *f, uint64_t now_ns);
/* BACKOFF and the back-off has elapsed: move to STARTING. */
bool             irqf_sup_restart_due(irqf_sup_fsm_t *f, uint64_t now_ns);
/* Operator stop (SIGTERM). */
void             irqf_sup_on_stop(irqf_sup_fsm_t *f);

#endif
