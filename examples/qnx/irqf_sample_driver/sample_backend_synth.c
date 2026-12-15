/*
 * sample_backend_synth.c - SYNTHETIC event source for irqf-sample-driver.
 *
 * NOT a hardware interrupt. A software device model with a level-triggered
 * software "line":
 *   - a generator thread raises a device cause at rate_hz while the device's
 *     interrupt source is enabled;
 *   - a raised cause is delivered as a pulse to the driver's channel if the
 *     line is unmasked, and the line is then masked (as the QNX kernel does
 *     for InterruptAttachEvent);
 *   - unmasking with a cause still pending re-delivers at once (level);
 *   - "storm on" makes the cause stuck: service cannot clear it, so the line
 *     re-asserts on every unmask - an interrupt storm in software;
 *   - probe resets the device (clears causes); a stuck cause survives a
 *     reset until "storm off" (the fault is "in the hardware").
 * Commands: storm on|off, rate HZ, burst N, svc-us US, probe-fail on|off.
 * Arguments (-B): rate=HZ,svc_us=US,storm=0|1
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>
#include "irqf/irqf_api.h"
#include "sample_backend.h"

typedef struct {
    pthread_mutex_t mu;
    int coid, prio, code;
    bool attached, masked, src_on, storm, probe_fail;
    uint32_t pending;
    atomic_uint rate_hz;
    atomic_uint svc_us;
    atomic_bool run;
    pthread_t gen;
    uint64_t raised, delivered, serviced, idle, resets;
} synth_t;

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void deliver_locked(synth_t *d)
{
    if (d->attached && !d->masked && d->src_on && (d->pending > 0u || d->storm)) {
        d->masked = true;                    /* "kernel" masks on delivery */
        d->delivered++;
        (void)MsgSendPulse(d->coid, d->prio, d->code, 0);
    }
}

static void raise_locked(synth_t *d)
{
    if (d->src_on) {
        d->pending++;
        d->raised++;
        deliver_locked(d);
    }
}

static void *gen_main(void *arg)
{
    synth_t *d = arg;
    while (atomic_load(&d->run)) {
        unsigned hz = atomic_load(&d->rate_hz);
        struct timespec ts = { 0, 10000000L };
        if (hz > 0u) {
            long ns = 1000000000L / (long)hz;
            ts.tv_sec = ns / 1000000000L;
            ts.tv_nsec = ns % 1000000000L;
        }
        nanosleep(&ts, NULL);
        if (hz > 0u) {
            pthread_mutex_lock(&d->mu);
            raise_locked(d);
            pthread_mutex_unlock(&d->mu);
        }
    }
    return NULL;
}

static int s_open(void **ctx, const char *args, int coid, int prio, int code, char *err, size_t errn)
{
    synth_t *d = calloc(1u, sizeof *d);
    if (d == NULL) {
        snprintf(err, errn, "no memory");
        return -1;
    }
    pthread_mutex_init(&d->mu, NULL);
    d->coid = coid;
    d->prio = prio;
    d->code = code;
    d->attached = true;
    d->masked = true;                        /* attached masked, source off (G4) */
    d->src_on = false;
    atomic_store(&d->rate_hz, 0u);
    atomic_store(&d->svc_us, 20u);
    if (args != NULL) {
        char a[128];
        snprintf(a, sizeof a, "%s", args);
        for (char *t = strtok(a, ","); t != NULL; t = strtok(NULL, ",")) {
            unsigned v;
            if (sscanf(t, "rate=%u", &v) == 1) {
                atomic_store(&d->rate_hz, v);
            } else if (sscanf(t, "svc_us=%u", &v) == 1) {
                atomic_store(&d->svc_us, v);
            } else if (sscanf(t, "storm=%u", &v) == 1) {
                d->storm = v != 0u;
            } else {
                snprintf(err, errn, "unknown synthetic backend argument '%s'", t);
                free(d);
                return -1;
            }
        }
    }
    atomic_store(&d->run, true);
    if (pthread_create(&d->gen, NULL, gen_main, d) != 0) {
        snprintf(err, errn, "generator thread: %s", strerror(errno));
        free(d);
        return -1;
    }
    *ctx = d;
    return 0;
}

static int s_mask(void *ctx)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    d->masked = true;
    pthread_mutex_unlock(&d->mu);
    return 0;
}

static int s_unmask(void *ctx)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    d->masked = false;
    deliver_locked(d);                       /* level-triggered: re-asserts at once */
    pthread_mutex_unlock(&d->mu);
    return 0;
}

static int s_source_off(void *ctx)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    d->src_on = false;
    pthread_mutex_unlock(&d->mu);
    return 0;
}

static int s_source_on(void *ctx)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    d->src_on = true;
    deliver_locked(d);
    pthread_mutex_unlock(&d->mu);
    return 0;
}

static int s_probe(void *ctx)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    d->resets++;
    d->pending = 0u;                         /* reset clears latched causes ... */
    bool ok = !d->probe_fail;                /* ... a stuck cause (storm) stays */
    pthread_mutex_unlock(&d->mu);
    return ok ? 1 : 0;
}

static int s_service(void *ctx)
{
    synth_t *d = ctx;
    uint64_t until = mono_ns() + (uint64_t)atomic_load(&d->svc_us) * 1000ull;
    while (mono_ns() < until) {
        /* busy: the time a real handler spends on the device */
    }
    pthread_mutex_lock(&d->mu);
    int r;
    if (d->storm || d->pending > 0u) {
        d->pending = 0u;                     /* a stuck cause re-asserts anyway */
        d->serviced++;
        r = (int)IRQF_SVC_RES_PRODUCTIVE;
    } else {
        d->idle++;
        r = (int)IRQF_SVC_RES_IDLE;
    }
    pthread_mutex_unlock(&d->mu);
    return r;
}

static void s_delivered(void *ctx)
{
    (void)ctx;                               /* masked already at delivery */
}

static int s_command(void *ctx, const char *cmd)
{
    synth_t *d = ctx;
    unsigned v;
    int rc = 0;
    pthread_mutex_lock(&d->mu);
    if (strcmp(cmd, "storm on") == 0) {
        d->storm = true;
        deliver_locked(d);
    } else if (strcmp(cmd, "storm off") == 0) {
        d->storm = false;
    } else if (strcmp(cmd, "probe-fail on") == 0) {
        d->probe_fail = true;
    } else if (strcmp(cmd, "probe-fail off") == 0) {
        d->probe_fail = false;
    } else if (sscanf(cmd, "rate %u", &v) == 1) {
        atomic_store(&d->rate_hz, v);
    } else if (sscanf(cmd, "svc-us %u", &v) == 1) {
        atomic_store(&d->svc_us, v);
    } else if (sscanf(cmd, "burst %u", &v) == 1) {
        for (unsigned k = 0; k < v && k < 100000u; k++) {
            raise_locked(d);
        }
    } else {
        rc = 1;
    }
    pthread_mutex_unlock(&d->mu);
    return rc;
}

static int s_status(void *ctx, char *buf, size_t n)
{
    synth_t *d = ctx;
    pthread_mutex_lock(&d->mu);
    int k = snprintf(buf, n,
                     "line_masked=%d\nsource_enabled=%d\ndev_storm=%d\ndev_pending=%u\ndev_raised=%llu\n"
                     "dev_delivered=%llu\ndev_serviced=%llu\ndev_idle=%llu\ndev_resets=%llu\nrate_hz=%u\nsvc_us=%u\n",
                     (int)d->masked, (int)d->src_on, (int)d->storm, d->pending,
                     (unsigned long long)d->raised, (unsigned long long)d->delivered,
                     (unsigned long long)d->serviced, (unsigned long long)d->idle,
                     (unsigned long long)d->resets, atomic_load(&d->rate_hz), atomic_load(&d->svc_us));
    pthread_mutex_unlock(&d->mu);
    return k;
}

static void s_close(void *ctx)
{
    synth_t *d = ctx;
    atomic_store(&d->run, false);
    pthread_join(d->gen, NULL);
    pthread_mutex_lock(&d->mu);
    d->attached = false;
    d->masked = true;
    d->src_on = false;
    pthread_mutex_unlock(&d->mu);
    free(d);
}

const sample_backend_t sample_backend = {
    "synthetic",
    "SYNTHETIC software event source (no hardware interrupt)",
    s_open, s_mask, s_unmask, s_source_off, s_source_on, s_probe, s_service,
    s_delivered, s_command, s_status, NULL, s_close
};
