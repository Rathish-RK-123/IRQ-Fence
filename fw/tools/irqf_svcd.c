/*
 * irqf_svcd.c - irqf-svcd: the IRQ-Fence integration service for drivers that
 * keep ownership of their interrupts (DRIVER_MANAGED / OBSERVED).
 *
 *   irqf-svcd -s state_dir [-n name] [-f conf] [-C ncpu:cap_ppm] [-N] [-v]
 *   -s  directory for the per-registration fault records (required)
 *   -n  name_attach path (default irqf/svc -> /dev/name/local/irqf/svc)
 *   -f  configuration file: keys state_dir, service_name, cpu_budget (ncpu:cap_ppm)
 *   -C  offer per-CPU budget admission (e.g. 4:200000 = 4 CPUs, 20 % each)
 *   -N  do not offer asynchronous notification
 * Needs the PATHSPACE ability for name_attach (root by default). Owns no
 * interrupt, maps no device memory. SIGTERM/SIGINT stop it.
 */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../../core/irqf_config.h"
#include "../qnx/irqf_proto.h"
#include "../qnx/irqf_svc_server.h"

static irqf_svcd_t g_svc;

static void *sig_main(void *arg)
{
    sigset_t *set = arg;
    int sig;
    if (sigwait(set, &sig) == 0) {
        irqf_svc_stop(&g_svc);
    }
    return NULL;
}

static bool budget(const char *v, uint32_t *ncpu, uint32_t *cap)
{
    unsigned a = 0, b = 0;
    char tail;
    if (sscanf(v, "%u:%u%c", &a, &b, &tail) != 2 || a == 0u || b == 0u || b > 1000000u) {
        return false;
    }
    *ncpu = a;
    *cap = b;
    return true;
}

int main(int argc, char **argv)
{
    irqf_svc_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.scaps = IRQF_SCAP_KNOWN & ~(uint32_t)IRQF_SCAP_CPU_BUDGET;
    const char *conf = NULL;
    int c;
    while ((c = getopt(argc, argv, "s:n:f:C:Nv")) != -1) {
        switch (c) {
        case 's': cfg.state_dir = optarg; break;
        case 'n': cfg.name = optarg; break;
        case 'f': conf = optarg; break;
        case 'C':
            if (!budget(optarg, &cfg.ncpu, &cfg.cap_ppm)) {
                fprintf(stderr, "irqf-svcd: -C expects ncpu:cap_ppm\n");
                return 2;
            }
            cfg.scaps |= IRQF_SCAP_CPU_BUDGET;
            break;
        case 'N': cfg.scaps &= ~(uint32_t)IRQF_SCAP_NOTIFY; break;
        case 'v': cfg.verbose = true; break;
        default:
            fprintf(stderr, "usage: irqf-svcd -s state_dir [-n name] [-f conf] [-C ncpu:cap_ppm] [-N] [-v]\n");
            return 2;
        }
    }
    static irqf_conf_t cf;
    if (conf != NULL) {
        char err[160];
        if (!irqf_conf_load(&cf, conf, err, sizeof err)) {
            fprintf(stderr, "irqf-svcd: config: %s\n", err);
            return 2;
        }
        const char *v;
        if (cfg.state_dir == NULL && (v = irqf_conf_get(&cf, "state_dir")) != NULL) cfg.state_dir = v;
        if (cfg.name == NULL && (v = irqf_conf_get(&cf, "service_name")) != NULL) cfg.name = v;
        if ((v = irqf_conf_get(&cf, "cpu_budget")) != NULL) {
            if (!budget(v, &cfg.ncpu, &cfg.cap_ppm)) {
                fprintf(stderr, "irqf-svcd: config: cpu_budget expects ncpu:cap_ppm\n");
                return 2;
            }
            cfg.scaps |= IRQF_SCAP_CPU_BUDGET;
        }
        if (cf.policy_keys != 0u) {   /* never accept a setting that would be ignored */
            fprintf(stderr, "irqf-svcd: config: policy keys are per registration (irqf_reg_req_t), not service settings\n");
            return 2;
        }
        const char *k = irqf_conf_unclaimed(&cf);
        if (k != NULL) {
            fprintf(stderr, "irqf-svcd: config: unknown key '%s'\n", k);
            return 2;
        }
    }
    if (cfg.state_dir == NULL) {
        fprintf(stderr, "irqf-svcd: -s state_dir is required (fault records live there)\n");
        return 2;
    }
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    (void)signal(SIGTERM, SIG_DFL);
    (void)signal(SIGINT, SIG_DFL);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    if (irqf_svc_init(&g_svc, &cfg) != 0) {
        return 1;
    }
    pthread_t st;
    pthread_create(&st, NULL, sig_main, &set);
    fprintf(stderr, "irqf-svcd: serving /dev/name/local/%s, state %s, scaps 0x%x\n",
            cfg.name != NULL ? cfg.name : IRQF_SVC_DEFAULT_NAME, cfg.state_dir, g_svc.reg.scaps);
    int rc = irqf_svc_serve(&g_svc);
    fprintf(stderr, "irqf-svcd: stopped: msgs=%llu notifies=%llu notify_failed=%llu disconnects=%llu\n",
            (unsigned long long)g_svc.msgs, (unsigned long long)g_svc.notifies_sent,
            (unsigned long long)g_svc.notify_failed, (unsigned long long)g_svc.disconnects);
    irqf_svc_fini(&g_svc);
    return rc == 0 ? 0 : 1;
}
