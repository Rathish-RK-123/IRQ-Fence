/*
 * irqf_svc_server.h - the IRQ-Fence integration service (irqf-svcd) as a
 * library, so that tests can run it in a thread of their own process.
 *
 * QNX interfaces: name_attach() (channel registered under /dev/name/local),
 * MsgReceive()/MsgReply()/MsgError(), disconnect pulses (client death),
 * ConnectClientInfo() (operator check: effective uid 0), MsgDeliverEvent()
 * (asynchronous directives to a registered event), timer_create() pulse for
 * the registry's deadlines. It owns no interrupt and maps no device memory.
 */
#ifndef IRQF_SVC_SERVER_H
#define IRQF_SVC_SERVER_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/dispatch.h>
#include "../../core/irqf_registry.h"
#include "irqf_state_index.h"

typedef struct {
    const char *name;        /* name_attach path, default IRQF_SVC_DEFAULT_NAME */
    const char *state_dir;   /* fault records: <state_dir>/<registration>.rec */
    uint32_t    scaps;       /* offered IRQF_SCAP_* (CPU_BUDGET needs ncpu/cap) */
    uint32_t    ncpu;
    uint32_t    cap_ppm;
    bool        verbose;
    bool        strict_state;  /* a missing state index means "state lost": fail safe (irqf_state_index.h) */
} irqf_svc_cfg_t;

/* Per-message handling time (MsgReceive return -> reply sent), ClockCycles. */
#define IRQF_SVC_STAT_RING 65536u

typedef struct {
    irqf_svc_cfg_t cfg;
    name_attach_t *att;
    int coid;                /* side connection to our own channel (timer, stop) */
    timer_t tid;
    irqf_registry_t reg;
    irqf_sidx_t idx;         /* which names have a fault record */
    struct { bool armed; rcvid_t rcvid; struct sigevent ev; } notify[IRQF_REG_MAX];
    uint64_t msgs, notifies_sent, notify_failed, disconnects, hist_events, index_failsafe;
    uint64_t persist_writes, persist_ns_total, persist_ns_max;   /* synchronous record writes */
    uint32_t stat_n;         /* samples recorded (ring keeps the last IRQF_SVC_STAT_RING) */
    uint32_t *stat_cc;       /* handling time of each message in ClockCycles */
} irqf_svcd_t;

/* Summary of the handling-time ring: n, min/p50/p95/p99/max in ns. */
typedef struct { uint32_t n; uint64_t min, p50, p95, p99, max; } irqf_svc_stats_t;
void irqf_svc_stats(const irqf_svcd_t *s, irqf_svc_stats_t *o);

/* name_attach + timer. 0 or -1 (message printed). */
int  irqf_svc_init(irqf_svcd_t *s, const irqf_svc_cfg_t *cfg);
/* Serve until irqf_svc_stop(); returns 0. */
int  irqf_svc_serve(irqf_svcd_t *s);
/* From any thread of the same process. */
void irqf_svc_stop(irqf_svcd_t *s);
void irqf_svc_fini(irqf_svcd_t *s);

#endif
