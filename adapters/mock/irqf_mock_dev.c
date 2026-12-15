/* irqf_mock_dev.c - see irqf_mock_dev.h. Portable C11. */
#include <string.h>
#include "irqf_mock_dev.h"

static void notify_if_asserted(irqf_mock_dev_t *d)
{
    if (d->assert_cb != NULL && irqf_mock_asserted(d)) {
        d->assert_cb(d->assert_ctx);
    }
}

void irqf_mock_init(irqf_mock_dev_t *d, void (*assert_cb)(void *), void *ctx)
{
    atomic_init(&d->pending, 0u);
    atomic_init(&d->source_on, false);
    atomic_init(&d->storm, false);
    atomic_init(&d->probe_fails, false);
    d->heal_after = 0u;
    atomic_init(&d->raised, 0u);
    atomic_init(&d->serviced, 0u);
    atomic_init(&d->idle_passes, 0u);
    atomic_init(&d->probes, 0u);
    d->assert_cb = assert_cb;
    d->assert_ctx = ctx;
}

bool irqf_mock_asserted(irqf_mock_dev_t *d)
{
    return atomic_load(&d->source_on) && atomic_load(&d->pending) != 0u;
}

void irqf_mock_raise(irqf_mock_dev_t *d)
{
    atomic_fetch_add(&d->raised, 1u);
    atomic_fetch_add(&d->pending, 1u);
    notify_if_asserted(d);
}

void irqf_mock_storm(irqf_mock_dev_t *d, bool on)
{
    atomic_store(&d->storm, on);
    if (on && atomic_load(&d->pending) == 0u) {
        atomic_store(&d->pending, 1u);
    }
    notify_if_asserted(d);
}

static void m_source_off(void *ctx)
{
    irqf_mock_dev_t *d = ctx;
    atomic_store(&d->source_on, false);
}

static void m_source_on(void *ctx)
{
    irqf_mock_dev_t *d = ctx;
    atomic_store(&d->source_on, true);
    notify_if_asserted(d);
}

static bool m_probe(void *ctx)
{
    irqf_mock_dev_t *d = ctx;
    uint64_t n = atomic_fetch_add(&d->probes, 1u) + 1u;
    if (atomic_load(&d->storm) && d->heal_after != 0u && n >= d->heal_after) {
        atomic_store(&d->storm, false);   /* the reset cleared the fault */
    }
    /* a device reset discards stale causes; a stuck cause survives it */
    atomic_store(&d->pending, atomic_load(&d->storm) ? 1u : 0u);
    return !atomic_load(&d->probe_fails);
}

static irqf_svc_t m_service(void *ctx)
{
    irqf_mock_dev_t *d = ctx;
    uint32_t p = atomic_load(&d->pending);
    if (p == 0u) {
        atomic_fetch_add(&d->idle_passes, 1u);
        return IRQF_SVC_IDLE;
    }
    atomic_fetch_add(&d->serviced, 1u);
    if (!atomic_load(&d->storm)) {
        atomic_fetch_sub(&d->pending, p);  /* drain every cause present (like a FIFO drain); */
    }                                       /* causes raised meanwhile stay pending            */
    return IRQF_SVC_PRODUCTIVE;
}

const irqf_dev_ops_t irqf_mock_dev_ops = {
    "mock", m_source_off, m_source_on, m_probe, m_service
};
