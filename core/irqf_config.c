/* irqf_config.c - see irqf_config.h. Portable C11 + stdio. */
#include <stdio.h>
#include <string.h>
#include "irqf_config.h"

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t' || s[n - 1u] == '\r' || s[n - 1u] == '\n')) {
        s[--n] = '\0';
    }
    size_t i = 0u;
    while (s[i] == ' ' || s[i] == '\t') {
        i++;
    }
    if (i > 0u) {
        memmove(s, s + i, n - i + 1u);
    }
}

static bool to_u64(const char *v, unsigned long long *out)
{
    unsigned long long x = 0u;
    if (*v == '\0') {
        return false;
    }
    for (; *v != '\0'; v++) {
        if (*v < '0' || *v > '9') {
            return false;
        }
        unsigned d = (unsigned)(*v - '0');
        if (x > (18446744073709551615ull - d) / 10u) {
            return false;
        }
        x = x * 10u + d;
    }
    *out = x;
    return true;
}

void irqf_conf_init(irqf_conf_t *c)
{
    memset(c, 0, sizeof *c);
    irqf_cfg_defaults(&c->cfg);
}

static bool policy(irqf_conf_t *c, const char *k, unsigned long long v)
{
    irqf_cfg_t *p = &c->cfg;
    if (strcmp(k, "tau_us") == 0)              p->tau_ns = v * 1000ull;
    else if (strcmp(k, "burst") == 0)          p->burst = (uint32_t)v;
    else if (strcmp(k, "k_defer") == 0)        p->k_defer = (uint32_t)v;
    else if (strcmp(k, "hold_window_ms") == 0) p->hold_window_ns = v * 1000000ull;
    else if (strcmp(k, "stuck_limit") == 0)    p->stuck_limit = (uint32_t)v;
    else if (strcmp(k, "backoff_min_ms") == 0) p->backoff_min_ns = v * 1000000ull;
    else if (strcmp(k, "backoff_max_ms") == 0) p->backoff_max_ns = v * 1000000ull;
    else if (strcmp(k, "probe_ms") == 0)       p->probe_ns = v * 1000000ull;
    else if (strcmp(k, "clean_s") == 0)        p->clean_ns = v * 1000000000ull;
    else if (strcmp(k, "max_strikes") == 0)    p->max_strikes = (uint32_t)v;
    else if (strcmp(k, "crash_limit") == 0)    p->crash_limit = (uint32_t)v;
    else return false;
    return true;
}

bool irqf_conf_parse(irqf_conf_t *c, const char *text, char *err, size_t errlen)
{
    irqf_conf_init(c);
    unsigned lineno = 0u;
    while (*text != '\0') {
        char line[256];
        size_t n = strcspn(text, "\n");
        lineno++;
        if (n >= sizeof line) {
            snprintf(err, errlen, "line %u: too long", lineno);
            return false;
        }
        memcpy(line, text, n);
        line[n] = '\0';
        text += n + (text[n] == '\n' ? 1u : 0u);
        char *hash = strchr(line, '#');
        if (hash != NULL) {
            *hash = '\0';
        }
        trim(line);
        if (line[0] == '\0') {
            continue;
        }
        char *eq = strchr(line, '=');
        if (eq == NULL) {
            snprintf(err, errlen, "line %u: expected key = value", lineno);
            return false;
        }
        *eq = '\0';
        char *k = line, *v = eq + 1;
        trim(k);
        trim(v);
        if (k[0] == '\0' || strlen(k) >= IRQF_CONF_KEY || strlen(v) >= IRQF_CONF_VAL) {
            snprintf(err, errlen, "line %u: bad key or value length", lineno);
            return false;
        }
        unsigned long long x;
        if (to_u64(v, &x) && policy(c, k, x)) {
            c->policy_keys++;
            continue;
        }
        if (strcmp(k, "tau_us") == 0 || strcmp(k, "burst") == 0 || strcmp(k, "k_defer") == 0 ||
            strcmp(k, "hold_window_ms") == 0 || strcmp(k, "stuck_limit") == 0 ||
            strcmp(k, "backoff_min_ms") == 0 || strcmp(k, "backoff_max_ms") == 0 ||
            strcmp(k, "probe_ms") == 0 || strcmp(k, "clean_s") == 0 ||
            strcmp(k, "max_strikes") == 0 || strcmp(k, "crash_limit") == 0) {
            snprintf(err, errlen, "line %u: %s needs an unsigned integer", lineno, k);
            return false;
        }
        for (unsigned i = 0; i < c->n; i++) {
            if (strcmp(c->kv[i].key, k) == 0) {
                snprintf(err, errlen, "line %u: duplicate key %s", lineno, k);
                return false;
            }
        }
        if (c->n == IRQF_CONF_MAX_KV) {
            snprintf(err, errlen, "line %u: too many keys", lineno);
            return false;
        }
        strcpy(c->kv[c->n].key, k);
        strcpy(c->kv[c->n].val, v);
        c->kv[c->n].claimed = false;
        c->n++;
    }
    const irqf_cfg_t *p = &c->cfg;
    if (p->tau_ns == 0u || p->burst == 0u || p->k_defer == 0u || p->max_strikes == 0u ||
        p->backoff_min_ns == 0u || p->backoff_max_ns < p->backoff_min_ns || p->crash_limit == 0u) {
        snprintf(err, errlen, "policy: tau_us, burst, k_defer, max_strikes, crash_limit and "
                              "backoff_min_ms must be > 0 and backoff_max_ms >= backoff_min_ms");
        return false;
    }
    return true;
}

bool irqf_conf_load(irqf_conf_t *c, const char *path, char *err, size_t errlen)
{
    static char buf[8192];
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        snprintf(err, errlen, "cannot open %s", path);
        return false;
    }
    size_t n = fread(buf, 1u, sizeof buf - 1u, f);
    bool big = !feof(f);
    fclose(f);
    if (big) {
        snprintf(err, errlen, "%s: larger than %u bytes", path, (unsigned)(sizeof buf - 1u));
        return false;
    }
    buf[n] = '\0';
    return irqf_conf_parse(c, buf, err, errlen);
}

const char *irqf_conf_get(irqf_conf_t *c, const char *key)
{
    for (unsigned i = 0; i < c->n; i++) {
        if (strcmp(c->kv[i].key, key) == 0) {
            c->kv[i].claimed = true;
            return c->kv[i].val;
        }
    }
    return NULL;
}

bool irqf_conf_get_u64(irqf_conf_t *c, const char *key, unsigned long long *out, bool *present)
{
    const char *v = irqf_conf_get(c, key);
    *present = v != NULL;
    return v == NULL || to_u64(v, out);
}

const char *irqf_conf_unclaimed(const irqf_conf_t *c)
{
    for (unsigned i = 0; i < c->n; i++) {
        if (!c->kv[i].claimed) {
            return c->kv[i].key;
        }
    }
    return NULL;
}
