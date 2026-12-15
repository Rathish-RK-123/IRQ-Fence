/*
 * irqf_mock_dev.h - software device for hardware-free operation and tests.
 *
 * Pure C11 (atomics only). It implements irqf_dev_ops_t (core/irqf_gov.h) and
 * is also what the mock driver client (fw/qnx/irqf_mock_driver.c) services.
 * It is the reference for writing a new device module: nothing in the
 * framework core changes when a device is added.
 *
 * Model: 'pending' interrupt causes; the device asserts its (level) line while
 * causes are pending and its sources are on. A service pass drains every cause
 * present (as a driver drains a FIFO); a probe (device reset) discards stale
 * causes.
 * Fault injection (SYNTHETIC, never a hardware result):
 *   storm        a service pass never clears the cause (stuck source), so the
 *                line re-asserts as soon as it is unmasked
 *   heal_after   the storm stops after this many probes (0 = never: latches)
 *   probe_fails  every probe reports failure
 */
#ifndef IRQF_MOCK_DEV_H
#define IRQF_MOCK_DEV_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include "../../core/irqf_gov.h"

typedef struct {
    _Atomic uint32_t pending;
    _Atomic bool     source_on;
    _Atomic bool     storm;
    _Atomic bool     probe_fails;
    uint32_t         heal_after;    /* probes until a storm heals; 0 = never */
    _Atomic uint64_t raised, serviced, idle_passes, probes;
    /* called (from any thread) whenever the device asserts its line */
    void (*assert_cb)(void *ctx);
    void *assert_ctx;
} irqf_mock_dev_t;

void irqf_mock_init(irqf_mock_dev_t *d, void (*assert_cb)(void *), void *ctx);
/* Raise one interrupt cause (normal traffic). */
void irqf_mock_raise(irqf_mock_dev_t *d);
/* Start a synthetic storm (stuck cause). */
void irqf_mock_storm(irqf_mock_dev_t *d, bool on);
bool irqf_mock_asserted(irqf_mock_dev_t *d);

/* irqf_dev_ops_t implementation; ctx is the irqf_mock_dev_t */
extern const irqf_dev_ops_t irqf_mock_dev_ops;

#endif
