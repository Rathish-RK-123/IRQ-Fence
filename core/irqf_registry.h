/*
 * irqf_registry.h - portable registry of driver integrations (framework core).
 *
 * Pure C11, no OS calls: time, persistence and notification are supplied by
 * the caller through irqf_reg_env_t. The QNX integration service
 * (fw/qnx/irqf_svc_server.c) wraps it with message passing; host tests drive
 * it directly with mock drivers (tests/test_framework.c).
 *
 * One governor per registration: the existing six-state FSM and token bucket
 * (core/irqf_fsm.c) in DRIVER_MANAGED mode, a token-bucket storm detector in
 * OBSERVED mode. FSM actions are translated into directives (irqf_api.h) that
 * the registered driver carries out on its own hardware; IRQ-Fence itself
 * never touches a register or an interrupt it does not own.
 *
 * Concurrency contract: NOT thread-safe. The owner serialises all calls (the
 * QNX service does so by receiving one message at a time on one channel).
 *
 * Ownership contract: every mutating call names the caller (an opaque 64-bit
 * id, the QNX service uses the server connection id). Only the registering
 * caller may report for, re-configure or unregister a registration.
 * IRQF_CALLER_OPERATOR may additionally quarantine, recover and read.
 */
#ifndef IRQF_REGISTRY_H
#define IRQF_REGISTRY_H

#include <stdbool.h>
#include <stdint.h>
#include "../include/irqf/irqf_api.h"
#include "irqf_fsm.h"
#include "../ledger/irqf_ledger.h"
#include "../telemetry/irqf_record.h"

#define IRQF_CALLER_OPERATOR UINT64_MAX
#define IRQF_REG_QLEN        8u      /* queued asynchronous directive sets per registration */
#define IRQF_SENTINEL_NS     50000000ull
#define IRQF_PROTO_LIMIT     8u      /* consecutive protocol violations that quarantine (contract) */
#define IRQF_LIVENESS_MIN_NS 1000000ull

/* Record store, e.g. irqf_mirror files on QNX, memory in tests. */
typedef enum { IRQF_STORE_ABSENT = 0, IRQF_STORE_OK = 1, IRQF_STORE_CORRUPT = -1 } irqf_store_st_t;

typedef struct {
    irqf_store_st_t (*load)(void *ctx, const char *name, irqf_rec_t *out);
    bool            (*save)(void *ctx, const char *name, const irqf_rec_t *rec);
    /* A registration got queued directives: wake its driver (may be NULL). */
    void            (*notify)(void *ctx, uint32_t handle);
    void *ctx;
    /* A fault-history entry was recorded (may be NULL): logging only. */
    void            (*hist)(void *ctx, uint32_t handle, const char *name, const irqf_hist_t *e);
} irqf_reg_env_t;

/* Lifetime of a registration name in this service instance (API 2). */
typedef struct {
    irqf_hist_t h[IRQF_HIST_MAX];
    uint32_t n;
    uint64_t heartbeats, hb_missed, svc_timeouts, directive_failures, disconnects,
             recoveries, registrations, late_reports;
} irqf_reg_life_t;

typedef struct {
    bool     used;
    bool     live;             /* owner connected */
    uint32_t gen;
    uint64_t owner;
    irqf_reg_req_t req;
    uint32_t mode, dcaps, scaps;
    irqf_fsm_t fsm;            /* DRIVER_MANAGED and OBSERVED (OBSERVED: state/strikes/counters only) */
    irqf_bucket_t obs_bucket;  /* OBSERVED storm detector */
    uint32_t obs_holds;
    uint64_t obs_win_ns;
    uint64_t obs_until_ns;     /* OBSERVED: advisory quarantine ends */
    bool     probe_pending;    /* a PROBE directive awaits probe_done */
    uint32_t ledger_id;
    uint32_t health, health_code;
    irqf_region_t rec;         /* produces CRC-protected records (two copies) */
    uint32_t q[IRQF_REG_QLEN];
    uint32_t qh, qn;
    uint64_t svc_reports, svc_ns_total, svc_ns_max, over_cost, proto_violations,
             unadmitted, faults, dropped;
    /* API 2: identity, liveness, contract, history */
    uint32_t owner_pid, owner_uid;
    uint64_t last_report_ns;   /* any report from the owner renews the lease */
    bool     hb_late;          /* lease missed, not yet renewed */
    uint64_t work_since_ns;    /* SERVICE/PROBE directive issued at */
    bool     late_svc, late_probe;   /* timed out; a late report is expected */
    uint32_t proto_run;        /* consecutive protocol violations */
    irqf_state_t seen_state;   /* last state recorded in the history (DEFERRED ignored) */
    irqf_reg_life_t life;      /* kept when a dead registration is adopted */
} irqf_reg_slot_t;

typedef struct {
    irqf_reg_slot_t s[IRQF_REG_MAX];
    uint32_t scaps;            /* what this instance offers */
    bool     ledger_on;
    irqf_ledger_t ledger;
    irqf_reg_env_t env;
    uint64_t next_sentinel_ns;
    uint32_t os_version;
    uint32_t instance;         /* irqf_reg_seed(): differs between service starts */
} irqf_registry_t;

/* scaps: IRQF_SCAP_* offered. CPU_BUDGET needs ncpu > 0 and cap_ppm > 0. */
void irqf_reg_init(irqf_registry_t *r, uint32_t scaps, const irqf_reg_env_t *env,
                   uint32_t ncpu, uint32_t cap_ppm, uint64_t now_ns);

/* Capability negotiation + registration. Always fills rep->status. The driver
 * must register with its line masked and the device's causes off, then carry
 * out rep->directives. */
int  irqf_reg_register(irqf_registry_t *r, uint64_t caller, const irqf_reg_req_t *req,
                       uint64_t now_ns, irqf_reg_rep_t *rep);
/* Same, with the identity of the registering process (QNX: ConnectClientInfo).
 * Identity rule: a registration left by a dead owner is adopted only by the
 * same effective uid or by uid 0 (IRQF_E_PERM otherwise). IRQF_UID_UNKNOWN
 * disables the rule (host tests). */
int  irqf_reg_register_id(irqf_registry_t *r, uint64_t caller, uint32_t pid, uint32_t uid,
                          const irqf_reg_req_t *req, uint64_t now_ns, irqf_reg_rep_t *rep);
int  irqf_reg_unregister(irqf_registry_t *r, uint64_t caller, uint32_t handle);
/* Make handles of a previous service instance stale (call once after init). */
void irqf_reg_seed(irqf_registry_t *r, uint32_t seed);

/* Driver reports. Each returns >= 0 (directive bits) or IRQF_E_*. */
int  irqf_reg_event(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns);
int  irqf_reg_service_done(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                           uint64_t now_ns, uint32_t result, uint64_t dur_ns);
int  irqf_reg_probe_done(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                         uint64_t now_ns, bool ok);
int  irqf_reg_fault(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                    uint64_t now_ns, uint32_t kind, bool latch);
int  irqf_reg_health(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                     uint64_t now_ns, uint32_t health, uint32_t code);
int  irqf_reg_quarantine(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                         uint64_t now_ns, bool latch);
int  irqf_reg_recover(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns);
/* Next queued asynchronous directive set (0 if none). */
int  irqf_reg_poll(irqf_registry_t *r, uint64_t caller, uint32_t handle);
/* API 2. Heartbeat: renews the lease (every report does). */
int  irqf_reg_heartbeat(irqf_registry_t *r, uint64_t caller, uint32_t handle, uint64_t now_ns);
/* API 2. The driver could not carry out 'dirs' (IRQF_D_* bits). A failed MASK
 * or SOURCE_OFF means IRQ-Fence cannot contain the source: the registration
 * LATCHES. A failed PROBE is a failed probe, a failed SERVICE a HAL error, a
 * failed SOURCE_ON/UNMASK a quarantine. Returns follow-up directives. */
int  irqf_reg_directive_failed(irqf_registry_t *r, uint64_t caller, uint32_t handle,
                               uint64_t now_ns, uint32_t dirs, uint32_t code);
/* API 2. Fault history, oldest first; any caller may read. */
int  irqf_reg_history(const irqf_registry_t *r, uint32_t handle, irqf_hist_t *out,
                      uint32_t max, uint32_t *n);

/* Telemetry: any caller may read. */
int  irqf_reg_tele(const irqf_registry_t *r, uint32_t handle, uint64_t now_ns, irqf_reg_tele_t *out);
/* Handle by name, or IRQF_E_NOENT. */
int  irqf_reg_lookup(const irqf_registry_t *r, const char *name, uint32_t *handle);
void irqf_reg_info(const irqf_registry_t *r, irqf_svc_info_t *out);

/* The owner went away (QNX: disconnect pulse). Its registrations stay (state
 * and record are kept for a re-registration under the same name). A death
 * while a SERVICE or PROBE directive was outstanding is device evidence
 * (invariant I1): crashes++, and crash_limit of them latch. */
void irqf_reg_owner_gone(irqf_registry_t *r, uint64_t owner, uint64_t now_ns);

/* Timers: backoff/probe/token deadlines, the 50 ms sentinel and (API 2) the
 * heartbeat lease and service timeout. Call at or after
 * irqf_reg_next_deadline(). Directives produced here are queued and
 * env.notify() is called. A missed lease or a timed-out directive
 * quarantines (reason HEARTBEAT / SVC_TIMEOUT): the service cannot mask a line
 * it does not own, so the queued MASK|SOURCE_OFF is carried out when (if) the
 * driver runs again, and the registration stops being admitted meanwhile. */
void     irqf_reg_tick(irqf_registry_t *r, uint64_t now_ns);
uint64_t irqf_reg_next_deadline(const irqf_registry_t *r);

/* Handle helpers */
static inline uint32_t irqf_reg_handle_idx(uint32_t h) { return h & 0xFFu; }

#endif
