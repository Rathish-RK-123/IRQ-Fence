/*
 * irqf_mockdrv.c - irqf-mockdrv: a mock QNX driver that registers with
 * irqf-svcd and services the software mock device (SIMULATED interrupts).
 *
 *   irqf-mockdrv -N name [-n svc] [-m managed|observed] [-c dcaps_hex] [-D]
 *                [-d ms] [-r hz] [-x storm_ms] [-H heal] [-P] [-K n] [-t threads]
 *                [-B cpu:cost_ns] [-k] [-v] [-p] [-W hold_window_ms]
 *   -D  allow degrade to OBSERVED   -K n  exit(3) on the n-th SERVICE directive
 *   -p  poll every 10 ms instead of MsgRegisterEvent notification; a polling
 *       driver should pass -W >= k_defer x 10 ms (e.g. -W 200) or storms are
 *       only rate-limited, never quarantined
 *   -t  run N registrations (name.0 .. name.N-1) in N threads on one connection
 *   -B  request per-CPU budget admission   -k  keep registered at the end
 * Exit: 0 all registrations ok, 1 a registration was refused or errors occurred.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../core/irqf_fsm.h"
#include "../qnx/irqf_mock_driver.h"

#define MAXT 32

static irqf_mockdrv_opts_t g_o[MAXT];
static irqf_mockdrv_res_t g_r[MAXT];
static char g_names[MAXT][IRQF_NAME_MAX];

static void *th(void *arg)
{
    long i = (long)arg;
    (void)irqf_mockdrv_run(&g_o[i], &g_r[i]);
    return NULL;
}

int main(int argc, char **argv)
{
    irqf_mockdrv_opts_t o;
    memset(&o, 0, sizeof o);
    o.mode = IRQF_MODE_DRIVER_MANAGED;
    o.dcaps = IRQF_DCAP_KNOWN;
    o.duration_ms = 2000;
    o.storm_at_ms = -1;
    o.use_notify = true;
    int threads = 1, c;
    while ((c = getopt(argc, argv, "N:n:m:c:Dd:r:x:H:PK:t:B:kvpW:")) != -1) {
        switch (c) {
        case 'N': o.name = optarg; break;
        case 'n': o.svc = optarg; break;
        case 'm': o.mode = strcmp(optarg, "observed") == 0 ? IRQF_MODE_OBSERVED :
                           strcmp(optarg, "owned") == 0 ? IRQF_MODE_OWNED : IRQF_MODE_DRIVER_MANAGED; break;
        case 'c': o.dcaps = (uint32_t)strtoul(optarg, NULL, 16); break;
        case 'D': o.flags |= IRQF_RF_ALLOW_DEGRADE; break;
        case 'd': o.duration_ms = atoi(optarg); break;
        case 'r': o.rate_hz = atoi(optarg); break;
        case 'x': o.storm_at_ms = atoi(optarg); break;
        case 'H': o.heal_after = (uint32_t)atoi(optarg); break;
        case 'P': o.probe_fails = true; break;
        case 'K': o.die_at_service = atoi(optarg); break;
        case 't': threads = atoi(optarg); break;
        case 'B': {
            unsigned cpu; unsigned long long cost;
            if (sscanf(optarg, "%u:%llu", &cpu, &cost) != 2) {
                fprintf(stderr, "irqf-mockdrv: -B cpu:cost_ns\n");
                return 2;
            }
            o.cpu = cpu; o.cost_ns = cost; o.want_scaps |= IRQF_SCAP_CPU_BUDGET;
            break;
        }
        case 'k': o.keep_registered = true; break;
        case 'p': o.use_notify = false; break;
        case 'W': o.hold_window_ns = strtoull(optarg, NULL, 10) * 1000000ull; break;
        case 'v': o.verbose = true; break;
        default:
            fprintf(stderr, "usage: see the header of fw/tools/irqf_mockdrv.c\n");
            return 2;
        }
    }
    if (o.name == NULL || threads < 1 || threads > MAXT) {
        fprintf(stderr, "irqf-mockdrv: -N name required; -t 1..%d\n", MAXT);
        return 2;
    }
    irqf_client_t *conn = NULL;
    if (threads > 1) {
        int e = irqf_client_open(&conn, o.svc);
        if (e != IRQF_OK) {
            fprintf(stderr, "irqf-mockdrv: %s\n", irqf_strerror(e));
            return 1;
        }
    }
    pthread_t t[MAXT];
    for (long i = 0; i < threads; i++) {
        g_o[i] = o;
        g_o[i].conn = conn;
        if (threads > 1) {
            snprintf(g_names[i], sizeof g_names[i], "%s.%ld", o.name, i);
            g_o[i].name = g_names[i];
        }
        pthread_create(&t[i], NULL, th, (void *)i);
    }
    int bad = 0;
    for (long i = 0; i < threads; i++) {
        pthread_join(t[i], NULL);
        irqf_mockdrv_res_t *r = &g_r[i];
        if (r->status != IRQF_OK) {
            printf("mockdrv %s: REFUSED: %s\n", g_o[i].name, irqf_strerror(r->status));
            bad = 1;
            continue;
        }
        printf("mockdrv %s: mode=%u state=%s strikes=%u reason=%u events=%llu(server %llu) services=%llu "
               "probes=%llu notifies=%llu polls=%llu errors=%llu last_err=%d raised=%llu serviced=%llu "
               "proto_viol=%llu line_masked=%d source_on=%d (SIMULATED)\n",
               g_o[i].name, r->rep.mode, irqf_state_name((irqf_state_t)r->tele.state), r->tele.strikes,
               r->tele.reason, (unsigned long long)r->events, (unsigned long long)r->tele.events,
               (unsigned long long)r->services, (unsigned long long)r->probes,
               (unsigned long long)r->notifies, (unsigned long long)r->polls,
               (unsigned long long)r->errors, r->last_err, (unsigned long long)r->raised,
               (unsigned long long)r->serviced, (unsigned long long)r->tele.proto_violations,
               (int)r->line_masked_at_end, (int)r->source_on_at_end);
        bad |= r->errors != 0u;
    }
    if (conn != NULL) {
        irqf_client_close(conn);
    }
    return bad;
}
