/*
 * irqf_names.h - printable names for the numeric values of the public driver
 * integration API (irqf_api.h). Header-only, pure C11: usable by a driver, by
 * the service and by tools without linking anything.
 *
 * The state and reason numbers are those of core/irqf_fsm.h (irqf_state_t,
 * irqf_reason_t); they are part of the wire contract and are repeated here so
 * that a driver needs only the public headers.
 */
#ifndef IRQF_NAMES_H
#define IRQF_NAMES_H

#include <stdint.h>
#include "irqf_api.h"

/* irqf_state_t */
static inline const char *irqf_state_str(uint32_t s)
{
    static const char *const n[] = { "ARMED", "DEFERRED", "QUARANTINED", "PROBING", "LATCHED", "STOPPING" };
    return s < sizeof n / sizeof n[0] ? n[s] : "?";
}

/* irqf_reason_t */
static inline const char *irqf_reason_str(uint32_t r)
{
    static const char *const n[] = {
        "none", "defer-limit", "stuck", "hal-error", "probe-failed", "crashes", "record-corrupt",
        "operator", "svc-timeout", "heartbeat", "driver-storm", "device-timeout",
        "directive-failed", "contract"
    };
    return r < sizeof n / sizeof n[0] ? n[r] : "?";
}

/* irqf_hist_kind_t */
static inline const char *irqf_hist_str(uint32_t k)
{
    static const char *const n[] = {
        "?", "QUARANTINED", "LATCHED", "PROBING", "RECOVERED", "DRIVER_CRASH", "DISCONNECT",
        "SVC_TIMEOUT", "HEARTBEAT_MISSED", "HEARTBEAT_RESUMED", "DRIVER_STORM", "DEVICE_FAULT",
        "DIRECTIVE_FAILED", "CONTRACT", "OPERATOR", "REGISTERED", "HEALTH", "LATE_REPORT"
    };
    return k < sizeof n / sizeof n[0] ? n[k] : "?";
}

static inline const char *irqf_mode_str(uint32_t m)
{
    return m == IRQF_MODE_DRIVER_MANAGED ? "DRIVER_MANAGED" :
           m == IRQF_MODE_OBSERVED ? "OBSERVED" : m == IRQF_MODE_OWNED ? "OWNED" : "?";
}

#endif
