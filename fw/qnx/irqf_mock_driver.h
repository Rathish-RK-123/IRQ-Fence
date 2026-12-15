/*
 * irqf_mock_driver.h - a complete DRIVER_MANAGED (or OBSERVED) QNX driver
 * written against the public client API, servicing the software mock device
 * on a synthetic line. It is the executable reference for
 * docs/QNX_DRIVER_INTEGRATION.md, the engine of the irqf-mockdrv tool and of
 * the QNX integration tests. Its interrupts are SIMULATED.
 */
#ifndef IRQF_MOCK_DRIVER_H
#define IRQF_MOCK_DRIVER_H

#include <stdbool.h>
#include <stdint.h>
#include "../../include/irqf/irqf_client.h"

typedef struct {
    const char *svc;          /* service name; NULL = default */
    irqf_client_t *conn;      /* shared connection, or NULL to open one */
    const char *name;
    uint32_t mode, dcaps, want_scaps, flags, cpu;
    uint64_t cost_ns;
    uint64_t hold_window_ns;  /* policy override; 0 = default. A POLLING driver needs >= k_defer x poll period */
    int  duration_ms;
    int  rate_hz;             /* normal traffic */
    int  storm_at_ms;         /* < 0: no storm */
    uint32_t heal_after;      /* probes until the storm heals; 0 = never */
    bool probe_fails;
    int  die_at_service;      /* > 0: _exit(3) on the n-th SERVICE directive (own process only) */
    bool use_notify;          /* else poll every 10 ms */
    bool keep_registered;     /* do not unregister at the end */
    int  prio;
    bool verbose;
} irqf_mockdrv_opts_t;

typedef struct {
    int status;               /* registration status */
    irqf_reg_rep_t rep;
    irqf_reg_tele_t tele;     /* fetched just before unregistering */
    uint64_t events, services, probes, polls, notifies, directive_sets, errors, advisories;
    int last_err;
    uint64_t raised, serviced;
    bool line_masked_at_end, source_on_at_end;
} irqf_mockdrv_res_t;

int irqf_mockdrv_run(const irqf_mockdrv_opts_t *o, irqf_mockdrv_res_t *r);

#endif
