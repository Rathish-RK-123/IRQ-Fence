/*
 * irqf_host_mock.c - irqf-host-mock: the generic QNX host governing the
 * software mock device on a SYNTHETIC line. Needs no hardware, no interrupt
 * vector, no I/O privilege and no root. Everything it reports is simulated
 * interrupt behaviour on real QNX scheduling, timers, pulses and shared memory.
 *
 *   irqf-host-mock -n /irqf.mock -m /tmp/mock.rec [-f conf] [-d s] [-r hz]
 *                  [-x ms] [-H n] [-P] [-K n] [-p prio] [-q]
 *   -r hz   normal traffic: one interrupt cause every 1/hz s (timer driven)
 *   -x ms   start a synthetic storm (stuck cause) after ms
 *   -H n    the storm heals after n device probes (default: never -> LATCHED)
 *   -P      every probe fails
 *   -K n    raise SIGSEGV in the n-th service pass (phase SERVICE: guard test)
 */
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <unistd.h>
#include "../../adapters/mock/irqf_mock_dev.h"
#include "../../core/irqf_config.h"
#include "irqf_host.h"
#include "irqf_qnx_line.h"

#define CODE_GEN   (IRQF_HOST_CODE_USER + 0)
#define CODE_STORM (IRQF_HOST_CODE_USER + 1)

static irqf_mock_dev_t g_dev;
static long g_crash_at;
static uint64_t g_svc;

static irqf_svc_t svc_wrap(void *ctx)
{
    g_svc++;
    if (g_crash_at > 0 && g_svc == (uint64_t)g_crash_at) {
        fprintf(stderr, "irqf-host-mock: [SYNTHETIC] raising SIGSEGV in phase SERVICE\n");
        (void)raise(SIGSEGV);
    }
    return irqf_mock_dev_ops.service(ctx);
}

static void user(irqf_host_t *h, int code, int value, void *ctx)
{
    (void)h; (void)value; (void)ctx;
    if (code == CODE_GEN) {
        irqf_mock_raise(&g_dev);
    } else if (code == CODE_STORM) {
        printf("irqf-host-mock: [SYNTHETIC] storm started (stuck cause)\n");
        irqf_mock_storm(&g_dev, true);
    }
}

static long num(const char *s, const char *what)
{
    char *e = NULL;
    long v = strtol(s, &e, 10);
    if (e == s || *e != '\0' || v < 0) {
        fprintf(stderr, "irqf-host-mock: %s: expected a non-negative integer, got '%s'\n", what, s);
        exit(2);
    }
    return v;
}

int main(int argc, char **argv)
{
    irqf_host_cfg_t hc;
    memset(&hc, 0, sizeof hc);
    hc.tag = "irqf-host-mock";
    hc.prio = 20;
    irqf_cfg_defaults(&hc.cfg);
    long rate = 0, storm_ms = -1, heal = 0;
    int probe_fails = 0, c;
    const char *conf = NULL;
    while ((c = getopt(argc, argv, "n:m:f:d:r:x:H:PK:p:q")) != -1) {
        switch (c) {
        case 'n': hc.shm_name = optarg; break;
        case 'm': hc.mirror = optarg; break;
        case 'f': conf = optarg; break;
        case 'd': hc.duration_s = (int)num(optarg, "-d"); break;
        case 'r': rate = num(optarg, "-r"); break;
        case 'x': storm_ms = num(optarg, "-x"); break;
        case 'H': heal = num(optarg, "-H"); break;
        case 'P': probe_fails = 1; break;
        case 'K': g_crash_at = num(optarg, "-K"); break;
        case 'p': hc.prio = (int)num(optarg, "-p"); break;
        case 'q': hc.quiet = true; break;
        default:
            fprintf(stderr, "usage: irqf-host-mock -n /shm -m mirror [-f conf] [-d s] [-r hz] [-x ms] [-H n] [-P] [-K n] [-p prio] [-q]\n");
            return 2;
        }
    }
    if (conf != NULL) {
        irqf_conf_t cf;
        char err[160];
        if (!irqf_conf_load(&cf, conf, err, sizeof err)) {
            fprintf(stderr, "irqf-host-mock: config: %s\n", err);
            return 2;
        }
        hc.cfg = cf.cfg;
        const char *k = irqf_conf_unclaimed(&cf);
        if (k != NULL) {
            fprintf(stderr, "irqf-host-mock: config: unknown key '%s'\n", k);
            return 2;
        }
    }
    if (rate > 100000) {
        fprintf(stderr, "irqf-host-mock: -r at most 100000\n");
        return 2;
    }
    irqf_host_t h;
    if (irqf_host_init(&h, &hc) != 0) {
        return 1;
    }
    h.user = user;
    irqf_mock_init(&g_dev, NULL, NULL);
    g_dev.heal_after = (uint32_t)heal;
    atomic_store(&g_dev.probe_fails, probe_fails != 0);
    irqf_synth_line_t line;
    if (irqf_synth_line_attach(&line, &g_dev, h.coid, hc.prio, IRQF_HOST_CODE_IRQ) != 0) {
        fprintf(stderr, "irqf-host-mock: cannot create the synthetic line\n");
        irqf_host_abort(&h);
        return 1;
    }
    timer_t gt, st;
    if (rate > 0) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, h.coid, hc.prio - 1, CODE_GEN, 0);
        struct itimerspec it;
        memset(&it, 0, sizeof it);
        long ns = 1000000000L / rate;
        it.it_value.tv_sec = ns / 1000000000L;
        it.it_value.tv_nsec = ns % 1000000000L;
        it.it_interval = it.it_value;
        if (timer_create(CLOCK_MONOTONIC, &ev, &gt) != 0 || timer_settime(gt, 0, &it, NULL) != 0) {
            perror("traffic timer");
            return 1;
        }
    }
    if (storm_ms >= 0) {
        struct sigevent ev;
        SIGEV_PULSE_INIT(&ev, h.coid, hc.prio - 1, CODE_STORM, 0);
        struct itimerspec it;
        memset(&it, 0, sizeof it);
        it.it_value.tv_sec = storm_ms / 1000;
        it.it_value.tv_nsec = (storm_ms % 1000) * 1000000L + 1;
        if (timer_create(CLOCK_MONOTONIC, &ev, &st) != 0 || timer_settime(st, 0, &it, NULL) != 0) {
            perror("storm timer");
            return 1;
        }
    }
    irqf_dev_ops_t ops = irqf_mock_dev_ops;
    ops.service = svc_wrap;
    int rc = irqf_host_run(&h, &irqf_synth_line_ops, &line, &ops, &g_dev);
    printf("irqf-host-mock: device raised=%" PRIu64 " serviced=%" PRIu64 " idle=%" PRIu64
           " probes=%" PRIu64 " line_events=%" PRIu64 " (SYNTHETIC)\n",
           (uint64_t)atomic_load(&g_dev.raised), (uint64_t)atomic_load(&g_dev.serviced),
           (uint64_t)atomic_load(&g_dev.idle_passes), (uint64_t)atomic_load(&g_dev.probes), line.delivered);
    return rc;
}
