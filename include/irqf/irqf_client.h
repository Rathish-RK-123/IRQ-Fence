/*
 * irqf_client.h - driver-side integration API (QNX). Link libirqf_client
 * (fw/client/irqf_client.c). Public: a driver needs only include/irqf/.
 *
 * A QNX driver that keeps ownership of its interrupt and registers uses this
 * to let IRQ-Fence govern it (docs/QNX_DRIVER_INTEGRATION.md,
 * docs/DRIVER_API_REFERENCE.md, example: examples/qnx/irqf_sample_driver):
 *
 *   irqf_client_open(&c, NULL);                       // name_open("irqf/svc")
 *   irqf_client_register(c, &req, &rep);              // capability negotiation
 *   irqf_client_execute(c, h, rep.directives, &ops, dev, NULL);   // e.g. SOURCE_ON | UNMASK
 *   loop: on interrupt event (line delivered masked):
 *       d = irqf_client_event(c, h, &pending);        // admission decision
 *       irqf_client_execute(c, h, d, &ops, dev, NULL);
 *   on the registered notify pulse: while ((d = irqf_client_poll(c, h)) > 0) irqf_client_execute(...);
 *   periodically (lease):  irqf_client_heartbeat(c, h, &pending);
 *   on IRQF_E_UNAVAIL:     own safe state; irqf_client_reconnect(c); register again
 *   at exit:               irqf_client_unregister(c, h); irqf_client_close(c);
 *
 * Every call returns >= 0 (directive bits where applicable) or IRQF_E_*.
 * Thread safety: one irqf_client_t may be used by several threads at once
 * (each call is one synchronous MsgSend; reconnect takes a writer lock).
 * Directives for one registration must be executed by one thread at a time
 * (the registration's owner). Failure of the service: IRQF_E_UNAVAIL. A driver
 * should then fall back to its own safe behaviour (keep the line masked or
 * service it ungoverned, as its own safety case requires); IRQ-Fence never
 * leaves it waiting forever: every call is a bounded synchronous exchange
 * with a local server.
 */
#ifndef IRQF_CLIENT_H
#define IRQF_CLIENT_H

#include <stdint.h>
#include <sys/siginfo.h>
#include "irqf_api.h"

typedef struct irqf_client irqf_client_t;

int  irqf_client_open(irqf_client_t **c, const char *svc_name);   /* NULL = "irqf/svc" */
/* Re-open the connection to the same service name (after IRQF_E_UNAVAIL, e.g.
 * a service restart). Handles of the old connection are not valid any more:
 * register again (the registration is restored from its fault record). */
int  irqf_client_reconnect(irqf_client_t *c);
void irqf_client_close(irqf_client_t *c);

int  irqf_client_info(irqf_client_t *c, irqf_svc_info_t *out);
int  irqf_client_register(irqf_client_t *c, const irqf_reg_req_t *req, irqf_reg_rep_t *rep);
int  irqf_client_unregister(irqf_client_t *c, uint32_t h);
int  irqf_client_event(irqf_client_t *c, uint32_t h, uint32_t *pending);
int  irqf_client_service_done(irqf_client_t *c, uint32_t h, uint32_t result, uint64_t dur_ns, uint32_t *pending);
int  irqf_client_probe_done(irqf_client_t *c, uint32_t h, int ok, uint32_t *pending);
int  irqf_client_fault(irqf_client_t *c, uint32_t h, uint32_t kind, int latch);
int  irqf_client_health(irqf_client_t *c, uint32_t h, uint32_t health, uint32_t code);
int  irqf_client_quarantine(irqf_client_t *c, uint32_t h, int latch);
int  irqf_client_recover(irqf_client_t *c, uint32_t h);
int  irqf_client_poll(irqf_client_t *c, uint32_t h);
int  irqf_client_tele(irqf_client_t *c, uint32_t h, irqf_reg_tele_t *out);
int  irqf_client_lookup(irqf_client_t *c, const char *name, uint32_t *h);
int  irqf_client_list(irqf_client_t *c, irqf_reg_tele_t *out, uint32_t max, uint32_t *n);
/* Asynchronous directives: the service delivers 'ev' (e.g. a pulse to the
 * driver's own channel) when directives are queued. The event is registered
 * with MsgRegisterEvent() on this connection first (QNX 8 secure events). */
int  irqf_client_notify(irqf_client_t *c, uint32_t h, struct sigevent *ev);

/* ---- API 2 ------------------------------------------------------------- */
/* Renew the liveness lease (every report renews it as well). */
int  irqf_client_heartbeat(irqf_client_t *c, uint32_t h, uint32_t *pending);
/* The driver could not carry out 'dirs' (IRQF_D_* bits); 'code' is the
 * driver's own detail (e.g. errno). Returns follow-up directives. */
int  irqf_client_directive_failed(irqf_client_t *c, uint32_t h, uint32_t dirs, uint32_t code, uint32_t *pending);
/* Fault history of a registration, oldest first (newest 'max' entries). */
int  irqf_client_history(irqf_client_t *c, uint32_t h, irqf_hist_t *out, uint32_t max, uint32_t *n);

/* Driver operations for irqf_client_execute(). Each runs on the driver's OWN
 * hardware/interrupt; IRQ-Fence never calls them from another process.
 *   mask, unmask, source_off, source_on: 0 = done, -1 = could not be done
 *     (mask/unmask must be idempotent: keep your own masked flag, QNX
 *     InterruptMask/InterruptUnmask calls nest)
 *   probe:   1 = device healthy, 0 = probe failed, -1 = could not run
 *   service: IRQF_SVC_RES_* of one service pass, -1 = could not run
 * A NULL operation counts as "could not be done" if it is ever directed. */
typedef struct {
    int (*mask)(void *ctx);
    int (*unmask)(void *ctx);
    int (*source_off)(void *ctx);
    int (*source_on)(void *ctx);
    int (*probe)(void *ctx);
    int (*service)(void *ctx);
} irqf_drv_ops_t;

typedef struct {
    uint64_t sets, services, probes, failures, advisories;
    uint32_t failed_bits;          /* OR of every directive bit that failed */
    uint64_t svc_ns_last;          /* duration of the last service pass */
} irqf_exec_stats_t;

/* Carry out 'dirs' in bit order (MASK, SOURCE_OFF, PROBE, SERVICE, SOURCE_ON,
 * UNMASK), report PROBE/SERVICE results (with the measured service duration),
 * report failed operations, and follow every directive set those reports
 * return. ADVISORY sets are not executed. Returns IRQF_OK or the last error.
 * 'st' may be NULL; it is accumulated, not cleared. */
int  irqf_client_execute(irqf_client_t *c, uint32_t h, int dirs, const irqf_drv_ops_t *ops,
                         void *ctx, irqf_exec_stats_t *st);

const char *irqf_strerror(int e);

#endif
