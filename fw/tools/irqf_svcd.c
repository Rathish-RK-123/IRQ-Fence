/*
 * irqf_svcd.c - irqf-svcd: the IRQ-Fence integration service for drivers that
 * keep ownership of their interrupts (DRIVER_MANAGED / OBSERVED).
 *
 *   irqf-svcd -s state_dir [-n name] [-f conf] [-C ncpu:cap_ppm] [-N] [-S] [-v]
 *   irqf-svcd -s state_dir -I
 *   -s  directory for the per-registration fault records (required)
 *   -n  name_attach path (default irqf/svc -> /dev/name/local/irqf/svc)
 *   -f  configuration file: keys state_dir, service_name, cpu_budget (ncpu:cap_ppm),
 *       strict_state (0/1)
 *   -C  offer per-CPU budget admission (e.g. 4:200000 = 4 CPUs, 20 % each)
 *   -N  do not offer asynchronous notification
 *   -S  strict state: a missing state index means the state was lost; every
 *       registration without a valid record then starts LATCHED (fail safe)
 *   -I  operator: (re)initialise the state index from the records present
 *       (accepts that unlisted records are gone) and exit
 * Refuses to start if another instance already serves the name.
 * Needs the PATHSPACE ability for name_attach (root by default). Owns no
 * interrupt, maps no device memory. SIGTERM/SIGINT stop it; the stop line
 * reports per-message handling time and the CPU time used.
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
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
    bool init_index = false;
    int c;
    while ((c = getopt(argc, argv, "s:n:f:C:NSIv")) != -1) {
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
        case 'S': cfg.strict_state = true; break;
        case 'I': init_index = true; break;
        case 'v': cfg.verbose = true; break;
        default:
            fprintf(stderr, "usage: irqf-svcd -s state_dir [-n name] [-f conf] [-C ncpu:cap_ppm] [-N] [-S] [-v]\n"
                            "       irqf-svcd -s state_dir -I\n");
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
        if ((v = irqf_conf_get(&cf, "strict_state")) != NULL) {
            if (strcmp(v, "1") != 0 && strcmp(v, "0") != 0) {
                fprintf(stderr, "irqf-svcd: config: strict_state expects 0 or 1\n");
                return 2;
            }
            cfg.strict_state = cfg.strict_state || strcmp(v, "1") == 0;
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
    if (init_index) {
        /* Operator decision: the records present ARE the state. */
        static irqf_sidx_t x;
        char msg[300];
        if (mkdir(cfg.state_dir, 0700) != 0 && errno != EEXIST) {
            fprintf(stderr, "irqf-svcd: state directory %s: %s\n", cfg.state_dir, strerror(errno));
            return 1;
        }
        (void)irqf_sidx_load(&x, cfg.state_dir, false, msg, sizeof msg);
        x.status = IRQF_SIDX_OK;
        if (!irqf_sidx_write(&x)) {
            fprintf(stderr, "irqf-svcd: cannot write the state index in %s\n", cfg.state_dir);
            return 1;
        }
        fprintf(stderr, "irqf-svcd: state index of %s initialised: %u registration(s)\n", cfg.state_dir, x.n);
        return 0;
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
    irqf_svc_stats_t ss;
    irqf_svc_stats(&g_svc, &ss);
    /* Process CPU time (all threads). getrusage() on QNX 8.0 reports ru_stime
     * and ru_maxrss as 0, so it is not used; memory is measured with pidin. */
    struct timespec cpu = { 0, 0 };
    (void)clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu);
    fprintf(stderr, "irqf-svcd: stats: handle_ns n=%u min=%llu p50=%llu p95=%llu p99=%llu max=%llu "
            "cpu_ns=%llu persist_writes=%llu persist_ns_max=%llu index_failsafe=%llu\n",
            ss.n, (unsigned long long)ss.min, (unsigned long long)ss.p50, (unsigned long long)ss.p95,
            (unsigned long long)ss.p99, (unsigned long long)ss.max,
            (unsigned long long)cpu.tv_sec * 1000000000ull + (unsigned long long)cpu.tv_nsec,
            (unsigned long long)g_svc.persist_writes, (unsigned long long)g_svc.persist_ns_max,
            (unsigned long long)g_svc.index_failsafe);
    irqf_svc_fini(&g_svc);
    return rc == 0 ? 0 : 1;
}
