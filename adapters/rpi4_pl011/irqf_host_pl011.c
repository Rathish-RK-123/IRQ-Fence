/*
 * irqf_host_pl011.c - irqf-host-pl011: the GENERIC QNX host (fw/qnx/irqf_host.c)
 * governing an ARM PL011 UART through a device module (irqf_dev_ops_t).
 * Optional reference adapter: Raspberry Pi 4 / BCM2711. Everything specific
 * to that hardware (register layout, base address, the vector, the 48 MHz
 * divisor) lives in this directory; the governance core is not touched.
 *
 *   irqf-host-pl011 -b base_hex -i vector -n /shm -m mirror [-L] [-x] [-d s] [-f conf] [-p prio]
 * There is NO default base or vector: both must be given. -x (synthetic stuck
 * source: TX interrupt enabled, causes never cleared) needs -L (internal
 * loopback) and a build with -DIRQF_TEST. UART0 (0xfe201000) is refused.
 * Needs root for mmap_device_memory, I/O privilege and the interrupt attach.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <unistd.h>
#include "../../core/irqf_config.h"
#include "../../fw/qnx/irqf_host.h"
#include "../../fw/qnx/irqf_qnx_compat.h"
#include "../../fw/qnx/irqf_qnx_line.h"
#include "pl011.h"

typedef struct {
    pl011_t u;
    bool loopback, storm;
    uint32_t src_mask;
    uint64_t selftest_fail;
} pl_dev_t;

static bool selftest(pl_dev_t *d)
{
    volatile uint32_t *r = d->u.regs;
    uint64_t t0 = irqf_qnx_now_ns();
    r[PL011_DR / 4u] = 0x5Au;
    for (;;) {
        uint64_t t = irqf_qnx_now_ns() - t0;
        if ((r[PL011_FR / 4u] & PL011_FR_RXFE) == 0u) {
            uint32_t b = r[PL011_DR / 4u];
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            return (b & 0xFFFu) == 0x5Au;
        }
        if (t > 5000000ull) {
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] & ~PL011_LCRH_FEN;
            r[PL011_LCRH / 4u] = r[PL011_LCRH / 4u] | PL011_LCRH_FEN;
            r[PL011_ICR / 4u] = PL011_INT_ALL;
            return false;
        }
    }
}

static void p_source_off(void *ctx) { pl011_source_off(&((pl_dev_t *)ctx)->u); }

static void p_source_on(void *ctx)
{
    pl_dev_t *d = ctx;
    pl011_source_on(&d->u, d->src_mask);
    if (d->storm) {
        for (int k = 0; k < 24; k++) {       /* TX interrupt fires passing down through 1/2 */
            (void)pl011_put(&d->u, 0x55u);
        }
    }
}

static bool p_probe(void *ctx)
{
    pl_dev_t *d = ctx;
    bool ok = pl011_probe(&d->u) && pl011_setup(&d->u, 26u, 3u, d->loopback);
    if (ok && d->loopback && !selftest(d)) {
        d->selftest_fail++;
        ok = false;
    }
    return ok;
}

static irqf_svc_t p_service(void *ctx) { return pl011_service(&((pl_dev_t *)ctx)->u); }

static const irqf_dev_ops_t pl011_dev_ops = { "pl011", p_source_off, p_source_on, p_probe, p_service };

int main(int argc, char **argv)
{
    irqf_host_cfg_t hc;
    memset(&hc, 0, sizeof hc);
    hc.tag = "irqf-host-pl011";
    hc.prio = 20;
    irqf_cfg_defaults(&hc.cfg);
    uint64_t base = 0u;
    int vector = -1, c;
    pl_dev_t d;
    memset(&d, 0, sizeof d);
    const char *conf = NULL;
    while ((c = getopt(argc, argv, "b:i:n:m:Lxd:f:p:")) != -1) {
        switch (c) {
        case 'b': base = strtoull(optarg, NULL, 16); break;
        case 'i': vector = atoi(optarg); break;
        case 'n': hc.shm_name = optarg; break;
        case 'm': hc.mirror = optarg; break;
        case 'L': d.loopback = true; break;
        case 'x': d.storm = true; break;
        case 'd': hc.duration_s = atoi(optarg); break;
        case 'f': conf = optarg; break;
        case 'p': hc.prio = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: irqf-host-pl011 -b base_hex -i vector -n /shm -m mirror [-L] [-x] [-d s] [-f conf] [-p prio]\n");
            return 2;
        }
    }
    if (conf != NULL) {
        irqf_conf_t cf;
        char err[160];
        if (!irqf_conf_load(&cf, conf, err, sizeof err)) {
            fprintf(stderr, "irqf-host-pl011: config: %s\n", err);
            return 2;
        }
        hc.cfg = cf.cfg;
        unsigned long long v;
        bool present;
        if (!irqf_conf_get_u64(&cf, "vector", &v, &present)) {
            fprintf(stderr, "irqf-host-pl011: config: vector must be a number\n");
            return 2;
        }
        if (present && vector < 0) {
            vector = (int)v;
        }
        const char *b = irqf_conf_get(&cf, "base");
        if (b != NULL && base == 0u) {
            base = strtoull(b, NULL, 16);
        }
        const char *k = irqf_conf_unclaimed(&cf);
        if (k != NULL) {
            fprintf(stderr, "irqf-host-pl011: config: unknown key '%s'\n", k);
            return 2;
        }
    }
    if (base == 0u || vector < 0) {
        fprintf(stderr, "irqf-host-pl011: -b base and -i vector are required (no defaults)\n");
        return 2;
    }
    if (base == 0xFE201000ull) {
        fprintf(stderr, "irqf-host-pl011: UART0 is refused\n");
        return 2;
    }
#ifndef IRQF_TEST
    if (d.storm) {
        fprintf(stderr, "irqf-host-pl011: -x needs a build with -DIRQF_TEST\n");
        return 2;
    }
#endif
    if (d.storm && !d.loopback) {
        fprintf(stderr, "irqf-host-pl011: -x is only allowed with -L\n");
        return 2;
    }
    irqf_qnx_caps_t caps;
    irqf_qnx_caps_probe(&caps);
    char why[256];
    if (!irqf_qnx_require(&caps, IRQF_QNEED_OWNED, why, sizeof why)) {
        fprintf(stderr, "irqf-host-pl011: QNX capabilities %s not starting\n", why);
        return 1;
    }
    irqf_host_t h;
    if (irqf_host_init(&h, &hc) != 0) {
        return 1;
    }
    if (ThreadCtl(_NTO_TCTL_IO, 0) == -1) {
        perror("ThreadCtl(_NTO_TCTL_IO)");
        return 1;
    }
    const uint64_t page = base & ~0xFFFull;
    void *map = mmap_device_memory(NULL, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, page);
    if (map == MAP_FAILED) {
        perror("mmap_device_memory");
        return 1;
    }
    pl011_bind(&d.u, (volatile uint32_t *)((uintptr_t)map + (uintptr_t)(base - page)));
    if (!pl011_probe(&d.u)) {
        fprintf(stderr, "irqf-host-pl011: no plausible PL011 at 0x%" PRIx64 "\n", base);
        return 1;
    }
    d.src_mask = PL011_INT_RX | PL011_INT_RT | PL011_INT_OE;
#ifdef IRQF_TEST
    if (d.storm) {
        d.u.test_no_clear = true;            /* SYNTHETIC stuck source */
        d.src_mask |= PL011_INT_TX;
    }
#endif
    pl011_source_off(&d.u);                  /* G4: source off before attach */
    irqf_qnx_line_t line;
    if (irqf_qnx_line_attach(&line, vector, h.coid, hc.prio, IRQF_HOST_CODE_IRQ) != 0) {
        fprintf(stderr, "irqf-host-pl011: InterruptAttachEvent(%d) refused: %s%s\n", vector, strerror(errno),
                errno == EBUSY ? " (the line is owned by another driver: IRQ-Fence never takes it over)" : "");
        irqf_host_abort(&h);
        return 1;
    }
    if (!pl011_setup(&d.u, 26u, 3u, d.loopback) || (d.loopback && !selftest(&d))) {
        fprintf(stderr, "irqf-host-pl011: PL011 setup/self-test failed; not enabling\n");
        pl011_source_off(&d.u);
        irqf_qnx_line_ops.detach(&line);
        irqf_host_abort(&h);
        return 1;
    }
    fprintf(stderr, "irqf-host-pl011: base=0x%" PRIx64 " vector=%d loopback=%d%s\n", base, vector,
            (int)d.loopback, d.storm ? " [SYNTHETIC STUCK SOURCE]" : "");
    int rc = irqf_host_run(&h, &irqf_qnx_line_ops, &line, &pl011_dev_ops, &d);
    printf("irqf-host-pl011: uart rx_bytes=%" PRIu64 " tx_bytes=%" PRIu64 " selftest_fail=%" PRIu64 "\n",
           d.u.rx_bytes, d.u.tx_bytes, d.selftest_fail);
    return rc;
}
