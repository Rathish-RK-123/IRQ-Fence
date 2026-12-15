/*
 * irqf_svcctl.c - irqf-svcctl: operator/diagnostic client of irqf-svcd.
 *   irqf-svcctl [-n svc] info | list | tele NAME | history NAME | quarantine NAME [latch] | recover NAME
 * quarantine/recover of a registration you do not own needs root.
 */
#include <stdio.h>
#include <string.h>
#include "../../core/irqf_fsm.h"
#include "../../include/irqf/irqf_client.h"
#include "../../include/irqf/irqf_names.h"

static const char *mode_name(uint32_t m)
{
    return m == IRQF_MODE_DRIVER_MANAGED ? "managed" : m == IRQF_MODE_OBSERVED ? "observed" : "owned";
}

static const char *health_name(uint32_t h)
{
    static const char *n[] = { "ok", "degraded", "failed", "dead" };
    return h < 4u ? n[h] : "?";
}

static void show(const irqf_reg_tele_t *t)
{
    printf("%-20s %-8s %-11s live=%u pid=%u strikes=%u crashes=%u reason=%s health=%s events=%llu passes=%llu "
           "holds=%llu quarantines=%llu probes=%llu svc_max_us=%.1f over_cost=%llu proto_viol=%llu "
           "unadmitted=%llu faults=%llu pending=%u dropped=%llu hb=%llu hb_missed=%llu svc_timeouts=%llu "
           "dir_failed=%llu disconnects=%llu recoveries=%llu registrations=%llu\n",
           t->name, mode_name(t->mode), irqf_state_name((irqf_state_t)t->state), t->live, t->owner_pid,
           t->strikes, t->crashes, irqf_reason_str(t->reason), health_name(t->health),
           (unsigned long long)t->events, (unsigned long long)t->passes,
           (unsigned long long)t->holds, (unsigned long long)t->quarantines, (unsigned long long)t->probes,
           (double)t->svc_ns_max / 1e3, (unsigned long long)t->over_cost,
           (unsigned long long)t->proto_violations, (unsigned long long)t->unadmitted,
           (unsigned long long)t->faults, t->pending, (unsigned long long)t->dropped,
           (unsigned long long)t->heartbeats, (unsigned long long)t->hb_missed,
           (unsigned long long)t->svc_timeouts, (unsigned long long)t->directive_failures,
           (unsigned long long)t->disconnects, (unsigned long long)t->recoveries,
           (unsigned long long)t->registrations);
}

int main(int argc, char **argv)
{
    const char *svc = NULL;
    int i = 1;
    if (argc > 2 && strcmp(argv[1], "-n") == 0) {
        svc = argv[2];
        i = 3;
    }
    if (i >= argc) {
        fprintf(stderr, "usage: irqf-svcctl [-n svc] info | list | tele NAME | history NAME | quarantine NAME [latch] | recover NAME\n");
        return 2;
    }
    irqf_client_t *c;
    int e = irqf_client_open(&c, svc);
    if (e != IRQF_OK) {
        fprintf(stderr, "irqf-svcctl: %s\n", irqf_strerror(e));
        return 1;
    }
    const char *cmd = argv[i];
    int rc = 0;
    if (strcmp(cmd, "info") == 0) {
        irqf_svc_info_t inf;
        e = irqf_client_info(c, &inf);
        if (e == IRQF_OK) {
            printf("api %u scaps 0x%x registrations %u/%u built for _NTO_VERSION %u sentinel %u ms instance 0x%x\n",
                   inf.api_version, inf.scaps, inf.reg_used, inf.reg_max, inf.os_version, inf.sentinel_ms,
                   inf.instance);
        }
    } else if (strcmp(cmd, "list") == 0) {
        irqf_reg_tele_t t[IRQF_REG_MAX];
        uint32_t n = 0;
        e = irqf_client_list(c, t, IRQF_REG_MAX, &n);
        for (uint32_t k = 0; e == IRQF_OK && k < n; k++) {
            show(&t[k]);
        }
        if (e == IRQF_OK) {
            printf("%u registration(s)\n", n);
        }
    } else if (i + 1 < argc) {
        uint32_t h;
        e = irqf_client_lookup(c, argv[i + 1], &h);
        if (e == IRQF_OK) {
            if (strcmp(cmd, "tele") == 0) {
                irqf_reg_tele_t t;
                e = irqf_client_tele(c, h, &t);
                if (e == IRQF_OK) {
                    show(&t);
                }
            } else if (strcmp(cmd, "history") == 0) {
                irqf_hist_t hv[IRQF_HIST_MAX];
                uint32_t n = 0u;
                e = irqf_client_history(c, h, hv, IRQF_HIST_MAX, &n);
                for (uint32_t k = 0; e == IRQF_OK && k < n; k++) {
                    printf("%12.3f ms  %-18s state=%-11s reason=%-16s detail=0x%x\n", (double)hv[k].t_ns / 1e6,
                           irqf_hist_str(hv[k].kind), irqf_state_str(hv[k].state),
                           irqf_reason_str(hv[k].reason), hv[k].detail);
                }
            } else if (strcmp(cmd, "quarantine") == 0) {
                e = irqf_client_quarantine(c, h, i + 2 < argc && strcmp(argv[i + 2], "latch") == 0);
                e = e < 0 ? e : IRQF_OK;
            } else if (strcmp(cmd, "recover") == 0) {
                e = irqf_client_recover(c, h);
                e = e < 0 ? e : IRQF_OK;
            } else {
                fprintf(stderr, "irqf-svcctl: unknown command %s\n", cmd);
                rc = 2;
            }
        }
    } else {
        fprintf(stderr, "irqf-svcctl: %s needs a NAME\n", cmd);
        rc = 2;
    }
    if (e != IRQF_OK) {
        fprintf(stderr, "irqf-svcctl: %s: %s\n", cmd, irqf_strerror(e));
        rc = 1;
    }
    irqf_client_close(c);
    return rc;
}
