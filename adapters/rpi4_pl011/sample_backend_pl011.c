/*
 * sample_backend_pl011.c - HARDWARE backend for the independent sample driver
 * (examples/qnx/irqf_sample_driver): an ARM PL011 UART and its REAL interrupt.
 * Optional Raspberry Pi 4 reference adapter; built only by
 * adapters/rpi4_pl011/build/build_rpi4.sh into out/rpi4/irqf-sample-driver-pl011.
 *
 * The DRIVER process owns the interrupt: it attaches it EXCLUSIVELY with
 * InterruptAttachEvent() (EBUSY if another driver has it - then it does not
 * start; nothing is ever taken over), masks/unmasks it with its own
 * InterruptMask()/InterruptUnmask(), and switches the UART's interrupt causes
 * (UARTIMSC) itself. irqf-svcd only sends directives.
 *
 *   -B base=HEX,vector=N[,loopback=1][,storm=1]
 * No default base or vector. UART0 (0xfe201000, the console) is refused.
 * Traffic: "tx N" writes N bytes; with loopback=1 they come back and raise
 * REAL receive interrupts ([RHI] real hardware interrupt).
 * storm=1 / "storm on" (build with -DIRQF_TEST, loopback only): the transmit
 * cause is enabled and never cleared - a stuck interrupt source on the real
 * line ([SFI] synthetic fault injection). "storm off" removes it.
 * Needs root: I/O privilege, mmap_device_memory, the interrupt attach.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <time.h>
#include "../../include/irqf/irqf_api.h"
#include "../../examples/qnx/irqf_sample_driver/sample_backend.h"
#include "pl011.h"

#define UART0_BASE 0xFE201000ull

typedef struct {
    pl011_t u;
    void *map;
    uint64_t base;
    int vector, id;
    bool masked, loopback, storm, src_on;
    uint32_t src_mask;
    uint64_t selftest_fail, deliveries, mask_calls, unmask_calls, tx_cmd_bytes;
} pl_t;

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Loopback self-test: one byte out, the same byte back (bounded). */
static bool selftest(pl_t *d)
{
    volatile uint32_t *r = d->u.regs;
    uint64_t t0 = mono_ns();
    r[PL011_DR / 4u] = 0x5Au;
    for (;;) {
        if ((r[PL011_FR / 4u] & PL011_FR_RXFE) == 0u) {
            uint32_t b = r[PL011_DR / 4u];
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            return (b & 0xFFFu) == 0x5Au;
        }
        if (mono_ns() - t0 > 5000000ull) {
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] & ~PL011_LCRH_FEN;   /* flush */
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] | PL011_LCRH_FEN;
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            return false;
        }
    }
}

static void prime_storm(pl_t *d)
{
    for (int k = 0; k < 24; k++) {          /* TX level passes down through the trigger */
        (void)pl011_put(&d->u, 0x55u);
    }
}

static int p_open(void **ctx, const char *args, int coid, int prio, int code, char *err, size_t errn)
{
    pl_t *d = calloc(1u, sizeof *d);
    if (d == NULL) {
        snprintf(err, errn, "no memory");
        return -1;
    }
    d->vector = -1;
    d->id = -1;
    char a[160];
    snprintf(a, sizeof a, "%s", args != NULL ? args : "");
    for (char *t = strtok(a, ","); t != NULL; t = strtok(NULL, ",")) {
        unsigned v;
        if (strncmp(t, "base=", 5) == 0) {
            d->base = strtoull(t + 5, NULL, 16);
        } else if (sscanf(t, "vector=%u", &v) == 1) {
            d->vector = (int)v;
        } else if (sscanf(t, "loopback=%u", &v) == 1) {
            d->loopback = v != 0u;
        } else if (sscanf(t, "storm=%u", &v) == 1) {
            d->storm = v != 0u;
        } else {
            snprintf(err, errn, "unknown pl011 backend argument '%s'", t);
            goto fail;
        }
    }
    if (d->base == 0u || d->vector < 0) {
        snprintf(err, errn, "-B base=HEX,vector=N are required (no defaults)");
        goto fail;
    }
    if (d->base == UART0_BASE) {
        snprintf(err, errn, "UART0 (the console) is refused");
        goto fail;
    }
#ifndef IRQF_TEST
    if (d->storm) {
        snprintf(err, errn, "storm=1 needs a build with -DIRQF_TEST");
        goto fail;
    }
#endif
    if (d->storm && !d->loopback) {
        snprintf(err, errn, "storm=1 is only allowed with loopback=1");
        goto fail;
    }
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) {
        snprintf(err, errn, "ThreadCtl(_NTO_TCTL_IO): %s", strerror(errno));
        goto fail;
    }
    uint64_t page = d->base & ~0xFFFull;
    d->map = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, page);
    if (d->map == MAP_FAILED) {
        d->map = NULL;
        snprintf(err, errn, "mmap_device_memory: %s", strerror(errno));
        goto fail;
    }
    pl011_bind(&d->u, (volatile uint32_t *)((uintptr_t)d->map + (uintptr_t)(d->base - page)));
    if (!pl011_probe(&d->u)) {
        snprintf(err, errn, "no plausible PL011 at 0x%" PRIx64, d->base);
        goto fail;
    }
    d->src_mask = PL011_INT_RX | PL011_INT_RT | PL011_INT_OE;
#ifdef IRQF_TEST
    if (d->storm) {
        d->u.test_no_clear = true;
        d->src_mask |= PL011_INT_TX;
    }
#endif
    pl011_source_off(&d->u);                 /* source off before the attach */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, prio, code, 0);
    d->id = InterruptAttachEvent(d->vector, &ev,
                                 _NTO_INTR_FLAGS_EXCLUSIVE | _NTO_INTR_FLAGS_TRK_MSK | _NTO_INTR_FLAGS_NO_UNMASK);
    if (d->id == -1) {
        snprintf(err, errn, "InterruptAttachEvent(%d): %s%s", d->vector, strerror(errno),
                 errno == EBUSY ? " (owned by another driver: never taken over)" : "");
        goto fail;
    }
    d->masked = true;                        /* NO_UNMASK: attached masked */
    if (!pl011_setup(&d->u, 26u, 3u, d->loopback) || (d->loopback && !selftest(d))) {
        snprintf(err, errn, "PL011 setup/self-test failed; not enabling");
        goto fail;
    }
    fprintf(stderr, "sample_backend_pl011: base=0x%" PRIx64 " vector=%d id=%d loopback=%d%s\n", d->base, d->vector,
            d->id, (int)d->loopback, d->storm ? " [SFI: stuck TX cause]" : "");
    *ctx = d;
    return 0;
fail:
    if (d->id != -1) {
        pl011_source_off(&d->u);
        (void)InterruptDetach(d->id);
    }
    if (d->map != NULL) {
        munmap_device_memory(d->map, 0x1000);
    }
    free(d);
    return -1;
}

static int p_mask(void *ctx)
{
    pl_t *d = ctx;
    if (!d->masked) {                        /* InterruptMask nests: keep our own state */
        if (InterruptMask(d->vector, d->id) == -1) {
            return -1;
        }
        d->masked = true;
        d->mask_calls++;
    }
    return 0;
}

static int p_unmask(void *ctx)
{
    pl_t *d = ctx;
    if (d->masked) {
        if (InterruptUnmask(d->vector, d->id) == -1) {
            return -1;
        }
        d->masked = false;
        d->unmask_calls++;
    }
    return 0;
}

static int p_source_off(void *ctx)
{
    pl_t *d = ctx;
    pl011_source_off(&d->u);
    d->src_on = false;
    return 0;
}

static int p_source_on(void *ctx)
{
    pl_t *d = ctx;
    pl011_source_on(&d->u, d->src_mask);
    d->src_on = true;
    if (d->storm) {
        prime_storm(d);
    }
    return 0;
}

static int p_probe(void *ctx)
{
    pl_t *d = ctx;
    bool ok = pl011_probe(&d->u) && pl011_setup(&d->u, 26u, 3u, d->loopback);
    if (ok && d->loopback && !selftest(d)) {
        d->selftest_fail++;
        ok = false;
    }
    return ok ? 1 : 0;
}

static int p_service(void *ctx)
{
    return (int)pl011_service(&((pl_t *)ctx)->u);
}

static void p_delivered(void *ctx)
{
    ((pl_t *)ctx)->deliveries++;
    ((pl_t *)ctx)->masked = true;            /* the kernel masked the line on delivery */
}

static int p_command(void *ctx, const char *cmd)
{
    pl_t *d = ctx;
    unsigned v;
    if (sscanf(cmd, "tx %u", &v) == 1) {
        if (!d->loopback || v > 256u) {
            return -1;
        }
        uint64_t until = mono_ns() + 50000000ull;
        for (unsigned k = 0; k < v && mono_ns() < until;) {
            if (pl011_put(&d->u, (uint8_t)('a' + k % 26u))) {
                k++;
                d->tx_cmd_bytes++;
            }
        }
        return 0;
    }
#ifdef IRQF_TEST
    if (strcmp(cmd, "storm on") == 0 && d->loopback) {
        d->storm = true;
        d->u.test_no_clear = true;
        d->src_mask |= PL011_INT_TX;
        if (d->src_on) {
            pl011_source_on(&d->u, d->src_mask);
            prime_storm(d);
        }
        return 0;
    }
#endif
    if (strcmp(cmd, "storm off") == 0) {
        d->storm = false;
        d->u.test_no_clear = false;
        d->src_mask &= ~(uint32_t)PL011_INT_TX;
        if (d->src_on) {
            pl011_source_on(&d->u, d->src_mask);
        }
        return 0;
    }
    return 1;
}

static int p_status(void *ctx, char *buf, size_t n)
{
    pl_t *d = ctx;
    return snprintf(buf, n,
                    "line_masked=%d\nsource_enabled=%d\ndev_storm=%d\nvector=%d\nbase=0x%" PRIx64 "\nimsc_shadow=0x%x\n"
                    "mis_or=0x%x\nrx_bytes=%" PRIu64 "\ntx_bytes=%" PRIu64 "\ntx_cmd_bytes=%" PRIu64
                    "\nhw_service_calls=%" PRIu64 "\nhw_deliveries=%" PRIu64 "\nkernel_mask_calls=%" PRIu64
                    "\nkernel_unmask_calls=%" PRIu64 "\nselftest_fail=%" PRIu64 "\n",
                    (int)d->masked, (int)d->src_on, (int)d->storm, d->vector, d->base, d->u.imsc, d->u.mis_or,
                    d->u.rx_bytes, d->u.tx_bytes, d->tx_cmd_bytes, d->u.service_calls, d->deliveries,
                    d->mask_calls, d->unmask_calls, d->selftest_fail);
}

static void p_quiesce(void *ctx)
{
    pl011_quiesce_regs(((pl_t *)ctx)->u.regs);   /* async-signal-safe: IMSC = 0 */
}

static void p_close(void *ctx)
{
    pl_t *d = ctx;
    pl011_source_off(&d->u);
    if (d->id != -1) {
        (void)InterruptDetach(d->id);
    }
    munmap_device_memory(d->map, 0x1000);
    free(d);
}

const sample_backend_t sample_backend = {
    "pl011",
    "HARDWARE interrupt: ARM PL011 UART (Raspberry Pi 4 reference adapter)",
    p_open, p_mask, p_unmask, p_source_off, p_source_on, p_probe, p_service,
    p_delivered, p_command, p_status, p_quiesce, p_close
};
