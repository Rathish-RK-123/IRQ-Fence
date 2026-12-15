/*
 * irqf_client.h - driver-side integration API (QNX). Link fw/client/irqf_client.c.
 *
 * A QNX driver that keeps ownership of its interrupt and registers uses this
 * to let IRQ-Fence govern it (docs/QNX_DRIVER_INTEGRATION.md):
 *
 *   irqf_client_open(&c, NULL);                       // name_open("irqf/svc")
 *   irqf_client_register(c, &req, &rep);              // capability negotiation
 *   execute(rep.directives);                          // e.g. SOURCE_ON | UNMASK
 *   loop: on interrupt event (line delivered masked):
 *       d = irqf_client_event(c, h, &pending);        // admission decision
 *       execute(d): MASK, SOURCE_OFF, PROBE (-> probe_done), SERVICE
 *                   (-> service_done), SOURCE_ON, UNMASK - in that bit order
 *   on the registered notify pulse: while ((d = irqf_client_poll(c, h)) > 0) execute(d);
 *
 * Every call returns >= 0 (directive bits where applicable) or IRQF_E_*.
 * Thread safety: one irqf_client_t may be used by several threads at once
 * (each call is one synchronous MsgSend). Directives for one registration
 * must be executed by one thread at a time (the registration's owner).
 * Failure of the service: IRQF_E_UNAVAIL. A driver should then fall back to
 * its own safe behaviour (keep the line masked or service it ungoverned, as
 * its own safety case requires); IRQ-Fence never leaves it waiting forever:
 * every call is a bounded synchronous exchange with a local server.
 */
#ifndef IRQF_CLIENT_H
#define IRQF_CLIENT_H

#include <stdint.h>
#include <sys/siginfo.h>
#include "irqf_api.h"

typedef struct irqf_client irqf_client_t;

int  irqf_client_open(irqf_client_t **c, const char *svc_name);   /* NULL = "irqf/svc" */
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

const char *irqf_strerror(int e);

#endif
