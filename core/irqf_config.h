/*
 * irqf_config.h - portable key=value configuration (framework core, C11 + stdio).
 *
 * File format: one 'key = value' per line, '#' starts a comment, blank lines
 * ignored. Policy keys fill irqf_cfg_t (core/irqf_fsm.h); every other key is
 * kept for the platform layer, which must claim it with irqf_conf_get(); keys
 * nobody claimed are reported by irqf_conf_unclaimed() so that a typo fails
 * loudly instead of silently using a default.
 *
 * Policy keys: tau_us burst k_defer hold_window_ms stuck_limit backoff_min_ms
 *              backoff_max_ms probe_ms clean_s max_strikes crash_limit
 * Platform keys (fw/qnx): see docs/GENERIC_DEPLOYMENT_GUIDE.md.
 */
#ifndef IRQF_CONFIG_H
#define IRQF_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include "irqf_fsm.h"

#define IRQF_CONF_MAX_KV 32
#define IRQF_CONF_KEY    32
#define IRQF_CONF_VAL    128

typedef struct {
    irqf_cfg_t cfg;
    unsigned policy_keys;   /* policy keys present (a consumer without a policy must refuse them) */
    unsigned n;
    struct { char key[IRQF_CONF_KEY]; char val[IRQF_CONF_VAL]; bool claimed; } kv[IRQF_CONF_MAX_KV];
} irqf_conf_t;

/* Starts from irqf_cfg_defaults(). Returns false with a message in err. */
bool irqf_conf_parse(irqf_conf_t *c, const char *text, char *err, size_t errlen);
bool irqf_conf_load(irqf_conf_t *c, const char *path, char *err, size_t errlen);
void irqf_conf_init(irqf_conf_t *c);

/* Platform key lookup (marks it claimed); NULL if absent. */
const char *irqf_conf_get(irqf_conf_t *c, const char *key);
/* Integer form; false if present but not a valid unsigned number. */
bool irqf_conf_get_u64(irqf_conf_t *c, const char *key, unsigned long long *out, bool *present);
/* First key never claimed, or NULL. */
const char *irqf_conf_unclaimed(const irqf_conf_t *c);

#endif
