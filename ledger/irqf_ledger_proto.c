/* irqf_ledger_proto.c - see irqf_ledger_proto.h */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "irqf_ledger_proto.h"

void irqf_proto_client_init(irqf_proto_client_t *c)
{
    memset(c, 0, sizeof *c);
    (void)snprintf(c->last, sizeof c->last, "none");
}

/* Strict unsigned decimal parse; no sign, no overflow, at least one digit. */
static const char *parse_u64(const char *p, const char *end, uint64_t *v)
{
    while (p < end && *p == ' ') {
        p++;
    }
    if (p >= end || *p < '0' || *p > '9') {
        return NULL;
    }
    uint64_t x = 0u;
    while (p < end && *p >= '0' && *p <= '9') {
        uint64_t d = (uint64_t)(*p - '0');
        if (x > (UINT64_MAX - d) / 10u) {
            return NULL;
        }
        x = x * 10u + d;
        p++;
    }
    *v = x;
    return p;
}

static const char *parse_word(const char *p, const char *end, const char *w)
{
    while (p < end && *p == ' ') {
        p++;
    }
    size_t n = strlen(w);
    if ((size_t)(end - p) < n || memcmp(p, w, n) != 0) {
        return NULL;
    }
    p += n;
    if (p < end && *p != ' ') {
        return NULL;
    }
    return p;
}

static int rest_is_blank(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p == end;
}

static int fail(irqf_proto_client_t *c, int err, const char *what)
{
    (void)snprintf(c->last, sizeof c->last, "error %d %s", err, what);
    return err;
}

int irqf_proto_exec(irqf_ledger_t *l, irqf_proto_client_t *c, const char *line, size_t len)
{
    return irqf_proto_exec_as(l, c, line, len, 0);
}

int irqf_proto_exec_as(irqf_ledger_t *l, irqf_proto_client_t *c, const char *line, size_t len,
                       int32_t pid)
{
    const char *end = line + len;
    const char *p;

    if ((p = parse_word(line, end, "admit")) != NULL) {
        uint64_t cpu, cost, tau, tmax;
        if ((p = parse_u64(p, end, &cpu)) == NULL) {
            return fail(c, EINVAL, "cpu");
        }
        while (p < end && *p == ' ') {
            p++;
        }
        if (p >= end || (*p != 'A' && *p != 'B' && *p != 'C')) {
            return fail(c, EINVAL, "class");
        }
        irqf_class_t cls = (*p == 'A') ? IRQF_CLASS_A : (*p == 'B') ? IRQF_CLASS_B : IRQF_CLASS_C;
        p++;
        if ((p = parse_u64(p, end, &cost)) == NULL || (p = parse_u64(p, end, &tau)) == NULL ||
            (p = parse_u64(p, end, &tmax)) == NULL || !rest_is_blank(p, end)) {
            return fail(c, EINVAL, "syntax");
        }
        if (cpu >= l->ncpu || cost == 0u || tau == 0u || tmax < tau ||
            tmax > IRQF_LEDGER_MAX_NS) {           /* audit L-a: bounded arithmetic */
            return fail(c, EINVAL, "range");
        }
        if (c->n >= IRQF_PROTO_MAX_OWNED) {
            return fail(c, ENOSPC, "descriptor full");
        }
        /* RC2: after a ledger restart the same process re-admitting the same
         * load adopts its restored entry instead of being counted twice. */
        uint32_t id = irqf_ledger_find_orphan(l, pid, (uint32_t)cpu, cls, cost, tau, tmax);
        if (id != 0u) {
            (void)irqf_ledger_set_owner(l, id, pid, false);
            c->ids[c->n++] = id;
            (void)snprintf(c->last, sizeof c->last, "ok adopt id=%" PRIu32 " util_ppm=%" PRIu32,
                           id, irqf_ledger_util_ppm(l, (uint32_t)cpu));
            return 0;
        }
        id = irqf_ledger_admit(l, (uint32_t)cpu, cls, cost, tau, tmax);
        if (id == 0u) {
            return fail(c, EBUSY, "refused: no capacity, nothing changed");
        }
        (void)irqf_ledger_set_owner(l, id, pid, false);
        c->ids[c->n++] = id;
        (void)snprintf(c->last, sizeof c->last, "ok admit id=%" PRIu32 " util_ppm=%" PRIu32,
                       id, irqf_ledger_util_ppm(l, (uint32_t)cpu));
        return 0;
    }
    if ((p = parse_word(line, end, "release")) != NULL) {
        uint64_t id;
        if ((p = parse_u64(p, end, &id)) == NULL || !rest_is_blank(p, end) || id > UINT32_MAX) {
            return fail(c, EINVAL, "syntax");
        }
        for (unsigned i = 0u; i < c->n; i++) {
            if (c->ids[i] == (uint32_t)id) {
                (void)irqf_ledger_release(l, (uint32_t)id);
                c->ids[i] = c->ids[--c->n];
                (void)snprintf(c->last, sizeof c->last, "ok release id=%" PRIu64, id);
                return 0;
            }
        }
        return fail(c, ENOENT, "id not owned by this descriptor");
    }
    return fail(c, EINVAL, "unknown command");
}

unsigned irqf_proto_client_close(irqf_ledger_t *l, irqf_proto_client_t *c)
{
    unsigned n = c->n;
    for (unsigned i = 0u; i < n; i++) {
        (void)irqf_ledger_release(l, c->ids[i]);
    }
    c->n = 0u;
    return n;
}

size_t irqf_proto_render(const irqf_ledger_t *l, const irqf_proto_client_t *c,
                         char *out, size_t outlen)
{
    size_t k = 0u;
    int n;
#define EMIT(...)                                                        \
    do {                                                                 \
        if (k < outlen) {                                                \
            n = snprintf(out + k, outlen - k, __VA_ARGS__);              \
            if (n > 0) {                                                 \
                k += ((size_t)n < outlen - k) ? (size_t)n : outlen - k - 1u; \
            }                                                            \
        }                                                                \
    } while (0)
    if (outlen == 0u) {
        return 0u;
    }
    out[0] = '\0';
    EMIT("last: %s\n", c != NULL ? c->last : "none");
    for (uint32_t cpu = 0u; cpu < l->ncpu; cpu++) {
        EMIT("cpu%" PRIu32 " util_ppm=%" PRIu32 " cap_ppm=%" PRIu32 "\n", cpu,
             irqf_ledger_util_ppm(l, cpu), l->cap_ppm[cpu]);
    }
    for (unsigned i = 0u; i < IRQF_LEDGER_MAX_ENTRIES; i++) {
        const irqf_ledger_entry_t *e = &l->e[i];
        if (e->used) {
            EMIT("id=%" PRIu32 " cpu=%" PRIu32 " class=%c cost_ns=%" PRIu64 " tau_ns=%" PRIu64
                 " tau_min_ns=%" PRIu64 " tau_max_ns=%" PRIu64 " owner=%" PRId32 "%s\n",
                 e->id, e->cpu, "ABC"[e->cls], e->cost_ns, e->tau_ns, e->tau_min_ns, e->tau_max_ns,
                 e->owner_pid, e->orphan ? " ORPHAN(restored)" : "");
        }
    }
#undef EMIT
    return k;
}
